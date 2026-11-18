package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"io"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

type lspMsg struct {
	ID     json.RawMessage `json:"id,omitempty"`
	Method string          `json:"method,omitempty"`
	Params json.RawMessage `json:"params,omitempty"`
	Result json.RawMessage `json:"result,omitempty"`
	Error  *struct {
		Message string `json:"message"`
	} `json:"error,omitempty"`
	from *harper // which server process said it
}

type lspPos struct {
	Line      int `json:"line"`
	Character int `json:"character"`
}

type lspRange struct {
	Start lspPos `json:"start"`
	End   lspPos `json:"end"`
}

type harper struct {
	cmd    *exec.Cmd
	out    chan []byte
	nextID int
	pend   map[int]func(json.RawMessage)
	ready  bool
	uri    string // the open document, "" if it isn't prose
	ver    int
	sent   int // the editor version harper last saw
	busy   bool
	busyAt time.Time
}

func (e *Editor) startProse() *harper {
	path, err := exec.LookPath("harper-ls")
	if err != nil {
		return nil
	}
	cmd := exec.Command(path, "--stdio")
	in, _ := cmd.StdinPipe()
	out, _ := cmd.StdoutPipe()
	if cmd.Start() != nil {
		return nil
	}
	h := &harper{cmd: cmd, out: make(chan []byte, 64), pend: map[int]func(json.RawMessage){}, sent: -1}
	go func() { // writes never block the editor
		for b := range h.out {
			if _, err := in.Write(b); err != nil {
				return
			}
		}
		in.Close()
	}()
	ch := e.harpCh
	go func() {
		r := bufio.NewReaderSize(out, 64<<10)
		for {
			n := 0
			for { // headers up to a blank line
				ln, err := r.ReadString('\n')
				if err != nil {
					ch <- lspMsg{Method: "$exit", from: h}
					return
				}
				ln = strings.TrimSpace(ln)
				if ln == "" {
					break
				}
				if k, v, ok := strings.Cut(ln, ":"); ok && strings.EqualFold(k, "Content-Length") {
					n, _ = strconv.Atoi(strings.TrimSpace(v))
				}
			}
			if n < 0 || n > 64<<20 { // a broken server must not take the editor down
				ch <- lspMsg{Method: "$exit", from: h}
				return
			}
			body := make([]byte, n)
			if _, err := io.ReadFull(r, body); err != nil {
				ch <- lspMsg{Method: "$exit", from: h}
				return
			}
			m := lspMsg{from: h}
			if json.Unmarshal(body, &m) == nil {
				ch <- m
			}
		}
	}()
	e.harp = h
	e.lspCall("initialize", map[string]any{
		"processId": os.Getpid(), "rootUri": nil, "initializationOptions": e.harperConfig(),
		"capabilities": map[string]any{"workspace": map[string]any{"configuration": true},
			"textDocument": map[string]any{"codeAction": map[string]any{"codeActionLiteralSupport": map[string]any{
				"codeActionKind": map[string]any{"valueSet": []string{"quickfix"}}}}}},
	}, func(json.RawMessage) {
		e.lspNotify("initialized", map[string]any{})
		h.ready = true
		e.proseOpen()
	})
	return h
}

func (e *Editor) harperConfig() map[string]any {
	cfg := map[string]any{}
	if d := e.dialect; d != "" {
		cfg["dialect"] = strings.ToUpper(d[:1]) + strings.ToLower(d[1:])
	}
	return map[string]any{"harper-ls": cfg} // harper ignores settings not under its own section
}

func (e *Editor) stopProse() {
	if h := e.harp; h != nil {
		e.harp = nil
		close(h.out)
		h.cmd.Process.Kill()
		h.cmd.Wait()
	}
	e.prose, e.fix = nil, nil
}

func (e *Editor) lspWrite(m map[string]any) {
	m["jsonrpc"] = "2.0"
	b, _ := json.Marshal(m)
	select {
	case e.harp.out <- append([]byte(fmt.Sprintf("Content-Length: %d\r\n\r\n", len(b))), b...):
	default: // harper is wedged; dropping beats freezing
	}
}

func (e *Editor) lspNotify(method string, params any) {
	e.lspWrite(map[string]any{"method": method, "params": params})
}

func (e *Editor) lspCall(method string, params any, then func(json.RawMessage)) {
	h := e.harp
	if h == nil {
		return
	}
	h.nextID++
	h.pend[h.nextID] = then
	e.lspWrite(map[string]any{"id": h.nextID, "method": method, "params": params})
}

func (e *Editor) harperMsg(m lspMsg) {
	h := e.harp
	if h == nil || m.from != h {
		return // from a server we already stopped
	}
	switch {
	case m.Method == "$exit":
		e.harp, e.prose, e.fix = nil, nil, nil
		e.setMsg("harper stopped; spelling & grammar off until M-s")
	case m.Method != "" && m.ID != nil: // a request from harper
		var res any
		if m.Method == "workspace/configuration" {
			var p struct{ Items []json.RawMessage }
			json.Unmarshal(m.Params, &p)
			cfg := make([]any, len(p.Items))
			for i := range cfg {
				cfg[i] = e.harperConfig()
			}
			res = cfg
		}
		e.lspWrite(map[string]any{"id": m.ID, "result": res})
	case m.Method == "textDocument/publishDiagnostics":
		var p struct {
			URI         string            `json:"uri"`
			Diagnostics []json.RawMessage `json:"diagnostics"`
		}
		if json.Unmarshal(m.Params, &p) != nil || p.URI != h.uri {
			return
		}
		h.busy = false
		if h.sent == e.version {
			e.setProse(p.Diagnostics)
		} else {
			e.proseSync() // it checked old text; the current text is due
		}
	case m.ID != nil:
		var id int
		json.Unmarshal(m.ID, &id)
		if f := h.pend[id]; f != nil {
			delete(h.pend, id)
			f(m.Result)
		}
	}
}

func languageID(path string) string {
	switch ext := strings.ToLower(filepath.Ext(path)); {
	case ext == ".typ" || ext == "":
		return "typst"
	case mdFileExts[ext]:
		return "markdown"
	case ext == ".txt" || ext == ".text":
		return "plaintext"
	}
	if d := langFor(path, nil); d != nil { // harper reads the comments of code
		if id := map[string]string{"javascript": "javascript", "typescript": "typescript", "sh": "shellscript", "csharp": "csharp", "cpp": "cpp",
			"c": "c", "go": "go", "rust": "rust", "python": "python", "java": "java", "ruby": "ruby", "lua": "lua", "swift": "swift", "toml": "toml",
			"html": "html", "kotlin": "kotlin", "haskell": "haskell", "php": "php", "nix": "nix", "dart": "dart", "scala": "scala", "zig": "zig"}[d.name]; id != "" {
			return id
		}
	}
	return ""
}

func fileURI(path string) string {
	if path == "" {
		return "untitled:typy.typ"
	}
	return (&url.URL{Scheme: "file", Path: filepath.ToSlash(path)}).String() // Résumé.typ, 50%.typ
}

// proseOpen tells harper which document is in the editor now.
func (e *Editor) proseOpen() {
	if !e.proseOn {
		return
	}
	h := e.harp
	if h == nil {
		e.startProse() // once it is ready it opens the document itself
		return
	}
	if !h.ready {
		return
	}
	if h.uri != "" {
		e.lspNotify("textDocument/didClose", map[string]any{"textDocument": map[string]any{"uri": h.uri}})
	}
	h.uri, h.busy = "", false
	lang := languageID(e.path)
	if lang == "" || e.ro { // nothing to check, or nothing that could be fixed
		return
	}
	h.uri = fileURI(e.path)
	h.ver++
	h.sent, h.busy, h.busyAt = e.version, true, time.Now()
	e.lspNotify("textDocument/didOpen", map[string]any{"textDocument": map[string]any{
		"uri": h.uri, "languageId": lang, "version": h.ver, "text": string(e.proseText())}})
}

func (e *Editor) bytesLF() []byte { return e.join(false) }

func (e *Editor) proseText() []byte {
	if languageID(e.path) != "typst" {
		return e.bytesLF()
	}
	fp := e.foreignProse()
	if fp == nil {
		return e.bytesLF()
	}
	b := make([]byte, 0, len(e.lines)*40)
	for L, l := range e.lines {
		if L > 0 {
			b = append(b, '\n')
		}
		for c, r := range l.r {
			switch {
			case fp[L] == nil || !fp[L][c] || unicode.IsSpace(r):
				b = utf8.AppendRune(b, r)
			case r >= 0x10000:
				b = append(b, ' ', ' ')
			default:
				b = append(b, ' ')
			}
		}
	}
	return b
}

func (e *Editor) foreignProse() [][]bool {
	if !slices.ContainsFunc(e.lines, func(l *Line) bool { return hasLang(l.r) }) {
		return nil // the common case, and cheap to see
	}
	e.lexTo(len(e.lines) - 1)
	var out [][]bool
	scope := []bool{false}  // per open [ ] or { }: whether its prose is foreign
	next := -1              // the language of the [body] about to open: 0 English, 1 other
	inArg := map[Pos]bool{} // bodies inside a text call's parentheses: whether foreign
	for L, l := range e.lines {
		for c := 0; c < len(l.r); c++ {
			r, s := l.r[c], l.sty[c]
			switch {
			case s == sCBrk && r == '[' || s == sPunct && r == '{':
				f := scope[len(scope)-1]
				if r == '[' && next >= 0 {
					f = next == 1
				}
				if v, ok := inArg[Pos{L, c}]; ok && r == '[' {
					f = v
				}
				scope, next = append(scope, f), -1
			case (s == sCBrk && r == ']' || s == sPunct && r == '}') && len(scope) > 1:
				scope = scope[:len(scope)-1]
			case s == sFunc && isWordAt(l.r, c, "text"):
				lang, ok, after, bodies := e.langArg(L, c+4)
				if !ok {
					break
				}
				f := 0
				if !english(lang) {
					f = 1
				}
				for _, p := range bodies {
					inArg[p] = f == 1
				}
				if e.langRule(L, c) {
					scope[len(scope)-1] = f == 1
				} else if a := e.lines[min(after.L, len(e.lines)-1)]; after.C < len(a.r) && a.sty[after.C] == sCBrk && a.r[after.C] == '[' {
					next = f
				}
			case scope[len(scope)-1] && isProseStyle(s):
				if out == nil {
					out = make([][]bool, len(e.lines))
				}
				if out[L] == nil {
					out[L] = make([]bool, len(l.r))
				}
				out[L][c] = true
			}
		}
	}
	return out
}

// hasLang reports whether r mentions lang at all.
func hasLang(r []rune) bool {
	for c := 0; c+4 <= len(r); c++ {
		if r[c] == 'l' && r[c+1] == 'a' && r[c+2] == 'n' && r[c+3] == 'g' {
			return true
		}
	}
	return false
}

// isWordAt reports whether the identifier w stands alone at r[c:].
func isWordAt(r []rune, c int, w string) bool {
	n := len([]rune(w))
	edge := func(i int) bool { return i < 0 || i >= len(r) || !isIdCont(r[i]) && r[i] != '-' }
	return c+n <= len(r) && string(r[c:c+n]) == w && edge(c-1) && (c == 0 || r[c-1] != '.') && edge(c+n)
}

func (e *Editor) langArg(L, c int) (lang string, ok bool, after Pos, bodies []Pos) {
	r := e.lines[L].r
	if withAt(r, c) {
		c += 5
	}
	if c >= len(r) || r[c] != '(' {
		return "", false, Pos{}, nil
	}
	depth := 0
	for ; L < len(e.lines); L, c = L+1, 0 {
		e.lexTo(L)
		r, sty := e.lines[L].r, e.lines[L].sty
		for ; c < len(r); c++ {
			switch {
			case sty[c] == sString || sty[c] == sComment:
			case r[c] == '(' || r[c] == '[' || r[c] == '{':
				if depth == 1 && r[c] == '[' && sty[c] == sCBrk {
					bodies = append(bodies, Pos{L, c})
				}
				depth++
			case r[c] == ')' || r[c] == ']' || r[c] == '}':
				if depth--; depth == 0 {
					for c++; c < len(r) && r[c] == ' '; c++ {
					}
					return lang, ok, Pos{L, c}, bodies
				}
			case depth == 1 && sty[c] == sParam && isWordAt(r, c, "lang"):
				i := c + 4
				for i < len(r) && (r[i] == ' ' || r[i] == ':') {
					i++
				}
				if j := i + 1; i < len(r) && r[i] == '"' {
					for j < len(r) && r[j] != '"' {
						j++
					}
					lang, ok = string(r[i+1:min(j, len(r))]), true
				}
			}
		}
	}
	return lang, ok, Pos{L, 0}, bodies
}

func (e *Editor) langRule(L, c int) bool {
	r := e.lines[L].r
	prev := func(i int) (string, int) { // the word before r[i], and where it starts
		for i > 0 && r[i-1] == ' ' {
			i--
		}
		j := i
		for j > 0 && isIdCont(r[j-1]) {
			j--
		}
		return string(r[j:i]), j
	}
	w, at := prev(c)
	set := w == "set"
	if set {
		w, at = prev(at)
	} else if !withAt(r, c+4) {
		return false // text.with outside a show rule is just a value
	}
	for at > 0 && r[at-1] == ' ' {
		at--
	}
	if w == "" && at > 0 && r[at-1] == ':' { // show …: applies to all only when bare
		w, _ = prev(at - 1)
		return w == "show"
	}
	return set && w == ""
}

// withAt reports whether r[c:] is .with, as in text.with(…).
func withAt(r []rune, c int) bool {
	return c+5 <= len(r) && string(r[c:c+5]) == ".with" && (c+5 == len(r) || !isIdCont(r[c+5]) && r[c+5] != '-')
}

func (e *Editor) scheduleProse() {
	if e.harp == nil {
		return
	}
	if e.proseTimer != nil {
		e.proseTimer.Stop()
	}
	e.proseTimer = time.AfterFunc(350*time.Millisecond, func() {
		select {
		case e.proseTick <- struct{}{}:
		default:
		}
	})
}

// proseSync sends the current text, unless harper is still on the last one.
func (e *Editor) proseSync() {
	h := e.harp
	if h == nil || !h.ready || h.uri == "" || h.busy || h.sent == e.version {
		return
	}
	h.ver++
	h.sent, h.busy, h.busyAt = e.version, true, time.Now()
	e.lspNotify("textDocument/didChange", map[string]any{
		"textDocument":   map[string]any{"uri": h.uri, "version": h.ver},
		"contentChanges": []any{map[string]any{"text": string(e.proseText())}}})
}

func (e *Editor) recheck() {
	if h := e.harp; h != nil {
		h.sent, h.busy = -1, false
		e.proseSync()
	}
}

// u16 converts between LSP columns (UTF-16 units) and rune indexes.
func runeCol(r []rune, u int) int {
	n := 0
	for i, c := range r {
		if n >= u {
			return i
		}
		n++
		if c >= 0x10000 {
			n++
		}
	}
	return len(r)
}

func isProseStyle(s uint8) bool {
	switch s {
	case sText, sHead1, sHead2, sHead3, sCText, sStrong, sEmph, sStrongEmph, sWikiText, sTStr, sComment, sTComment, sDef:
		return true
	}
	return false
}

var loanWords = func() map[rune][][]rune {
	out := map[rune][][]rune{}
	for _, p := range strings.FieldsFunc("vis-à-vis|à la|à la carte|à la mode|à propos|déjà vu|déjà|tête-à-tête|coup d'état|coup de grâce|coup d'œil|"+
		"raison d'être|per se|ad hoc|ad hominem|ad infinitum|ad nauseam|ad lib|et al|et cetera|status quo|bona fide|a priori|a posteriori|"+
		"a fortiori|de facto|de jure|de rigueur|de novo|vice versa|en route|en masse|en passant|en bloc|carte blanche|laissez-faire|faux pas|"+
		"au revoir|au pair|au fait|au courant|au naturel|bête noire|cause célèbre|objet d'art|objet trouvé|pièce de résistance|savoir-faire|"+
		"joie de vivre|je ne sais quoi|sine qua non|mea culpa|persona non grata|quid pro quo|non sequitur|ex officio|in situ|in vitro|in vivo|"+
		"in silico|in toto|in memoriam|inter alia|ipso facto|mutatis mutandis|pro bono|pro forma|pro rata|prima facie|sui generis|"+
		"terra incognita|tabula rasa|modus operandi|modus vivendi|magnum opus|alma mater|alter ego|ex ante|ex post|ex nihilo|ceteris paribus|"+
		"caveat emptor|deus ex machina|carpe diem|cum laude|magna cum laude|summa cum laude|nota bene|post hoc|sotto voce|a cappella|al dente|"+
		"al fresco|femme fatale|nouveau riche|avant-garde|belle époque|haute couture|haute cuisine|crème brûlée|crème de la crème|fin de siècle|"+
		"film noir|hors d'œuvre|idée fixe|enfant terrible|éminence grise|esprit de corps|fait accompli|double entendre|papier-mâché|"+
		"trompe-l'œil|nom de plume|nom de guerre|noblesse oblige|par excellence|s'il vous plaît|c'est la vie|tour de force|vol-au-vent|"+
		"ménage à trois|bon appétit|bon vivant|bon voyage|comme il faut|cordon bleu|cul-de-sac|eau de toilette|grand prix|art déco|"+
		"art nouveau|mise en scène|mise en place|petit four|pied-à-terre|prêt-à-porter|sang-froid|table d'hôte|tout de suite|cri de cœur|"+
		"plus ça change|fiancé|fiancée|entrée|protégé|protégée|soupçon|née|señor|señora|señorita|mañana|piñata|jalapeño|smörgåsbord|rôle|"+
		"élite|naïve|naïveté|café|façade|résumé|cliché|décor|début|débutante|détente|attaché|émigré|exposé|habitué|passé|pâté|purée|sauté|"+
		"soirée|touché|outré|risqué|blasé|consommé|über|doppelgänger|coöperate|coördinate|Noël|Zoë|"+
		// French
		"à bas|à bientôt|à demain|à deux|à gogo|à l'anglaise|à la française|à la limite|à la russe|à outrance|à tout à l'heure|"+
		"à votre santé|aide-mémoire|amuse-bouche|amuse-gueule|ancien régime|aperçu|apéritif|appliqué|après-ski|arrière-pensée|"+
		"art brut|assemblé|attachés|au contraire|au fond|au gratin|au jus|au lait|avant-gardiste|avant la lettre|bas-relief|"+
		"battement|beau geste|beau monde|beaux arts|béchamel|belles-lettres|beurre blanc|bien entendu|bien pensant|bien sûr|"+
		"billet-doux|blanc de blancs|bœuf bourguignon|boîte|bon courage|bon mot|bon ton|bonjour|bonne bouche|bonne chance|"+
		"bonne nuit|bonsoir|bouquet garni|bric-à-brac|bricoleur|brunoise|c'est-à-dire|café au lait|café noir|canapé|canapés|"+
		"carte de visite|cassoulet|chacun à son goût|chaise longue|chantilly|chargé d'affaires|chassé|château|châteaux|"+
		"cherchez la femme|chez|chiffonade|cinéma|cinéma vérité|comme ci comme ça|communiqué|communiqués|compte rendu|confit|"+
		"coq au vin|cordon sanitaire|coup de foudre|coup de théâtre|coupé|crème anglaise|crème caramel|crème fraîche|"+
		"crème pâtissière|croque madame|croque monsieur|croûton|croûtons|crudités|d'accord|danseur|de haut en bas|de rien|"+
		"débutantes|débuts|déclassé|décors|découpage|dégagé|demi-plié|démodé|dénouement|dépôt|dérailleur|dérive|dernier cri|"+
		"derrière|déshabillé|détour|détournement|développé|différance|dirigisme|dirigiste|dispositif|divorcée|douane|eau de vie|"+
		"échappé|éclair|éclat|écriture|écriture féminine|écru|élan|élan vital|élites|embarras de richesses|émigrés|en clair|"+
		"en dedans|en dehors|en famille|en garde|en plein air|en pointe|en principe|enchanté|enchantée|enfant|entente cordiale|"+
		"entre nous|entrechat|entrecôte|épée|épistémè|esprit de l'escalier|étude|excusez-moi|exposés|fauteuil|fête|fiancées|"+
		"fiancés|fines herbes|flambé|flambée|flânerie|flâneur|flèche|fleur-de-lis|foie gras|folie à deux|force majeure|fouetté|"+
		"frottage|garçon|gâteau|gâteaux|gîte|glacé|glissade|grand cru|grand guignol|grand jeté|grand mal|grand plié|grand récit|"+
		"grande dame|gratiné|grisaille|herbes de Provence|homme d'affaires|honi soit qui mal y pense|hors concours|hors de combat|"+
		"hors série|idée reçue|jardinière|je t'aime|jeté|jeu d'esprit|jeu de mots|jouissance|l'art pour l'art|"+
		"l'esprit de l'escalier|l'état c'est moi|la belle époque|laissez les bons temps rouler|laissez-passer|le mot juste|"+
		"lèse-majesté|liberté égalité fraternité|longue durée|lycée|ma chère|macaron|madeleine|maître d'|maître d'hôtel|"+
		"mal de mer|mardi gras|matinée|mélange|mêlée|ménage|mentalité|mentalités|merci|merci beaucoup|métier|mille-feuille|"+
		"mise-en-page|mon ami|mon cher|mon dieu|mot juste|n'est-ce pas|naïf|négligée|noblesse|nouveau|nouvelle cuisine|"+
		"nouvelle vague|œuvre|oui|pain au chocolat|pain perdu|papier collé|par avion|pas de bourrée|pas de deux|pâtés|pâtisserie|"+
		"pâtissier|pensée|petit déjeuner|petit récit|pièce|pince-nez|piqué|plat du jour|plein air|pochoir|pointe|"+
		"porte-cochère|pot-pourri|pourboire|précieux|précis|première|premières|prima ballerina|prix fixe|procès-verbal|protégés|"+
		"purées|qu'est-ce que c'est|quel dommage|raison d'état|réchauffé|recherché|régime|relevé|rendez-vous|"+
		"répondez s'il vous plaît|repoussé|ressentiment|retroussé|rillettes|rôles|roman à clé|roman à clef|roman-fleuve|roué|"+
		"roulade|sacré bleu|sacrebleu|sans doute|sans pareil|sans souci|santé|sautés|sauvignon|savoir-vivre|séance|séances|"+
		"signifiant|signifié|soi-disant|soirées|sommelier|soufflé|soupçons|soupe du jour|sous rature|sous vide|succès d'estime|"+
		"succès de scandale|suède|tableau vivant|tant mieux|tant pis|tarte tatin|tendu|terroir|tour d'horizon|tour en l'air|"+
		"tout à fait|tout le monde|velouté|vendange|vérité|vernissage|vin blanc|vin ordinaire|vin rouge|vive la différence|"+
		"volte-face|zut alors|"+
		// Latin
		"ab ovo|ad astra|ad fontes|ad usum delphini|alea iacta est|amicus curiae|annus horribilis|annus mirabilis|ante meridiem|"+
		"argumentum ad hominem|ars gratia artis|ars longa vita brevis|aurea mediocritas|bona fides|carpe noctem|casus belli|"+
		"caveat lector|cogito ergo sum|compos mentis|contra proferentem|corpus delicti|corrigenda|corrigendum|cui bono|"+
		"cum grano salis|de gustibus non est disputandum|de minimis|de profundis|dei gratia|deo gratias|dramatis personae|"+
		"dulce et decorum est|ecce homo|et seq|et tu|ex cathedra|ex gratia|ex hypothesi|ex libris|ex machina|ex parte|"+
		"ex post facto|exempli gratia|festina lente|fons et origo|habeas corpus|hic et nunc|honoris causa|horror vacui|"+
		"in absentia|in extenso|in extremis|in flagrante delicto|in loco parentis|in nuce|in ovo|in perpetuum|in principio|"+
		"in propria persona|in utero|in vacuo|in vino veritas|incertae sedis|inter se|ipse dixit|lacrimae rerum|lapsus linguae|"+
		"lex talionis|lingua franca|locum tenens|mea maxima culpa|memento mori|mens rea|mens sana in corpore sano|mirabile dictu|"+
		"modus ponens|modus tollens|multum in parvo|natura non facit saltus|ne plus ultra|nemine contradicente|nihil obstat|"+
		"nil desperandum|nolo contendere|nomen nudum|non compos mentis|non grata|non liquet|nulla poena sine lege|"+
		"o tempora o mores|obiter dicta|obiter dictum|obscurum per obscurius|opera omnia|panem et circenses|pari passu|pax romana|"+
		"per annum|per capita|per diem|per mensem|per procurationem|persona grata|pons asinorum|post hoc ergo propter hoc|"+
		"post meridiem|primus inter pares|pro patria|pro tem|quantum meruit|quis custodiet ipsos custodes|quo vadis|"+
		"quod erat demonstrandum|quod vide|rara avis|reductio ad absurdum|redux|requiescat in pace|res cogitans|res extensa|"+
		"res ipsa loquitur|res judicata|sensu lato|sensu stricto|si vis pacem para bellum|sic transit gloria mundi|stare decisis|"+
		"sub judice|sub rosa|sub specie aeternitatis|sui juris|summum bonum|tempus fugit|terminus ad quem|terminus ante quem|"+
		"terminus post quem|terra firma|terra nullius|tertium non datur|tertium quid|ubi sunt|ultra vires|urbi et orbi|ut supra|"+
		"vade mecum|vae victis|veni vidi vici|verbi gratia|vide infra|vide supra|vita activa|vita contemplativa|vox pop|"+
		"vox populi|"+
		// Italian
		"accelerando|ad libitum|affettuoso|affogato|agitato|aglio e olio|al fine|al forno|allargando|allora|amatriciana|andantino|"+
		"andiamo|arrabbiata|arrivederci|assai|attacca|basso continuo|basso ostinato|bel canto|bel paese|bella figura|"+
		"biscotti|bolognese|brio|bruschetta|buonasera|buongiorno|burrata|cacio e pepe|calando|cannoli|cantilena|caprese|capriccio|"+
		"carbonara|carpaccio|che sarà sarà|cinquecento|colla voce|con brio|con fuoco|con sordino|concerto grosso|continuo|"+
		"contrapposto|crostini|da capo|dal segno|dolce|dolce far niente|dolce stil novo|dolce vita|ecco|espressivo|fermata|"+
		"focaccia|frittata|gelato|giocoso|grappa|grazie|grazie mille|grazioso|intarsia|lacrimoso|lamentoso|larghetto|"+
		"latte macchiato|leggero|leggiero|limoncello|macchiato|maestoso|magnifico|mamma mia|manicotti|marcato|mascarpone|"+
		"mezza voce|moderato|molto|molto bene|morendo|non troppo|omertà|opera seria|orecchiette|osso buco|ostinato|pancetta|"+
		"panna cotta|pappardelle|parmigiano|partita|pecorino|penne|pentimento|perdendosi|piangendo|più|più mosso|poco|poco a poco|"+
		"polenta|porcini|prima donna|putti|quattrocento|ragù|rallentando|recitativo|rinforzando|ripieno|risoluto|ristretto|"+
		"ritardando|ritornello|saltimbocca|scherzando|seicento|semifreddo|semplice|sempre|senza|settecento|sfogliatella|sforzando|"+
		"sfumato|sgraffito|sinfonia|smorzando|sostenuto|spiccato|sprezzatura|stracciatella|stringendo|subito|tacet|tenuto|"+
		"terribilità|terza rima|tiramisù|tranquillo|tre corde|trecento|va bene|vivo|volti subito|zabaglione|"+
		// German
		"Abitur|ablaut|ach so|achtung|alles klar|Apfelstrudel|auf Wiedersehen|Aufklärung|Augenblick|Ausgleich|ausländer|Auslese|"+
		"Backpfeifengesicht|Begriff|Biergarten|Bildung|bildungsroman|bitte|bitte schön|Bremsstrahlung|Brezel|Currywurst|danke|"+
		"danke schön|Dasein|Doktormutter|Doktorvater|Dozent|dummkopf|eigenbasis|eigendecomposition|eigenfrequency|eigenfunction|"+
		"eigenmode|eigenproblem|eigenspace|eigenstate|Eigenwert|entscheidungsproblem|Erlebnis|Feierabend|Fernweh|festschrift|"+
		"Fingerspitzengefühl|fräulein|Fremdschämen|Gedankenexperiment|Gegenschein|Gegenstand|Geist|Gelassenheit|Gemeinschaft|"+
		"gemütlich|gemütlichkeit|genau|gesamtkunstwerk|Gesellschaft|Gleichschaltung|Glühwein|götterdämmerung|guten Morgen|"+
		"guten Tag|habilitation|Habilitationsschrift|Hauptsatz|Heimat|Heimweh|Hochschule|jawohl|Kaffee und Kuchen|kaputt|kitschig|"+
		"Knödel|kulturkampf|Kummerspeck|Kunstlied|Lebenslauf|Lebensphilosophie|lebensraum|lebenswelt|Leberwurst|Lebkuchen|"+
		"lederhosen|Leitkultur|Mahlzeit|märchen|Mitleid|Mitteleuropa|mittelstand|na ja|nachlass|Nullstellensatz|Ohrwurm|Ostalgie|"+
		"Pfeffernüsse|Positivstellensatz|privatdozent|Prost|Quatsch|Rechtsstaat|Sachertorte|Sauerbraten|Schnapsidee|Sehnsucht|"+
		"Sitzfleisch|Sonderweg|Spätlese|Spätzle|sprachgefühl|Sprechgesang|Stimmung|Stollen|sturm und drang|Torschlusspanik|"+
		"Treppenwitz|Trockenbeerenauslese|tschüss|überhaupt|übermensch|Umwelt|Ursprache|Urtext|Verfremdungseffekt|"+
		"Verschlimmbesserung|verstehen|waldsterben|Wanderjahre|Weißwurst|weltanschauung|Weltbild|Weltgeist|Weltpolitik|"+
		"weltschmerz|Wirtschaftswunder|wissenschaft|wunderbar|zeitgeber|Zitterbewegung|zugzwang|zwischenzug|"+
		// Spanish and Portuguese
		"açaí|adiós|ándale|bodegón|buenas noches|buenas tardes|buenos días|caipirinha|camarilla|caudillo|cerveza|ceviche|"+
		"churro|churros|compañero|corrida|duende|el niño|empanada|empanadas|gracias|hasta la vista|hasta luego|hasta mañana|hola|"+
		"horchata|la niña|mi casa es su casa|muchas gracias|mucho|obrigada|obrigado|olé|por favor|que sera sera|saudade|"+
		"señores|señoritas|telenovela|torero|vamos|"+
		// Japanese, Chinese and Korean
		"aikidō|arigatō|baozi|bento|bibimbap|bok choy|bokeh|bulgogi|bushido|chaebol|char siu|dashi|dōjō|feng shui|furigana|ganbei|"+
		"guanxi|gung ho|gyokuro|gyoza|hanbok|hara-kiri|hikikomori|hutong|ikebana|ikigai|isekai|itadakimasu|izakaya|jiaozi|"+
		"jūdō|kaizen|kampai|katsu|kawaii|kendō|kintsugi|kōan|kōhai|konnichiwa|kung fu|mangaka|mochi|mottainai|natto|ni hao|nǐ hǎo|"+
		"omakase|omotenashi|onigiri|onsen|otaku|qigong|romaji|rōnin|sashimi|sayōnara|sencha|senpai|senryū|seppuku|shabu-shabu|"+
		"shibui|shinkansen|shōgun|shōjo|shōnen|sudoku|tai chi|taikonaut|tanuki|tsundoku|udon|ukiyo-e|wabi-sabi|wonton|wu wei|"+
		"wushu|xiaolongbao|xièxie|yakitori|yūgen|"+
		// Indian languages
		"ahimsa|asana|babu|bandana|bhakti|bindi|biryani|bodhisattva|chaat|chai|chakra|crore|darshan|dhaba|dhyana|dosa|dupatta|"+
		"ghazal|gulab jamun|idli|jalebi|jugaad|kurta|lakh|lassi|maharaja|masala|mehndi|moksha|namaskar|paneer|paratha|prana|"+
		"pranayama|puja|qawwali|raja|rani|samsara|satyagraha|sutra|tikka masala|vindaloo|vinyasa|"+
		// Arabic, Hebrew and Yiddish
		"alhamdulillah|as-salamu alaykum|challah|falafel|fiqh|habibi|l'chaim|latke|latkes|majlis|mashallah|mazel tov|meshuga|"+
		"mihrab|mishegoss|nebbish|nudnik|oy vey|plotz|qibla|schmear|shawarma|shtetl|shukran|suhur|sunnah|tahini|tchotchke|"+
		"tikkun olam|todah|ulema|ummah|verklempt|waqf|yalla|yenta|za'atar|zaftig|zakat|"+
		// Russian and Polish
		"babka|do svidaniya|kasha|kompromat|kvass|maskirovka|matryoshka|na zdrowie|nomenklatura|nyet|pelmeni|pierogi|"+
		"pirozhki|shashlik|smetana|spasibo|tamizdat|zakuski|"+
		// Nordic, Dutch and Afrikaans
		"akvavit|biltong|friluftsliv|gezellig|gezelligheid|glögg|gravlax|hygge|janteloven|kalsarikännit|koselig|laager|"+
		"lefse|lutefisk|oliebollen|poffertjes|polder|sisu|skål|skol|smørrebrød|stoep|stroopwafel|surströmming|uitlander|uitwaaien|"+
		"voortrekker|"+
		// Greek
		"agora|akrasia|aporia|arete|ataraxia|epoché|eros|eudaimonia|filotimo|hapax legomena|hapax legomenon|hoi aristoi|"+
		"hoi polloi|kairos|kefi|kenosis|koine|kyrie eleison|meraki|metanoia|mise en abyme|parousia|philia|philoxenia|phronesis|"+
		"polis|sophrosyne|souvlaki|spanakopita|stoa|techne|telos|topos|"+
		// Turkish, Persian, Swahili, Celtic, Polynesian and more
		"ayran|börek|craic|csárdás|cwtch|döner|fáilte|gaeltacht|haka|hakuna matata|harambee|hiraeth|iechyd da|jambo|kia ora|meze|"+
		"poteen|rakı|sassenach|sherpa|sláinte|taarof|taoiseach|tapu|tsampa|uhuru|uisce beatha|whānau|"+
		loanWorld+"|"+loanMore+"|"+loanWordsMore, func(r rune) bool { return r == '|' || r == '\n' }) {
		f, _ := loanFold([]rune(strings.TrimSpace(p)))
		if len(f) == 0 {
			continue
		}
		out[f[0]] = append(out[f[0]], f)
	}
	return out
}()

var loanWorld = "" +
	// Latin
	"arguendo|deo volente|e pluribus unum|ex vivo|in limine|inter vivos|loco citato|loc cit|opere citato|mala fide|" +
	"viva voce|stricto sensu|lato sensu|nomen dubium|pro re nata|" +
	// French
	"chef-d'œuvre|débâcle|décolletage|décolleté|divorcé|esprit d'escalier|étagère|jeunesse dorée|matériel|" +
	"passé composé|tête-bêche|lamé|moiré|frappé|rosé|ingénue|cortège|dégustation|" +
	// German
	"aufbau|umklapp|vierbein|vielbein|hauptvermutung|waldeinsamkeit|zeitschrift|realschule|" +
	// Italian
	"la dolce vita|ottava|capisce|" +
	// Spanish and Portuguese
	"años|quinceañera|vaya con dios|piña colada|cañón|" +
	// Japanese, Korean, Nordic, Yiddish, Arabic, Russian, Greek, Chinese and others
	"gochujang|ångström|" +
	// diaeresis spellings
	"preëminent|reënter|Brontë|Boötes|" +
	// names common in maths and science
	"Erdős|Poincaré|Fréchet|Hölder|Möbius|Bézier|Bézout|Noether|Kähler|Künneth|Brouwer|Sobolev|Lipschitz|Minkowski|" +
	"Kolmogorov|Chebyshev|Lyapunov|Fubini|Tonelli|Borel|Zermelo|Fraenkel|Peano|Frege|Łukasiewicz|Tarski|Cayley|" +
	"Grothendieck|Hironaka|Thurston|Atiyah|Hörmander|Gelfand|Pontryagin|Kantorovich|Nikodym|Riesz|Fejér|Pólya|Szegő|" +
	"Kőnig|Rényi|Lovász|Szemerédi|Turán|Laguerre|Hankel|Frobenius|Wedderburn|Hadamard|Liouville|Picard|Cartan|Sylow|" +
	"Ehresmann|Čech|Ostrogradsky|Bolyai|Lánczos|Krylov|Arnoldi|Cholesky|Gauß|d'Alembert|L'Hôpital|Navier|" +
	"Schwarzschild|Ehrenfest|Lifshitz|Sommerfeld|Hartree|Møller|Plesset|Zeeman|Mössbauer|Čerenkov|Cherenkov|" +
	// composers, writers and places
	"Dvořák|Janáček|Čapek|Kraków|Łódź|Zürich|München|Düsseldorf|Malmö|Göteborg|São Paulo|Montréal|Québec|Genève|" +
	"Besançon|Nîmes|Orléans|Córdoba|Málaga|Medellín|Göttingen|Tübingen|Würzburg|Jyväskylä|Århus|Tromsø|Ålesund|Plzeň|" +
	"Košice|Cluj-Napoca|Timișoara|Iași|İstanbul|" +
	// food and drink
	"habanero|chipotle|bánh mì|tteokbokki|tonkatsu|lahmacun|shakshuka|labneh|harissa|tagine|panettone|prosecco|" +
	"ganache|clafoutis|hollandaise|béarnaise|mirepoix|cuvée|millésime|crémant"

var loanBase = func() map[rune]string {
	m := map[rune]string{'œ': "oe", 'æ': "ae", 'ß': "ss", '’': "'", 'ʼ': "'", '‘': "'"}
	for s := range strings.FieldsSeq("aàáâãäåāăą eèéêëēĕėęě iìíîïĩīĭį oòóôõöøōŏő uùúûüũūŭůűų cçćĉċč nñńņň yýÿŷ sśŝşšș zźżž gĝğġģ dď lĺļľł rŕŗř tţťț") {
		r := []rune(s)
		for _, c := range r[1:] {
			m[c] = string(r[0])
		}
	}
	return m
}()

// loanMax is the longest folded loan phrase.
var loanMax = func() int {
	n := 0
	for _, ps := range loanWords {
		for _, p := range ps {
			n = max(n, len(p))
		}
	}
	return n
}()

func loanFold(r []rune) (f []rune, at []int) {
	f, at = make([]rune, 0, len(r)), make([]int, 0, len(r)) // it runs for every finding and article: no growing
	for i, c := range r {
		c = unicode.ToLower(c)
		switch {
		case unicode.Is(unicode.Mn, c): // a combining accent (NFD text)
		case c == '-' || c == '‐' || c == '‑' || c == '~' || unicode.IsSpace(c):
			if len(f) > 0 && f[len(f)-1] != ' ' {
				f, at = append(f, ' '), append(at, i)
			}
		case loanBase[c] != "":
			for _, b := range loanBase[c] {
				f, at = append(f, b), append(at, i)
			}
		default:
			f, at = append(f, c), append(at, i)
		}
	}
	return f, at
}

func loanWord(line []rune, c0, c1 int) bool {
	if c1 < len(line) && unicode.Is(unicode.Mn, line[c1]) || c0 > 0 && c0 <= len(line) && unicode.Is(unicode.Mn, line[c0-1]) {
		return true
	}
	a, b := max(0, c0-2*loanMax), min(len(line), c1+2*loanMax)
	for a > 0 && !unicode.IsSpace(line[a-1]) {
		a--
	}
	for b < len(line) && !unicode.IsSpace(line[b]) {
		b++
	}
	f, at := loanFold(line[a:b])
	for i := range at {
		at[i] += a
	}
	word := func(i int) bool { return i >= 0 && i < len(f) && (unicode.IsLetter(f[i]) || unicode.IsDigit(f[i])) }
	for i := 0; i < len(f) && at[i] < c1; i++ { // a phrase covering c0:c1 starts before c1
		for _, p := range loanWords[f[i]] {
			if i+len(p) > len(f) || !slices.Equal(f[i:i+len(p)], p) || word(i-1) || word(i+len(p)) {
				continue
			}
			end := at[i+len(p)-1] + 1
			for end < len(line) && unicode.Is(unicode.Mn, line[end]) {
				end++
			}
			if at[i] <= c0 && c1 <= end {
				return true
			}
		}
	}
	return false
}

var loanMore = `a maiore ad minus|a minore ad maius|actus reus|ad absurdum|ad finem|ad litteram|ad valorem|al segno|alla breve|alla prima|
allons-y|amor fati|amour-propre|anagnorisis|anatta|anno domini|Anschluss|ante bellum|aperitivo|après|après moi le déluge|
arbiter elegantiarum|argumentum ad baculum|argumentum ad populum|argumentum ad verecundiam|aroha|arrondissement|
audere est facere|aufhebung|auto-da-fé|bacalhau|banya|baraka|bayanihan|beau-père|belle-mère|bistrot|bodhrán|
bon anniversaire|bossa nova|boterham|bravissimo|brötchen|brûlée|bubkes|ça va|cabaletta|cachaça|cacique|caffè latte|cafuné|
campanilismo|cantina|cavatina|céilí|certiorari|chemin de fer|chéri|chérie|chibi|chow mein|churrasco|chutzpa|cloisonné|
cojones|coloratura|commedia dell'arte|compadre|con moto|confrère|crème|crêpe suzette|criollo|cum hoc ergo propter hoc|
Daoism|dasvidaniya|de lege ferenda|de lege lata|de luxe|de trop|débris|déjà lu|dekko|démarche|desenrascanço|diegesis|
ding an sich|doña|döner kebab|dreidel|droit du seigneur|du jour|dukkha|dulce de leche|eau de cologne|einfühlung|ekphrasis|
el dorado|embonpoint|émigrée|enfant gâté|ensuite|épater la bourgeoisie|erga omnes|errare humanum est|España|et sequentes|
et tu brute|ex falso quodlibet|ex tempore|experimentum crucis|façon de parler|fahrvergnügen|faïence|fainéant|farceur|
faute de mieux|favela|fecit|feijoada|fête champêtre|feuilleton|fiacre|fiat justitia|fidalgo|filet mignon|fjell|
flagrante delicto|floruit|franc-tireur|fricassée|fromage|gaijin|garam masala|garçonne|garde-manger|gendarmerie|
geworfenheit|gong xi fa cai|gotong royong|grundlagen|gulyás|halakha|hallyu|hamantaschen|hamartia|hanok|haram|heldentenor|
hilfssatz|hoisin|homo homini lupus|hôtel de ville|idées reçues|iftar|ignoratio elenchi|in bocca al lupo|in natura|
jamais vu|jamón|jamón ibérico|jianghu|jugendstil|jus cogens|kaiju|kaitiakitanga|kalos kagathos|kampong|karoshi|katana|
kaumātua|keiki|kilig|kimbap|kombucha|kosmos|kraken|kvell|la bella vita|lagom|lapsus calami|larghissimo|lex specialis|
littérateur|lo mein|locus classicus|lokum|lychee|ma chérie|macramé|madeira|madrugada|magister ludi|mahalo|mai pen rai|
maître|makai|makgeolli|mala in se|manaakitanga|manqué|maracujá|marae|marché|mātauranga|mauka|meisterstück|mésalliance|
metta|mezcal|mianzi|midrash|mimesis|mitzvot|morceau|müesli|nasi goreng|négligé|niqab|nolens volens|nouveaux riches|
novus ordo seclorum|nunc pro tunc|nunchi|obiit|objet|oeil-de-boeuf|oh là là|ohana|opera buffa|ora et labora|øre|
ostpolitik|ousia|pacta sunt servanda|pączki|pad thai|paideia|pakeha|pão de queijo|parrhesia|passeggiata|pasta e fagioli|
pastel de nata|peripeteia|petit bourgeois|petit mal|petitio principii|philotimo|piano nobile|pinxit|pis aller|plafond|
plus ça change plus c'est la même chose|pneuma|portamento|post mortem|post scriptum|pot de crème|pot-au-feu|pourquoi pas|
poussette|pozole|précieuse|pro tempore|quiche lorraine|ragoût|rancho|rebus sic stantibus|religieuse|remoulade|rendang|
répertoire|res nullius|revanche|réveillé|rigor mortis|robota|ryokan|salam alaikum|salle à manger|salsa verde|sambal|
sangha|sangría|sanuk|sapere aude|satsang|saucisson|schwerpunkt|sculpsit|semper fidelis|shpiel|singspiel|smörgås|
smultronställe|sobremesa|soi-même|soigné|soignée|sotto in su|soutane|succès fou|tangata whenua|taquería|tempeh|
terra cotta|tertulia|theosis|tikanga|torii|tostada|tricolore|trouvaille|tsundere|tu quoque|überall|ushanka|uti possidetis|
veldt|verein|vergangenheitsbewältigung|vers libre|vierergruppe|vieux|vingt-et-un|vipassana|vive la France|voorpret|
vorhandenheit|vox populi vox dei|vraisemblance|wānanga|wuxia|xenia|xie xie|złoty|zuhandenheit`

func (e *Editor) sentenceStart(L, c int) bool {
	depth := 0       // content blocks being stepped over, walking backwards
	inner := rune(0) // the last prose character of the outermost of them
	for ; L >= 0; L-- {
		e.lexTo(L)
		l := e.lines[L]
		if c < 0 {
			c = len(l.r)
			if depth == 0 && strings.TrimSpace(string(l.r)) == "" {
				return true // paragraph break
			}
		}
		for c--; c >= 0; c-- {
			r, s := l.r[c], l.sty[c]
			switch {
			case unicode.IsSpace(r) || s == sComment:
			case s == sCBrk && r == ']':
				depth++
			case s == sCBrk && r == '[':
				if depth == 0 {
					return false // the start of a footnote or other body
				}
				if depth--; depth == 0 {
					if inner != 0 && blockOf(l.r, c) != "footnote" {
						return strings.ContainsRune(".!?…", inner)
					}
					inner = 0
				}
			case depth > 0:
				if inner == 0 && isProseStyle(s) && !strings.ContainsRune("\"'”’)", r) {
					inner = r
				}
			case s == sMarker && strings.ContainsRune("-+/.", r) && strings.Trim(string(l.r[:c]), " \t0123456789") == "":
				return false // a list item may start in lower case
			case s == sHead1 || s == sHead2 || s == sHead3:
				return true
			case !isProseStyle(s), strings.ContainsRune("\"'”’)", r):
			case r == '.' && abbrevAt(l.r, c):
				return false // cf. pears, ca. ten
			default:
				return strings.ContainsRune(".!?…", r)
			}
		}
	}
	return true
}

var abbrevs = strings.Fields("cf ca viz approx resp incl esp ibid op loc sc al e.g i.e vs " +
	"Fig Figs Eq Eqs Tab Sec Ch Vol Nr pp Dr Mr Mrs Ms Prof St Jr Sr")

func abbrevAt(r []rune, c int) bool {
	a := c
	for a > 0 && (unicode.IsLetter(r[a-1]) || r[a-1] == '.' && a > 1 && unicode.IsLetter(r[a-2])) {
		a--
	}
	if a > 0 && unicode.IsLetter(r[a-1]) {
		return false
	}
	if w := string(r[a:c]); w == "No" || w == "Nos" {
		i := c + 1
		for i < len(r) && (r[i] == ' ' || r[i] == '~') {
			i++
		}
		return i < len(r) && unicode.IsDigit(r[i])
	}
	return slices.Contains(abbrevs, string(r[a:c]))
}

func blockOf(r []rune, c int) string {
	if c > 0 && r[c-1] == ')' {
		for d := 0; c > 0; {
			if c--; r[c] == ')' {
				d++
			} else if r[c] == '(' {
				if d--; d == 0 {
					break
				}
			}
		}
	}
	a := identBack(r, c)
	return string(r[a:c])
}

// loanSpans finds the loan phrases (loanWords) in line, as rune ranges.
func loanSpans(line []rune) [][2]int {
	var out [][2]int
	f, at := loanFold(line)
	word := func(i int) bool { return i >= 0 && i < len(f) && (unicode.IsLetter(f[i]) || unicode.IsDigit(f[i])) }
	for i := range f {
		if word(i - 1) {
			continue
		}
		for _, p := range loanWords[f[i]] {
			if i+len(p) > len(f) || !slices.Equal(f[i:i+len(p)], p) || word(i+len(p)) {
				continue
			}
			end := at[i+len(p)-1] + 1
			for end < len(line) && unicode.Is(unicode.Mn, line[end]) {
				end++
			}
			out = append(out, [2]int{at[i], end})
		}
	}
	return out
}

func loanSpansNear(line []rune, c0, c1 int) [][2]int {
	a, b := max(0, c0-2*loanMax), min(len(line), c1+2*loanMax)
	for a > 0 && !unicode.IsSpace(line[a-1]) {
		a--
	}
	for b < len(line) && !unicode.IsSpace(line[b]) {
		b++
	}
	out := loanSpans(line[a:b])
	for i := range out {
		out[i][0], out[i][1] = out[i][0]+a, out[i][1]+a
	}
	return out
}

func loanSpansAt(line []rune, c int) [][2]int {
	b := c
	for n := 0; b < len(line) && (n <= loanMax || !unicode.IsSpace(line[b])); b++ { // the longest phrase, to its word's end
		if !unicode.Is(unicode.Mn, line[b]) {
			n++
		}
	}
	f, at := loanFold(line[c:b])
	if len(f) == 0 || at[0] != 0 {
		return nil
	}
	var out [][2]int
	for _, p := range loanWords[f[0]] {
		if n := len(p); n > len(f) || !slices.Equal(f[:n], p) || n < len(f) && (unicode.IsLetter(f[n]) || unicode.IsDigit(f[n])) {
			continue
		}
		end := c + at[len(p)-1] + 1
		for end < len(line) && unicode.Is(unicode.Mn, line[end]) {
			end++
		}
		out = append(out, [2]int{c, end})
	}
	return out
}

func loanGrammar(line []rune, c0, c1 int, code any) bool {
	next := c1
	for next < len(line) && strings.ContainsRune(" _*~", line[next]) {
		next++
	}
	switch code {
	case "AnA":
		return loanish(line, next, loanSpansAt(line, next))
	case "AndIn", "SplitWords", "MergeWords", "RepeatedWords", "MassNouns":
	default:
		return false
	}
	for _, sp := range loanSpansNear(line, c0, next) {
		switch code {
		case "AndIn":
			if sp[0] == next {
				return true
			}
			continue
		case "RepeatedWords": // a a priori, but not vice versa versa
			if c0 < sp[0] && sp[0] < c1 {
				return true
			}
			continue
		}
		a, z := sp[0], sp[1]
		for a > 0 && line[a-1] == ' ' {
			a--
		}
		for a > 0 && unicode.IsLetter(line[a-1]) {
			a--
		}
		for z < len(line) && line[z] == ' ' {
			z++
		}
		for z < len(line) && unicode.IsLetter(line[z]) {
			z++
		}
		if sp[0] < c1 && c0 < sp[1] && a <= c0 && c1 <= z {
			return true
		}
	}
	return false
}

func loanish(line []rune, c int, spans [][2]int) bool {
	if c >= len(line) || !unicode.IsLetter(line[c]) || c > 0 && unicode.IsLetter(line[c-1]) {
		return false
	}
	if loanBase[unicode.ToLower(line[c])] != "" {
		return true
	}
	return slices.ContainsFunc(spans, func(sp [2]int) bool { return sp[0] == c })
}

func loanPeek(line []rune, c int) (whole, first bool) {
	if c >= len(line) {
		return false, false
	}
	if loanBase[unicode.ToLower(line[c])] != "" {
		return true, false
	}
	var buf [48]byte
	w := buf[:0]
	for i := c; i < len(line) && len(w) < 40; i++ {
		r := unicode.ToLower(line[i])
		if r < 0x80 && (r >= 'a' && r <= 'z' || r == '\'') { // most are plain
			w = append(w, byte(r))
			continue
		}
		if unicode.Is(unicode.Mn, r) {
			continue
		}
		if loanBase[r] != "" {
			w = append(w, loanBase[r]...)
		} else if unicode.IsLetter(r) || r == '\'' {
			w = utf8.AppendRune(w, r)
		} else {
			break
		}
	}
	k := loanFirst[string(w)]
	return k&1 != 0, k&2 != 0
}

var loanFirst = func() map[string]int {
	m := map[string]int{}
	for _, ps := range loanWords {
		for _, p := range ps {
			if w, _, more := strings.Cut(string(p), " "); more {
				m[w] |= 2
			} else {
				m[w] |= 1
			}
		}
	}
	return m
}()

func loanArticle(line []rune, c int) string {
	f := unicode.ToLower(line[c])
	if b := loanBase[f]; b != "" {
		f = rune(b[0])
	}
	switch {
	case f == 'h':
		return ""
	case strings.ContainsRune("aeiou", f):
		return "an"
	}
	return "a"
}

func (e *Editor) loanArticles(fp [][]bool) []diag {
	var out []diag
	for L, l := range e.lines {
		e.lexTo(L)
		var spans [][2]int // the loan phrases by the last article that needed them
		for c := 0; c+2 < len(l.r); c++ {
			n := 1
			if c+1 < len(l.r) && (l.r[c+1] == 'n' || l.r[c+1] == 'N') {
				n = 2
			}
			if l.r[c] != 'a' && l.r[c] != 'A' || c > 0 && unicode.IsLetter(l.r[c-1]) || c+n >= len(l.r) || l.r[c+n] != ' ' ||
				!isProseStyle(l.sty[c]) || fp != nil && fp[L] != nil && fp[L][c] {
				continue
			}
			next := c + n
			for next < len(l.r) && strings.ContainsRune(" _*~", l.r[next]) {
				next++
			}
			if next >= len(l.r) || !isProseStyle(l.sty[next]) {
				continue
			}
			whole, first := loanPeek(l.r, next)
			if first {
				spans = loanSpansAt(l.r, next)
			}
			if !whole && !(first && loanish(l.r, next, spans)) {
				continue
			}
			want := loanArticle(l.r, next)
			if want == "" || len(want) == n || e.proseSkip[skipKey(l.r, c)] {
				continue
			}
			fix := want
			if l.r[c] == 'A' {
				fix = "A" + want[1:]
			}
			w := string(loanSpanAt(l.r, next, spans))
			msg := fmt.Sprintf("“%s” takes “%s”: it starts with a vowel sound.", w, want)
			if want == "a" {
				msg = fmt.Sprintf("“%s” takes “a”: it starts with a consonant sound.", w)
			}
			out = append(out, diag{L: L, C0: c, C1: c + n, msg: msg, kind: 'g', asked: true,
				fixes: []fixAct{{title: fix, text: fix}, {title: "Ignore here", cmd: "typyIgnore"}}})
		}
	}
	return out
}

func skipKey(line []rune, c int) string { return strconv.Itoa(c) + ":" + string(line) }

// loanSpanAt is the loan word starting at line[c], or failing that the word.
func loanSpanAt(line []rune, c int, spans [][2]int) []rune {
	end := c
	for _, sp := range spans {
		if sp[0] == c {
			end = max(end, sp[1])
		}
	}
	if end == c {
		for end < len(line) && (unicode.IsLetter(line[end]) || unicode.Is(unicode.Mn, line[end])) {
			end++
		}
	}
	return line[c:end]
}

func (e *Editor) setProse(raw []json.RawMessage) {
	var out []diag
	var doc map[string]bool // the document's own words, once a spelling finding needs them
	foreign := e.foreignSpans()
	fp := e.foreignProse() // blanked for harper, so any finding there is about the blanks
	for _, r := range raw {
		var d struct {
			Range   lspRange `json:"range"`
			Message string   `json:"message"`
			Code    any      `json:"code"`
		}
		if json.Unmarshal(r, &d) != nil {
			continue
		}
		L := d.Range.Start.Line
		if L < 0 || L >= len(e.lines) {
			continue
		}
		line := e.lines[L].r
		c0 := runeCol(line, d.Range.Start.Character)
		c1 := len(line)
		if d.Range.End.Line == L {
			c1 = runeCol(line, d.Range.End.Character)
		}
		if slices.ContainsFunc(foreign, func(s span) bool { return s.has(L, c0) }) {
			continue // harper reads it as English; it is not
		}
		e.lexTo(L)
		sty := e.lines[L].sty
		prose := c1 > c0
		for c := c0; c < c1 && c < len(sty); c++ {
			if !isProseStyle(sty[c]) && !unicode.IsSpace(line[c]) && !unicode.IsPunct(line[c]) || fp != nil && fp[L] != nil && fp[L][c] {
				prose = false
				break
			}
		}
		if !prose || d.Code == "SentenceCapitalization" && sty[c0] != sComment && !e.sentenceStart(L, c0) {
			continue
		}
		kind := byte('g')
		if d.Code == "SpellCheck" {
			kind = 's'
		}
		switch d.Code {
		case "SpellCheck", "SplitWords": // SplitWords is harper not knowing a word too: softmax as "soft max"
			if doc == nil {
				doc = e.docWords()
			}
			if spellOK(line, sty, c0, c1, doc) || loanGrammar(line, c0, c1, d.Code) {
				continue
			}
		case "SentenceCapitalization": // a loan phrase can still start a sentence in lower case
		default:
			if loanGrammar(line, c0, c1, d.Code) || slices.ContainsFunc(line[c0:c1], unicode.IsLetter) && loanWord(line, c0, c1) {
				continue
			}
		}
		out = append(out, diag{L: L, C0: c0, C1: c1, msg: d.Message, kind: kind, raw: r})
	}
	for _, d := range e.loanArticles(fp) { // typy's own: foreignSpans knows regions foreignProse does not
		if !slices.ContainsFunc(foreign, func(s span) bool { return s.has(d.L, d.C0) }) {
			out = append(out, d)
		}
	}
	out = quotations(e.lines, out)
	slices.SortFunc(out, func(a, b diag) int {
		if a.L != b.L {
			return a.L - b.L
		}
		return a.C0 - b.C0
	})
	e.prose = out
}

// askFixes fetches what harper suggests for d, once.
func (e *Editor) askFixes(d *diag) {
	h := e.harp
	if d.asked || h == nil || !h.ready || h.sent != e.version {
		return
	}
	d.asked = true
	var rd struct {
		Range lspRange `json:"range"`
	}
	json.Unmarshal(d.raw, &rd)
	key, ver := *d, e.version
	e.lspCall("textDocument/codeAction", map[string]any{
		"textDocument": map[string]any{"uri": h.uri}, "range": rd.Range,
		"context": map[string]any{"diagnostics": []json.RawMessage{d.raw}},
	}, func(res json.RawMessage) {
		var acts []struct {
			Title string `json:"title"`
			Edit  *struct {
				Changes map[string][]struct {
					NewText string `json:"newText"`
				} `json:"changes"`
			} `json:"edit"`
			Command   json.RawMessage `json:"command"`
			Arguments json.RawMessage `json:"arguments"`
		}
		json.Unmarshal(res, &acts)
		var fixes []fixAct
		for _, a := range acts {
			switch {
			case a.Edit != nil:
				for _, edits := range a.Edit.Changes {
					if len(edits) == 1 {
						fixes = append(fixes, fixAct{title: a.Title, text: edits[0].NewText})
					}
				}
			default: // a bare command: dictionary or ignore
				var name string
				if json.Unmarshal(a.Command, &name) == nil && (name == "HarperAddToUserDict" || name == "HarperIgnoreLint") {
					fixes = append(fixes, fixAct{title: a.Title, cmd: name, args: a.Arguments})
				}
			}
		}
		if e.version != ver {
			return
		}
		for i := range e.prose {
			if g := &e.prose[i]; g.L == key.L && g.C0 == key.C0 && g.C1 == key.C1 && g.msg == key.msg {
				g.fixes = fixes
				if m := e.fix; m != nil && m.wait == g.L*1e6+g.C0 {
					e.openFix()
				}
			}
		}
	})
}

type fixMenu struct {
	items []fixItem
	sel   int
	wait  int // still waiting for the fixes of the problem at this spot
	head  string
}

type fixItem struct {
	label string
	run   func()
}

func (e *Editor) proseAt() *diag {
	for i := range e.prose {
		d := &e.prose[i]
		if d.L == e.cur.L && e.cur.C >= d.C0 && e.cur.C <= d.C1 {
			return d
		}
	}
	return nil
}

// openFix shows what can be done about the problem at the cursor.
func (e *Editor) openFix() {
	d := e.proseAt()
	if c := e.cursorDiag(); d == nil && c != nil && c.kind != 0 { // the one the footer shows
		d = c
		e.moveTo(e.clampPos(Pos{d.L, d.C0}), false)
	}
	if c := e.cursorDiag(); d == nil && c != nil { // a typst error: show it whole
		sev, _ := e.diagKind(c)
		e.fix = &fixMenu{head: sev + ": " + c.msg, items: []fixItem{{"List all problems", e.problems}}}
		if n := len(e.diags) + len(e.prose); n > 1 {
			e.fix.items = append(e.fix.items, fixItem{"Go to the next problem", func() { e.nextProblem(true) }})
		}
		return
	}
	if d == nil && len(e.prose) > 0 { // nothing here: on to the next one, wrapping
		g := e.prose[0]
		for _, h := range e.prose {
			if e.cur.less(e.clampPos(Pos{h.L, h.C0})) {
				g = h
				break
			}
		}
		e.moveTo(e.clampPos(Pos{g.L, g.C0}), false)
		e.want = -1
		d = e.proseAt()
	}
	if d == nil {
		if e.harp == nil && e.proseOn && !have("harper-ls") {
			e.setMsg("spelling & grammar need harper-ls: brew install harper")
		} else if e.harp == nil {
			e.setMsg("spelling & grammar are off (M-s)")
		} else {
			e.setMsg("no spelling or grammar problems")
		}
		e.fix = nil
		return
	}
	e.msg = ""
	sev, _ := e.diagKind(d)
	m := &fixMenu{head: sev + ": " + e.diagText(d)}
	e.askFixes(d)
	if d.fixes == nil {
		m.wait = d.L*1e6 + d.C0
		m.items = []fixItem{{label: "…", run: func() {}}}
		e.fix = m
		return
	}
	L, c0, c1 := d.L, d.C0, d.C1
	word := string(e.lines[L].r[c0:c1])
	for _, f := range d.fixes {
		f := f
		switch {
		case f.cmd == "":
			label := f.text
			if label == "" {
				label = "(remove “" + word + "”)"
			}
			m.items = append(m.items, fixItem{label, func() {
				if L >= len(e.lines) || c1 > e.lineLen(L) || string(e.lines[L].r[c0:c1]) != word {
					e.setMsg("the text changed — F7 again")
					return
				}
				e.brk = true
				e.cur = e.edit(Pos{L, c0}, Pos{L, c1}, f.text, 'x')
				e.hasSel, e.want = false, -1
				e.fixed()
			}})
		case f.cmd == "HarperAddToUserDict":
			m.items = append(m.items, fixItem{"Add “" + word + "” to the dictionary", func() {
				e.lspCall("workspace/executeCommand", map[string]any{"command": f.cmd, "arguments": f.args}, func(json.RawMessage) { e.recheck() })
				e.prose = slices.DeleteFunc(e.prose, func(g diag) bool {
					return g.kind == 's' && g.C1 <= len(e.lines[g.L].r) && string(e.lines[g.L].r[g.C0:g.C1]) == word
				})
				e.setMsg("“%s” is in your dictionary now%s", word, e.leftNote())
			}})
		case f.cmd == "typyIgnore": // typy's own finding: harper can't forget it
			m.items = append(m.items, fixItem{"Ignore here", func() {
				if e.proseSkip == nil {
					e.proseSkip = map[string]bool{}
				}
				if L >= len(e.lines) {
					return
				}
				e.proseSkip[skipKey(e.lines[L].r, c0)] = true
				e.prose = slices.DeleteFunc(e.prose, func(g diag) bool { return g.L == L && g.C0 == c0 && g.C1 == c1 })
				e.setMsg("ignored here%s", e.leftNote())
			}})
		case f.cmd == "HarperIgnoreLint":
			m.items = append(m.items, fixItem{"Ignore here", func() {
				e.lspCall("workspace/executeCommand", map[string]any{"command": f.cmd, "arguments": f.args}, func(json.RawMessage) { e.recheck() })
				e.prose = slices.DeleteFunc(e.prose, func(g diag) bool { return g.L == L && g.C0 == c0 && g.C1 == c1 })
				e.setMsg("ignored here%s", e.leftNote())
			}})
		}
	}
	if len(m.items) == 0 {
		e.setMsg("harper has no fix for this")
		e.fix = nil
		return
	}
	e.fix = m
}

// fixed says a fix went in, and how to carry on.
func (e *Editor) fixed() { e.setMsg("fixed — ^Z undoes%s", e.leftNote()) }

// leftNote counts the spelling and grammar problems still to see to.
func (e *Editor) leftNote() string {
	if n := len(e.prose); n > 0 {
		return fmt.Sprintf(" · F7 next (%d left)", n)
	}
	return ""
}

func (e *Editor) fixPopup(curX, curY int) []overlay {
	m := e.fix
	th := e.th
	box := mix(th.p.bg, th.p.fg, .07)
	const keys = " ↵ apply · 1-9 pick · Esc close "
	w := max(strWidth(m.head)+2, strWidth(keys))
	for i, it := range m.items {
		w = max(w, strWidth(fmt.Sprintf(" %d  %s ", i+1, it.label)))
	}
	w = min(w, e.W-2, 72)
	n := min(len(m.items), 9)
	hr := []rune(clean(m.head)) // the whole message, wrapped: the footer may have cut it
	brk := append(wrapLine(hr, w-2), len(hr))
	cut := len(brk) > 5
	if cut {
		brk = append(brk[:4], len(hr))
	}
	rows := n + len(brk)
	y0 := curY + 1
	if y0+rows > e.H-1 {
		y0 = max(curY-rows, 1)
	}
	x := min(max(curX-2, 0), e.W-w)
	var out []overlay
	for k := 0; k+1 < len(brk); k++ {
		head := fitHead(" "+strings.TrimSpace(string(hr[brk[k]:brk[k+1]])), w)
		if cut && k+2 == len(brk) {
			head = fitHead(head, w-2) + "…"
		}
		out = append(out, overlay{y0 + k, x, paint(th.ui, box, false) + head + strings.Repeat(" ", max(w-strWidth(head), 0))})
	}
	y1 := y0 + len(out)
	for i, it := range m.items[:n] {
		bg := box
		if i == m.sel {
			bg = th.p.sel
		}
		num := fmt.Sprintf(" %d  ", i+1)
		label := fitHead(clean(it.label), w-strWidth(num))
		fg := th.p.fg
		if strings.HasPrefix(it.label, "Add ") || it.label == "Ignore here" {
			fg = th.ui
		}
		out = append(out, overlay{y1 + i, x, paint(th.dim, bg, false) + num + paint(fg, bg, i == m.sel) + label +
			strings.Repeat(" ", max(w-strWidth(num)-strWidth(label), 0))})
	}
	if n > 0 && m.wait == 0 {
		k := fitHead(keys, w)
		out = append(out, overlay{y1 + n, x, paint(th.dim, box, false) + k + strings.Repeat(" ", max(w-strWidth(k), 0))})
	}
	return out
}

// nextProblem moves to the next (or previous) problem of any kind, wrapping.
func (e *Editor) nextProblem(fwd bool) {
	all := append(slices.Clone(e.diags), e.prose...)
	if len(all) == 0 {
		e.setMsg("no problems")
		return
	}
	slices.SortFunc(all, func(a, b diag) int {
		if a.L != b.L {
			return a.L - b.L
		}
		return a.C0 - b.C0
	})
	at := func(d diag) Pos { return e.clampPos(Pos{d.L, d.C0}) }
	target := at(all[0])
	if !fwd {
		target = at(all[len(all)-1])
	}
	for i := range all {
		d := all[i]
		if !fwd {
			d = all[len(all)-1-i]
		}
		if p := at(d); fwd && e.cur.less(p) || !fwd && p.less(e.cur) {
			target = p
			break
		}
	}
	e.moveTo(target, false)
	e.want = -1
	e.msg = "" // the footer shows the problem now
}

// problems lists every typst error and prose finding; Enter jumps there.
func (e *Editor) problems() {
	p := &picker{mode: 'g', title: "Problems", stale: true}
	all := append(slices.Clone(e.diags), e.prose...)
	slices.SortFunc(all, func(a, b diag) int {
		if a.L != b.L {
			return a.L - b.L
		}
		return a.C0 - b.C0
	})
	for _, d := range all {
		kind := map[byte]string{0: "error", 's': "spelling", 'g': "grammar"}[d.kind]
		if d.kind == 0 && d.warn {
			kind = "warning"
		}
		word := ""
		if r := e.lines[min(d.L, len(e.lines)-1)].r; d.C1 <= len(r) && d.C0 < d.C1 {
			word = string(r[d.C0:d.C1]) + "  "
		}
		it := newItem(fmt.Sprintf("%-8s %s%s", kind, word, d.msg))
		it.base, it.pos, it.pfx = 0, Pos{d.L, d.C0}, fmt.Sprintf("%5d  ", d.L+1)
		p.items = append(p.items, it)
	}
	e.closePick()
	e.pick = p
}
