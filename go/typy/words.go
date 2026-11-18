package main

import (
	"maps"
	"regexp"
	"slices"
	"strings"
	"unicode"
)

// wordSet splits s into a set of folded words.
func wordSet(s string) map[string]bool {
	m := map[string]bool{}
	for w := range strings.FieldsSeq(s) {
		m[foldWord([]rune(w))] = true
	}
	return m
}

func foldWord(r []rune) string {
	f, _ := loanFold(r)
	return string(f)
}

// trimPossessive drops the 's (or bare ') harper keeps on a flagged word.
func trimPossessive(w []rune) []rune {
	q := func(r rune) bool { return r == '\'' || r == '’' }
	n := len(w)
	switch {
	case n > 2 && q(w[n-2]) && (w[n-1] == 's' || w[n-1] == 'S'):
		return w[:n-2]
	case n > 1 && q(w[n-1]):
		return w[:n-1]
	}
	return w
}

func codeShaped(w []rune) bool {
	letter, digit := false, false
	for i, r := range w {
		letter = letter || unicode.IsLetter(r)
		digit = digit || unicode.IsDigit(r)
		if i > 0 && unicode.IsUpper(r) && unicode.IsLower(w[i-1]) && i+2 < len(w) && unicode.IsLower(w[i+1]) && unicode.IsLower(w[i+2]) {
			return true
		}
	}
	return letter && digit
}

// allCaps reports a word of two or more capitals, with an optional plural s.
func allCaps(w []rune) bool {
	if n := len(w); n > 2 && w[n-1] == 's' {
		w = w[:n-1]
	}
	n := 0
	for _, r := range w {
		if !unicode.IsUpper(r) {
			return false
		}
		n++
	}
	return n >= 2
}

func acronym(line []rune, c0, c1 int) bool {
	if !allCaps(trimPossessive(line[c0:c1])) {
		return false
	}
	isW := func(r rune) bool { return unicode.IsLetter(r) || r == '\'' || r == '’' }
	near, shout := 0, 0
	a := c0 - 1
	for a >= 0 && !isW(line[a]) {
		a--
	}
	if a >= 0 {
		b := a + 1
		for a >= 0 && isW(line[a]) {
			a--
		}
		near++
		if allCaps(trimPossessive(line[a+1 : b])) {
			shout++
		}
	}
	b := c1
	for b < len(line) && !isW(line[b]) {
		b++
	}
	if b < len(line) {
		a := b
		for b < len(line) && isW(line[b]) {
			b++
		}
		near++
		if allCaps(trimPossessive(line[a:b])) {
			shout++
		}
	}
	return near == 0 || shout < near
}

var styleFns = map[string]bool{"strong": true, "emph": true, "underline": true, "overline": true, "strike": true,
	"highlight": true, "smallcaps": true, "text": true, "sub": true, "super": true, "box": true, "link": true}

func glued(line []rune, c0, c1 int) bool {
	letter := func(i int) bool { return i >= 0 && i < len(line) && unicode.IsLetter(line[i]) }
	mark := func(r rune) bool { return r == '*' || r == '_' || r == ']' }
	if c0 > 0 && mark(line[c0-1]) && letter(c0-2) || c1 < len(line) && mark(line[c1]) && letter(c1+1) {
		return true
	}
	if c0 > 1 && line[c0-1] == '[' { // the body of #strong[…], glued to the word before the #
		if a := identBack(line, c0-1); a > 0 && line[a-1] == '#' && styleFns[string(line[a:c0-1])] && letter(a-2) {
			return true
		}
	}
	if c1 < len(line) && line[c1] == '#' { // a word running into #strong[…]
		b := c1 + 1
		for b < len(line) && isIdCont(line[b]) {
			b++
		}
		if b+1 < len(line) && line[b] == '[' && styleFns[string(line[c1+1:b])] && letter(b+1) {
			return true
		}
	}
	return false
}

// foreignWord reports a word of one of foreignWords' languages.
func foreignWord(f string) bool {
	for _, m := range foreignWords {
		if m[f] {
			return true
		}
	}
	return false
}

func marked(line []rune, sty []uint8, c0, c1 int) bool {
	if c0 < len(sty) && (sty[c0] == sEmph || sty[c0] == sStrongEmph) {
		return true
	}
	if c0 > 0 && strings.ContainsRune("\"“„«‹‘‚'", line[c0-1]) || c1 < len(line) && strings.ContainsRune("\"”“»›’'", line[c1]) {
		return true
	}
	for _, r := range line[c0:c1] {
		if r > 0x7f && unicode.IsLetter(r) {
			return true
		}
	}
	return false
}

func spellOK(line []rune, sty []uint8, c0, c1 int, doc map[string]bool) bool {
	w := trimPossessive(line[c0:c1])
	if len(w) == 0 || loanWord(line, c0, c0+len(w)) {
		return true
	}
	f := foldWord(w)
	lower := !slices.ContainsFunc(w, unicode.IsUpper)
	known := func(f string) bool { return spellWords[f] && !(lower && spellCaps[f]) }
	if known(f) || doc[f] || codeShaped(w) || acronym(line, c0, c1) || glued(line, c0, c1) {
		return true
	}
	for _, s := range []string{"s", "es"} { // plurals of the added words
		if b, ok := strings.CutSuffix(f, s); ok && known(b) {
			return true
		}
	}
	return len(w) >= 4 && foreignWord(f) && marked(line, sty, c0, c1)
}

func (e *Editor) docWords() map[string]bool {
	m := map[string]bool{}
	add := func(r []rune) {
		for i := 0; i < len(r); {
			j := i
			for j < len(r) && unicode.IsLetter(r[j]) {
				j++
			}
			if j-i >= 3 {
				m[foldWord(r[i:j])] = true
			}
			i = j + 1
		}
	}
	e.lexTo(len(e.lines) - 1)
	for _, l := range e.lines {
		for c := 0; c < len(l.r); {
			if !docNameStyle(l.sty[c]) {
				c++
				continue
			}
			d := c
			for d < len(l.r) && docNameStyle(l.sty[d]) {
				d++
			}
			b := c - 1
			for b >= 0 && l.r[b] == ' ' {
				b--
			}
			if l.sty[c] != sDef || b < 0 || l.sty[b] != sMarker { // the term of a / term: list is prose
				add(l.r[c:d])
			}
			c = d
		}
	}
	for _, d := range e.labels() {
		add([]rune(d.name))
	}
	if e.wiki != nil {
		for k := range e.wiki.keys {
			m[k] = true
		}
	}
	return m
}

func docNameStyle(s uint8) bool {
	switch s {
	case sIdent, sFunc, sUserFn, sParDef, sParam, sField, sModule, sLabel, sRef, sCite, sRaw, sWiki, sTKey, sDef:
		return true
	}
	return false
}

func quotations(lines []*Line, out []diag) []diag {
	flagged := map[int]map[int]bool{} // the columns harper flags, by line
	hint := map[int]bool{}            // lines where a flagged word is foreign: no run elsewhere
	for _, d := range out {
		if d.kind == 's' && d.L < len(lines) && d.C0 < d.C1 && d.C1 <= len(lines[d.L].r) {
			hint[d.L] = hint[d.L] || foreignWord(foldWord(trimPossessive(lines[d.L].r[d.C0:d.C1])))
			if flagged[d.L] == nil {
				flagged[d.L] = map[int]bool{}
			}
			flagged[d.L][d.C0] = true
		}
	}
	runs, quotes := map[int][][2]int{}, map[int][][2]int{}
	for L, f := range flagged {
		if !hint[L] {
			continue
		}
		rs := foreignRuns(lines[L].r, f)
		runs[L] = rs
		for _, q := range quoteSpans(lines[L].r) {
			if slices.ContainsFunc(rs, func(s [2]int) bool { return s[0] < q[1] && q[0] < s[1] }) || foreignQuote(lines[L].r, q, f) {
				quotes[L] = append(quotes[L], q)
			}
		}
	}
	if len(runs) == 0 && len(quotes) == 0 {
		return out
	}
	in := func(ss [][2]int, d diag) bool {
		return slices.ContainsFunc(ss, func(s [2]int) bool { return s[0] <= d.C0 && d.C1 <= s[1] })
	}
	return slices.DeleteFunc(out, func(d diag) bool {
		return in(runs[d.L], d) || d.kind == 's' && in(quotes[d.L], d)
	})
}

var foreignGlue = map[string]map[string]bool{
	"de": wordSet(`a also alt am an arm as bin bis best da den des die er es gift hand hat in kind man mist name rat rest so tag um und war was will`),
	"fr": wordSet(`a as au ce de du en est et in la le me mot ne on or par pas plus pour sans son sont te tout un une`),
	"es": wordSet(`a al con de e el en es ha la le lo me mi no o para sin sus te un una y ya`),
	"it": wordSet(`a come con da di e ha i il in la le lo ma me mi no non per se sono te un una`),
	"pt": wordSet(`a ao as com da de do dos e em me mas no nos o os para por se sem um uma`),
	"nl": wordSet(`als am as bij de die door en er is in me met om op te van was`),
	"la": wordSet(`a ab ad cum de est ex in me non per post pro sed sub te`),
}

type proseWord struct {
	a, b int
	f    string // folded
}

// proseWords splits r into its runs of letters.
func proseWords(r []rune) []proseWord {
	var ws []proseWord
	for i := 0; i < len(r); {
		if !unicode.IsLetter(r[i]) && !unicode.Is(unicode.Mn, r[i]) {
			i++
			continue
		}
		j := i
		for j < len(r) && (unicode.IsLetter(r[j]) || unicode.Is(unicode.Mn, r[j])) {
			j++
		}
		ws = append(ws, proseWord{i, j, foldWord(r[i:j])})
		i = j
	}
	return ws
}

func foreignQuote(r []rune, q [2]int, flagged map[int]bool) bool {
	ws := slices.DeleteFunc(proseWords(r[:q[1]]), func(w proseWord) bool { return w.a <= q[0] })
	for _, k := range slices.Sorted(maps.Keys(foreignWords)) {
		in, nf, other := 0, 0, 0
		for _, w := range ws {
			switch {
			case foreignWords[k][w.f]:
				in++
				if flagged[w.a] {
					nf++
				}
			case foreignGlue[k][w.f]:
				in++
			case !flagged[w.a]:
				other++
			}
		}
		if nf >= 2 && 2*in >= len(ws) && other == 0 {
			return true
		}
	}
	return false
}

func foreignRuns(r []rune, flagged map[int]bool) [][2]int {
	ws := proseWords(r)
	gap := func(a, b int) bool { // only spaces and punctuation between
		for _, c := range r[a:b] {
			if !unicode.IsSpace(c) && !unicode.IsPunct(c) {
				return false
			}
		}
		return true
	}
	var out [][2]int
	for _, k := range slices.Sorted(maps.Keys(foreignWords)) {
		m, g := foreignWords[k], foreignGlue[k]
		start, end, n, nf := -1, 0, 0, 0
		closeRun := func() {
			if n >= 3 && nf >= 2 {
				out = append(out, [2]int{start, end})
			}
			start, n, nf = -1, 0, 0
		}
		for i, w := range ws {
			if start >= 0 && !gap(ws[i-1].b, w.a) {
				closeRun()
			}
			switch {
			case m[w.f] || g[w.f]:
				if start < 0 {
					start = w.a
				}
				end, n = w.b, n+1
				if flagged[w.a] {
					nf++
				}
			case start >= 0 && w.b-w.a == 1 && w.b < len(r) && (r[w.b] == '\'' || r[w.b] == '’'):
			case start >= 0 && flagged[w.a] && slices.ContainsFunc(r[w.a:w.b], func(c rune) bool { return c > 0x7f }):
				end = w.b
			default:
				closeRun()
			}
		}
		closeRun()
	}
	return out
}

// quoteClose pairs each opening quotation mark with the marks that close it.
var quoteClose = map[rune]string{'"': "\"", '“': "”", '„': "“”", '«': "»", '‹': "›"}

// quoteSpans finds the quotations on a line, from opening to closing mark.
func quoteSpans(r []rune) [][2]int {
	var out [][2]int
	open, want := -1, ""
	for i, c := range r {
		switch {
		case open < 0 && quoteClose[c] != "":
			open, want = i, quoteClose[c]
		case open >= 0 && strings.ContainsRune(want, c):
			out = append(out, [2]int{open, i})
			open = -1
		}
	}
	return out
}

// span is a stretch of the document, from L0, C0 up to L1, C1.
type span struct{ L0, C0, L1, C1 int }

func (s span) has(L, c int) bool {
	return (L > s.L0 || L == s.L0 && c >= s.C0) && (L < s.L1 || L == s.L1 && c < s.C1)
}

var langArgRe = regexp.MustCompile(`\blang\s*:\s*"([^"]*)"`)

var (
	bareShowSetRe = regexp.MustCompile(`(^|[^\w.-])show\s*:\s*set$`)
	bareShowRe    = regexp.MustCompile(`^\s*#?show\s*:\s*[\pL_][\pL\d_-]*\s*=>\s*$`)
)

func english(lang string) bool {
	lang = strings.ToLower(lang)
	return lang == "" || lang == "en" || lang == "eng" || strings.HasPrefix(lang, "en-")
}

func (e *Editor) foreignSpans() []span {
	if !slices.ContainsFunc(e.lines, func(l *Line) bool { return hasRunes(l.r, "lang") }) {
		return nil
	}
	e.lexTo(len(e.lines) - 1)
	type frame struct {
		lang  string
		close rune
		carry bool // the body of show: doc => {…}, whose set rules reach the rest of the document
	}
	stack := []frame{{}}
	var out []span
	at := span{}
	foreign := false
	switchTo := func(L, c int, lang string) {
		if f := !english(lang); f != foreign {
			if f {
				at.L0, at.C0 = L, c
			} else {
				at.L1, at.C1 = L, c
				out = append(out, at)
			}
			foreign = f
		}
	}
	pendL, pendC, pend := -1, -1, ""
	for L, l := range e.lines {
		for c := 0; c < len(l.r); c++ {
			r, s := l.r[c], l.sty[c]
			top := &stack[len(stack)-1]
			switch {
			case s == sCBrk && r == '[' || s == sPunct && r == '{':
				lang := top.lang
				if L == pendL && c == pendC {
					lang = pend
				}
				cl := ']'
				if r == '{' {
					cl = '}'
				}
				stack = append(stack, frame{lang, cl, hasRunes(l.r[:c], "=>") && bareShowRe.MatchString(string(l.r[:c]))})
				switchTo(L, c, lang)
			case (s == sCBrk || s == sPunct) && len(stack) > 1 && r == top.close:
				if stack = stack[:len(stack)-1]; top.carry {
					stack[len(stack)-1].lang = top.lang
				}
				switchTo(L, c+1, stack[len(stack)-1].lang)
			case s == sFunc && (c == 0 || !isIdCont(l.r[c-1])) && hasPrefixRunes(l.r[c:], "text"):
				d := c + 4
				with := hasPrefixRunes(l.r[d:], ".with(")
				if with {
					d += 5
				}
				if d >= len(l.r) || l.r[d] != '(' {
					continue
				}
				args, eL, eC := e.parenText(L, d)
				m := langArgRe.FindStringSubmatch(args)
				if m == nil {
					continue
				}
				before := strings.TrimRight(strings.TrimRight(string(l.r[:c]), " \t#"), " \t")
				switch {
				case strings.HasSuffix(before, "set") && (!strings.Contains(before, "show") || bareShowSetRe.MatchString(before)), // not show heading: set text(…)
					with && strings.HasSuffix(strings.TrimRight(strings.TrimSuffix(before, ":"), " \t"), "show"):
					top.lang = m[1]
					switchTo(L, c, m[1])
				case eL >= 0 && eC+1 < len(e.lines[eL].r) && e.lines[eL].r[eC+1] == '[':
					pendL, pendC, pend = eL, eC+1, m[1]
				}
			}
		}
	}
	if foreign {
		at.L1, at.C1 = len(e.lines), 0
		out = append(out, at)
	}
	return out
}

func hasPrefixRunes(r []rune, p string) bool {
	return len(r) >= len(p) && string(r[:len(p)]) == p
}

func (e *Editor) parenText(L, c int) (string, int, int) {
	var b strings.Builder
	depth, str := 0, false
	for ; L < len(e.lines); L++ {
		r := e.lines[L].r
		for ; c < len(r); c++ {
			switch {
			case str: // a ( or ) in a string does not count
				if r[c] == '\\' {
					if depth > 0 {
						b.WriteRune(r[c])
					}
					c++
				} else if r[c] == '"' {
					str = false
				}
			case r[c] == '"':
				str = true
			case r[c] == '(':
				depth++
			case r[c] == ')':
				if depth--; depth == 0 {
					return b.String(), L, c
				}
			}
			if c >= len(r) {
				break
			}
			if depth > 0 {
				b.WriteRune(r[c])
			}
		}
		b.WriteByte('\n')
		c = 0
		if b.Len() > 4096 {
			break
		}
	}
	return b.String(), -1, -1
}

var loanWordsMore = `kpop|manhwa|oppa|noona|aegyo|jeong|jiu-jitsu|jujutsu|kyudo|sempai|daimyo|shinobi|wakizashi|harakiri|maiko|yukata|shoji|tokonoma|kirigami|tanka|renga|
bunraku|shinrin-yoku|poka-yoke|gemba|genchi genbutsu|jidoka|heijunka|andon|hoshin kanri|nemawashi|ringi|keiretsu|zaibatsu|tamagotchi|pachinko|pokémon|
nori|shochu|okonomiyaki|takoyaki|wagyu|kobe|yuzu|enoki|daikon|panko|tsukemono|furoshiki|noren|shinto|shintoism|zazen|sesshin|roshi|tai chi chuan|
gongfu|wing chun|shaolin|mah-jongg|wontons|pak choi|renminbi|putonghua|hanzi|wenyan|junzi|wuwei|gaokao|hukou|nuoc mam|áo dài|mee goreng|laksa|gamelan|
wayang|kampung|merdeka|som tam|muay thai|Künstlerroman|Kladderadatsch|Kunstkammer|Wunderkammer|Meister|Meistersinger|Minnesänger|Minnesang|Reich|
Sprechstimme|Untermensch|Volk|Völkerwanderung|Volksgeist|Wahlverwandtschaften|Wehrmacht|Zeitnot|Bierstube|Ewigkeit|Föhn|Frühstück|Führerprinzip|
Gastarbeiter|Hausfrau|Hochdeutsch|Kapellmeister|Katzenjammer|Kirschwasser|Kobold|Konzertmeister|Kriegsspiel|Kristallnacht|Kulturkreis|Landsknecht|
Liebestod|Müsli|Nacht und Nebel|Nebelwerfer|Neue Sachlichkeit|Oktoberfest|Rathaus|Reinheitsgebot|Schlager|Schlimmbesserung|Schnaps|
Schwarzwälder Kirschtorte|Spielraum|Stammtisch|Tannenbaum|Unheimlich|das Unheimliche|Unternehmen|Urheimat|Vorsprung durch Technik|Wanderjahr|
Zollverein|Zwischenraum|gute Nacht|Gott sei Dank|mein Gott|Herr|Frau|Hausmeister|Hofmeister|an sich|für sich|Geisteswissenschaften|
Naturwissenschaften|Dauer|Eigentlichkeit|Erklärung|Gestell|Innerlichkeit|Lichtung|Mitsein|Sorge|Unbehagen|Verstand|Vernunft|Vorstellung|Wille|
Wille zur Macht|Erdgeist|Fremdsprache|Zugunglück|agua fresca|al pastor|amiga|ay caramba|cabaña|carne asada|chili con carne|chimichanga|conquistadores|
embarcadero|huevos rancheros|jamón serrano|latifundia|latifundio|manchego|mano a mano|mole poblano|no pasarán|picadillo|pico de gallo|tapa|tomatillo|
tortilla española|yerba mate|zapateado|mañanero|pinchos|pintxos|churrería|abuela|abuelo|pampa|à huis clos|à l'américaine|à l'outrance|à pied|à point|
à quatre mains|à rebours|à volonté|abat-jour|affaire d'honneur|appellation contrôlée|appellation d'origine contrôlée|au poivre|au sérieux|
autres temps autres mœurs|bain-marie|ballon d'essai|battue|beau idéal|bel esprit|blanquette|boutonnière|carte du jour|c'est la guerre|
chanson de geste|charcuterie|chez moi|chez nous|chinoiserie|cinq-à-sept|comme d'habitude|coup de maître|coûte que coûte|croquembouche|cuisine minceur|
danse macabre|de nos jours|déjeuner|dépaysement|divertissement|dos-à-dos|douceur de vivre|droit de seigneur|écarté|en papillote|en prise|enceinte|
entrepôt|estaminet|fait divers|femme de chambre|feu de joie|fille de joie|fromage frais|grand monde|gratin dauphinois|haute bourgeoisie|haute école|
je m'en fous|jeune fille|lettre de cachet|mal du siècle|matelot|moi aussi|mousseline|moules marinières|nom de théâtre|nouveau roman|objet de vertu|
on dit|par exemple|pas de trois|passe-partout|peau de soie|pièce d'occasion|pièce montée|pied noir|poisson d'avril|pommes frites|pousse-café|
premier cru|qui vive|reculer pour mieux sauter|revanchism|rouge et noir|salon des refusés|sauve qui peut|tête de cuvée|trente et quarante|troisième|
valet de chambre|vin de table|voici|voyeurisme|yogini|chakras|atman|brahman|samadhi|asanas|mudra|sutras|veda|vedas|vedic|vedanta|upanishad|upanishads|
prasad|avidya|maya|leela|shakti|kundalini|tantric|anicca|bodhi|arhat|jhana|prajna|sanskrit|dalit|dharmic|jugaar|pucca|chai latte|roti|raita|pakora|
sambar|thali|tiffin|dabba|dabbawala|halwa|ladoo|kulfi|paan|saree|salwar kameez|lungi|rangoli|diwali|holi|navratri|veena|sarod|santoor|bhangra|kathak|
bharatanatyam|bollywood|tollywood|desi|burra sahib|raj|nawab|nizam|sannyasi|rishi|yatra|panchayat|lakhs|crores|achha|accha|yaar|bhai|babuji|chalo|
jai hind|a capriccio|adagietto|alla marcia|allegro ma non troppo|amoroso|animato|appassionato|arancini|arioso|baldacchino|bambino|barcarolle|
basso profundo|belvedere|ben trovato|biennale|bocce|bottega|bresaola|buffo|buon appetito|buon giorno|buona sera|buona notte|cacciatore|calzone|
camerata|cantus firmus|capiche|capo di tutti capi|castrato|col legno|con amore|concertante|concertino|condottiere|condottieri|cornetto|dilettanti|
divertimento|dolcissimo|doppio movimento|duomo|farfalle|forzando|fritto misto|fugato|furioso|gelateria|gorgonzola|grandioso|grissini|la bella figura|
lamento|largamente|lasagne|menefreghismo|meno mosso|mortadella|ossobuco|panini|panino|parmigiano reggiano|passacaglia|piacere|pomodoro|prestissimo|
primavera|primo|punto|putto|ristorante|ritenuto|scordatura|scungilli|sinfonietta|soave|solfeggio|spaghetti alla carbonara|spumante|stretto|tessitura|
trattoria|tutti frutti|una corda|verismo|vivacissimo|ab urbe condita|absente reo|accessit|ad astra per aspera|ad captandum|ad honorem|ad litem|
ad majorem dei gloriam|ad maiorem dei gloriam|aegrotat|alea jacta est|amor patriae|anima mundi|anno mundi|arcanum|arcana|argumentum e silentio|
ars poetica|audi alteram partem|aut caesar aut nihil|ave atque vale|beatae memoriae|bellum omnium contra omnes|bene merenti|bonum commune|
cadit quaestio|caeteris paribus|camera obscura|causa sui|cave canem|cetera desunt|consensus gentium|contra mundum|copia verborum|coram populo|
corpus juris|cursus honorum|damnatio memoriae|de mortuis nil nisi bonum|de omnibus dubitandum|deus absconditus|dies irae|divide et impera|
docendo discimus|dulce et decorum est pro patria mori|editio princeps|ego te absolvo|et alia|et alii|ex animo|felix culpa|fiat justitia ruat caelum|
fidei defensor|gloria in excelsis deo|gradus ad parnassum|habemus papam|hic jacet|homo faber|homo ludens|homo economicus|horribile dictu|
humanum est errare|ignorantia juris non excusat|imago dei|in hoc signo vinces|incipit|intra muros|intra vires|ipsissima verba|ipso jure|jus gentium|
jus primae noctis|jus sanguinis|jus soli|locus standi|lorem ipsum|lorem ipsum dolor sit amet|magna carta|magnificat|mala prohibita|manu propria|
mare clausum|mare liberum|mater familias|materfamilias|miserere|more majorum|more maiorum|motu proprio|nemo judex in causa sua|noli me tangere|
nolle prosequi|non obstante|non omnis moriar|non placet|nosce te ipsum|novus homo|nullius in verba|nunc dimittis|odi et amo|omnia vincit amor|
onus probandi|opus dei|ora pro nobis|parens patriae|particeps criminis|pax|pax britannica|peccavi|per ardua ad astra|per aspera ad astra|
perpetuum mobile|post bellum|praemonitus praemunitus|primum non nocere|quid nunc|quod erat faciendum|res gestae|res publica|sanctum sanctorum|
semper paratus|senatus populusque romanus|seriatim|sic semper tyrannis|silentium|sola fide|sola scriptura|solvitur ambulando|spiritus mundi|
stupor mundi|suo motu|timeo danaos et dona ferentes|uberrima fides|ultima ratio|ultima thule|una voce|ut infra|vademecum|verbatim et literatim|
verbum sap|virginibus puerisque|vis a tergo|vis major|vita brevis|vivat|schlepp|schlimazel|schnozz|schtick|shtetls|shmear|shmatte|treif|traif|
meshuggah|meshugge|mazal tov|bris|chuppah|huppah|kippah|kippa|tallit|tefillin|mezuzah|hanukkah|chanukah|hanukiah|sufganiyah|bialy|kugel|kreplach|
matzah|rugelach|gefilte fish|oy gevalt|gevalt|goyim|goyish|schnorrer|shabbos|shiva|sheitel|shul|yeshivah|yente|yiddishkeit|yontif|tchotchkes|tsuris|
tsoris|zayde|bubbe|bubbie|bupkis|chazzer|chotchke|dreck|farkakte|ferklempt|fress|gonif|ganef|haimish|heimish|macher|mavin|mamzer|megillah|mishpocha|
mishpacha|nachas|naches|punim|shamus|shnook|shonda|shvitz|schvitz|tushie|tuchus|tukhes|zhlub|schlub|kabala|qabalah|torah|talmud|talmudic|mishnah|
halacha|halakhic|aggadah|haggadah|teshuvah|tzedakah|chesed|kavanah|shekhinah|shechinah|kibbutznik|moshav|klezmer|insha'allah|bismillah|habibti|yallah|
salaam alaikum|hadiths|chador|abaya|jilbab|keffiyeh|kufiya|mujahideen|umrah|ramadan|ramadhan|eid|suhoor|minbar|shaykh|houmous|tahina|baba ganoush|
baba ghanoush|tabouli|shwarma|kabob|shish kebab|kofta|kibbeh|zaatar|tajine|halva|mezze|manakish|fattoush|ful medames|mansaf|maqluba|shisha|nargile|
souq|caravanserai|kasbah|casbah|medina|riad|hammam|diwan|ombudsperson|gravadlax|löyly|jantelagen|law of jante|allemansrätten|fjeld|tjern|skald|
skaldic|berserker|valkyrie|valhalla|ragnarök|yggdrasil|mjölnir|polderen|polder model|boers|boerewors|braai|lekker|klompen|stroopwafels|hagelslag|
bitterballen|jenever|genever|datcha|borsch|bliny|pierogies|tsarina|tsarevich|izba|nostrovia|na zdorovye|matrioshka|dezinformatsiya|narodnik|duma|
kremlin|kremlinology|solyanka|zakuska|stakhanovite|kolkhoz|sovkhoz|kulak|kulaks|storge|chronos|katharsis|apatheia|gymnasion|oikos|oikonomia|
gnothi seauton|panta rhei|hoplite|symposia|halloumi|dolmades|dolma|dolmas|loukoumades|kalimera|yassou|yia sou|efharisto|puszta|pálinka|tokaji|
kiełbasa|kolache|kolaches|slivovitz|ćevapi|burek|ajvar|rakija|kilim|yoghurt|pilau|plov|simit|çay|efendi|janissary|mana|hongi|tiki|ta moko|ʻohana|
lūʻau|tabu|barramundi|yakka|corroboree|dreamtime|asante|asante sana|karibu|indaba|lobola|sangoma|jollof|fufu|injera|berbere|teff|mzungu|juju|vodou|
djembe|kente|kwanzaa|kwaito|amapiano|highlife|afrobeat|afrobeats|chimichurri|asado|alfajor|alfajores|milonga|bandoneón|pisco|altiplano|huaca|quipu|
khipu|pachamama|ayahuasca|chicha|guanaco|pulque|tlayuda|elote|esquites|tlacoyo|nopal|nopales|xoloitzcuintli|saudades|favelas|tudo bem|fado|farofa|
churrascaria|brigadeiro|pastéis de nata|vinho verde|mandioca|carioca|paulista|forró|axé|jeitinho|wi-fi|merleau-ponty|levi-civita|navier-stokes|
runge-kutta|crank-nicolson|gauss-seidel|floyd-warshall|diffie-hellman|gram-schmidt|sturm-liouville|cauchy-schwarz|radon-nikodym|arzelà-ascoli|
bolzano-weierstrass|heine-borel|stone-weierstrass|calabi-yau|saint-saëns|rimsky-korsakov|aix-en-provence|chiang mai|porto alegre|uttar pradesh|
tamil nadu|gc-ms|lc-ms|uv-vis|sars-cov-2`

var spellCaps = wordSet(`afm aic als anu aot api auc bce bic bjt bsc bwa cbt cio cmu daw dba dbm dbt dfg dnf ema ent erc esa esc esi evp fba frs gev gpa gwh hol hpa hsm iam iou iqr ito kev kms kpa kpi kth lse ltr mae mah mev mkl mlp mof mpa mpl msc msv mwh nmr npu ocd okr ovh pcr pka pki ppb ppi pty qtl rct roc roi rtl sas scp sem snp sre srl sso stm svp tbc tem tev thz tla tpm tpu twh ucl vae vit vst xrd xss yau`)

var spellWords = wordSet(`a11y aarhus ababa abaqus abelian acetylation acetylcholine achaemenid achiral actix adadelta adagrad adalimumab adamw addis addon addons adenoma
adenoviral adenovirus adjuvant adjuvants adorno aeolian afm agamben agda agpl agroecology agroforestry ahmedabad aic akaike akamai alegre alexnet
algol algorithm2e algorithmicx alicante aliquot aliquots allelic allemande allomorph als altgr althusser amd64 amicus aminoacid ampere amqp amsmath
amssymb amsthm anaphora anaphoric andhra anova ansys antialiased antialiasing anticodon antiderivative antiderivatives antifungal antimicrobials
antipsychotic antipsychotics antiqua antiretroviral antwerpen anu anxiolytic anyon anyons aot aotearoa api apixaban apostille appellee applicative
arara arbitral arcgis archaeal archimedean arendt argmax argmin arima arnoldi artinian arzela asana ascender ascenders ascii asciidoc ascoli asic
asics astro astrobiology astrocyte astrocytes atm atorvastatin auc auprc auroc autocorrelation autodiff autoethnography autoformat autograd autoindent
automorphism automorphisms autopair autophagy autoscale autoscaling autotools avenir avro avx avx2 axiomatization axion axions axonal azithromycin b2c
backlink backlinks backmatter backprop bacteriophage bacteriophages badiou baire bari bartok basename baskerville bauman bazel bce beamer belem bembo
beng benjamini benzodiazepine benzodiazepines bevacizumab bhabha bhubaneswar biber biblatex bic bidi bielefeld bihar bijection bijections bijective
bioavailability bioconductor bioengineering biofuel biofuels biolinum bioluminescence biomaterials biomechanics bioremediation biostatistics
birefringence birefringent bivector bjt blackletter blas blazar bleu blueshift bochum bodoni bolzano bonferroni booktabs borel boson bosons bourdieu
bowtie braga brasilia breusch bruges brugge bsc btw buenos buildsystem bulma bwa bzip2 cadential calabi calibri calloc calorimeter calorimetry caltech
cambria cancelation canonicalization canva capslock captcha carcinogenesis cardiomyocyte cardiomyocytes caron cartagena cartan cartesianism cas9
cascadia caslon castells catania cataphora cayley cbor cbt cc0 ccpa cdna centos centromere certiorari cetz cgo chaconne changeset changesets charis
chebyshev chelate chelation chemiluminescence chemokine chemokines cheq chiang chimerax chiral chirality chmod cholesky cholinergic chown christoffel
cifar cio ciprofloxacin cisplatin citalopram citekey citekeys citeproc civita cjk clades cleveref clion clojurescript clozapine cmarker cmu cnrs coap
codebook codegen codeigniter codepoint codepoints codicology codly codomain codomains coffeescript cohomological cohomology coimbra colbreak
colorectal comptime comsol conda confocal consolas consteval constexpr copolymer copolymers coprimality coprime copyedit copyediting copyeditor coq
cordoba coreml corrigenda corrigendum courant courante cov covariate covariates covector covectors cp2k cpp cran cron cronbach crontab csl csquotes
csrf css csv ctheorems cublas cudnn cusco cyrillic cython cytokine cytoskeleton cytosol cytosolic daad daegu daejeon dagster danang daoism darmstadt
databricks dataframe dataframes datapoint datapoints datatypes daw daws dba dbm dbt decarbonisation decarbonization decile deciles deconvolution
deepspeed definitional degc dehyphenate deictic deinitialize deixis dejavu deleuze demethylation denormal denormals dequeuing deseq2 deserialise
devanagari devdependencies devirtualization devirtualize devsecops dfg dhcp diachronic diagraph diastereomer didot diffeomorphic diffeomorphism
differance diffie digitalocean dimers dirname dnf docusaurus docx dodecaphonic doi dois dominator dominators dopaminergic doxorubicin doxycycline
doxygen dphil dplyr duckdb duodecimo durbin durkheimian dusseldorf dvorak dyslipidemia dyspraxia ebola ebook ebooks ecdsa echocardiogram
echocardiography ecommerce ecto ed25519 eddsa eeprom eigen eigendecomposition eigenfunction eigenfunctions eigenspace eigenspaces eigenstate
eigenstates eindhoven elasticnet electrocatalyst electrochemical electrochemistry electroluminescence electrophysiology eleventy ema emacs embolus
emdash enantiomer enantiomers endash endnote endnotes endofunctor endofunctors endomorphism endosome endosomes enforceability enharmonic enqueuing ent
enthalpies enthalpy entropic enumitem epfl epitope epitopes eps epsrc epub eqtl erbil erc erfurt ergodic ergodicity esa esbuild esc escitalopram esi
espoo etc eth etude etudes evernote evp excitons exome exptime f32 f64 fancyhdr fanon fastapi fastify fastly fasttext faure fba fediverse fenics
ferroelectric fibroblast fibroblasts fibromyalgia fido2 filepaths finalizer finalizers finetune finetuning fira firacode firenze fixme fletcher flink
florianopolis fluentd fontspec fortepiano fournier fprintf fraenkel fraktur fraunhofer frechet fredholm frege freiburg freng frequentist frobenius
frontmatter frs frse frutiger fsdp ftir fubini fullerene fullerenes functorial furigana futex futura gaba gabaergic gadamer galerkin garamond
gastroenterology gatk gaussians gbps gcc gcp gdna gelu gemma generalisability generalizability geneve genova gentium geoinformatics geomorphology
geospatial geostatistics gev ggplot ggplot2 gguf giddens gif gigue gini gitea gitignore glaciology glia glial glibc glioblastoma glioma glossarium
glutamate glutamatergic glycaemic glycosylation gmbh gnss godoc goffman gofmt goland golang gorecki goroutine goroutines gothenburg gottingen gpa
gramsci granger graphene graphicx grassmann graviton gravitons graz gromacs groningen grotesk groupoid groupoids guattari guids gunzip guwahati
gwangju gwas gwh haar haarlem habana habermas habitus habsburg hadamard halle haloperidol hamiltonians handel hannover hapi haplotype
haplotypes haraway hardlink haryana hashset hashtable hasura hayagriva hdf5 hdfs helicase heliophysics helvetica hepatology heraklion hermeneutic
hermeneutics hessians heteronormativity heterophony heteroscedastic heteroscedasticity heterozygosity hetzner hexatonic higgs hipaa hippocampal
histone histones historiographical hoare hobbesian hochberg hoefler hol holder holm homomorphic homomorphism homomorphisms homophonic homoscedastic
homoscedasticity homotopies homotopy homozygosity horkheimer horovod hotfix hotfixes hpa hplc hsm html htmx http2 http3 huggingface humean
hydrogeology hydrological hypercholesterolemia hyperglycaemia hypergraph hypergraphs hyperlipidemia hyperplanes hyperref hypersphere hypersurface
hypoglycaemia hypotension i32 i386 i64 iaas iam iatrogenic icymi idempotence idempotents idris ietf iff illocutionary imagenet immediates immunogenic
immunogenicity immunotherapies immunotherapy incheon inconsolata indesign infima infimum infliximab initialiser initializer initializers injective
inkscape inlinable inode inodes inria inserm insulinoma integrable integrand integrands interdisciplinarity interferometer interferometric
interferometry interletter interleukins interpunct interrater interword intron introns ints intubation invertibility invertible iosevka iou ipython
iqr isentropic isize isochoric isoform isoforms isomorphisms istio ito izmir jabref jacobian jacobians jaeger janacek janeiro janson jax jena jenson
jfet johor jose jotai jpeg jpg json jsonl jujutsu jupyter jupyterlab justiciability justiciable k8s kahler kaist kakoune kaon kaons kaplan karlsruhe
karman karnataka katex kbps kcal keepalive kerala keras keratinocyte kerberos kev keybinding keybindings keypair keypairs kibana kinases kinetochore
kmol kms knex knitr koa kodaly kolmogorov koln koma korsakov kosaraju kpa kpi kpis krakow kripke kruskal krylov ksh kth ktor kuala kubernetes kumasi
kurtosis kutta l10n lacan lagrangean lagrangians laguerre lammps lanczos laozi lapack laplacians latexmk latour launchd lausanne lcds leibnizian
lemmatization lemmatize lentiviral lentivirus leptokurtic letterpaper letterspace letterspacing leuven levene levinas libc libertinus liege ligand
ligands ligase ligeti lightgbm lightroom lightyear likert lilaq liminf limma limnology limsup lindelof linearizability linearizable linebreak linkerd
linode linux linz liouville lipschitz lisboa livelock livelocks liveview livewire lncrna lockfree locrian loglikelihood logseq logstash longtable
looper lorazepam lovelace lse lsp lstlisting ltr lualatex lubeck lucerne lucida lugano luhmann lumpur lund luxor luzern lyapunov lyotard lysosome
maastricht macau maclaurin mactex macular mae magdeburg magnetar mah mainmatter mainz makefile makeindex malaga maldi malloc malmo manaus manova mape
markdown markovian marrakech marseille mathematica mathjax mathml matlab matplotlib mbar mcmc medellin mediant medievalism memcpy memoisation memoise
memset mendeley meng menlo mergeable merleau merriweather messagepack metaanalysis metabolome metabolomic metabolomics metagenomic metagenomics
metaheuristic metaheuristics methylated methylation mev microbenchmark microbenchmarks microbiota microglia micromolar micronaut microtonal
microtonality microtype microtypography middleend miktex milano millimolar minibatch minibatches miniconda minifier minkowski minkowskian mirna
misspelt mitex mixin mixins mixolydian mixtral mkdocs mkl mlops mlp mlps mlx mmap mmhg mmol mnist mobx modularise modularize mof mofs mol molality
molarity monadic monocyte monocytes monoid monoids monomorphisation monomorphization monophony monophyletic montpellier montreal morphism morphisms
mpa mphil mpi mpl mrsa msc msgpack msv mtdna mtls multicol multigraph multinomial multirow multivector munchen munster muon muons musl mutator
mutators mwh n.b. nadam nadu nafld nano nanomaterial nanomaterials nanomolar nanoscale nanostructure nanostructures nanowire nanowires napoli naproxen
nash natbib nats navbar navier naypyidaw nccl necroptosis neoplatonic neovim nephrologist nephrology nesterov nestjs netbeans netcdf netnography netty
neumann neurodegenerative neurodevelopmental neuroinflammation neuropathy neurotypical nextflow nft nfts nginx nicolson nietzschean nijmegen nikodym
nilpotent nim nivolumab nixpkgs nltk nmol nmr nodejs noether noetherian noexcept nonbinary nonces nonconvex nondifferentiable nonintegrable
nonlinearity nonnegative nonsingular noradrenaline nosocomial noto notosans notoserif novation nozick npu ntnu nullptr numlock nurnberg nussbaum nuxt
nvim nwchem ocd ockham odisha odt offboarding ogonek okr okrs olanzapine oleds oligodendrocyte oligomer oligomers onclick oncogenic onedrive onenote
onnx ontologies opamp openblas opencl openfoam openmp openssh openssl openstreetmap opentelemetry openvino operationalise operationalization
optoelectronic optoelectronics optogenetics orca orcid orthogonalization orthogonalize orthonormal osteopenia ostinati ostrava otf otolaryngology
ottonian ovh oxifmt paas paclitaxel pacman padova padua pagebreak pagesize palaeoclimate palaeography palatino paleoclimate palo papersize papyrology
parametrise parametrization parametrize parametrized paraphyletic part partita partitas passacaglia passau pathogenesis pathophysiology pathwidth
patras paulo paxos pbft pcie pcr pdf pdflatex peano peft pembrolizumab penh pentatonic perlocutionary perovskite perovskites peroxisome perugia petrov
petsc pgdn pgf pgfplots pgup pharmacodynamics pharmacokinetic pharmacokinetics phenomenography phnom phonons phosphatase phosphatases photocatalysis
photocatalyst photodetector photodiode photodiodes photogrammetry photoluminescence photovoltaics phrygian phuket phylogenetic phylogenetics
phylogenies physica picard picomolar piketty pilcrow pinit pion pions pipx pka pki plantin plasmid plasmids plasmons platykurtic plex plotly png pnpm
podman poincare polanyi polariton poller polyclonal polyglossia polylogarithmic polylux polypeptide polypeptides polyphyletic polytime polytope
polytopes polytropic ponty positionality posix postcolonialism postcss postgis poststructuralism poznan ppb ppi ppt pradesh praha prandtl preeclampsia
prefetch prefetching preimage preimages presymptomatic presynaptic printf prisma problematise problematization problematize prodromal prosodic
prosopography protease proteases proteome proteomic proteomics protobuf protoplanetary protostar prtsc pspace psychometrics pts pty pubmed purescript
pycharm pydantic pymol pypy pyroelectric pyspark pytest qed qgis qlora qpcr qtl quantile quantiles quarkus quasiconvex quasilinear quasiparticle
quasiparticles qubit qubits quebec queenstown quetiapine qutrit qwen rabbitmq racemic rachmaninov rajasthan raleway ranciere raspberrypi raspbian
ravenna rawls rbac rct rcts rdkit realloc recaptcha redshift reductant redux regensburg regressor regressors regularizer rennes reparameterization
reparametrize repl replicability resnet restructuredtext retinopathy rhel rheumatology ricardian ricci ricoeur riemannian riesz rimsky risperidone
rituximab rivaroxaban rlhf rmse rmsprop roberta roboto robotomono roc rocq roi rollup rostock rotorua rrna rstudio rsync rtf rtl rubygems runbook
runbooks runge rustc rustdoc rustup rwlock rxjs sabon saens sagemath salamanca salzburg saml samtools sana'a santo sarabande sarsa sas sassanid satie
scanf scanpy schedulable schonberg schrodinger schur schwarz scipy scopus scotus scp scrartcl scrbook scrreprt scss seaborn seaorm segoe seidel sem
semigroup semigroups sentencepiece seq2seq sequelize serde serialism serializability serological seronegative seropositive seroprevalence serotonergic
sertraline severability sevilla sftp sharjah shostakovich showybox siena siggraph sigmoid signup sigplan simmel simplices simplicial simula
simvastatin sirna siunitx sizeof skewness sklearn skyrmion smallcaps smalltalk smirnov smithian snakemake snp snps sobolev sociolinguistics socs
softmax soliton solitons spacy spdx spearman spectrograph spellchecker spinlock spinlocks spinor spinors spivak spliceosome springboot sprintf spss
sqlx sre srl sso ssri ssris stata statin statins statusbar steatosis stemmer stereoisomer stix stixtwo stm stoichiometric stoichiometry stratonovich
strcpy strlen sturm subcaption subclasses subcortical subgraph subgraphs sublinear submanifold submanifolds submediant subproblem subproblems
subquadratic subrepo subring subrogation subsampling subspaces substoichiometric subtyping sudo suiji summand summands supabase superclass
superclasses supertype supertypes suprema supremum surjection surjective svg svp sweave sylow symfony systemverilog tablem tablex tabularx tahoma
tailwindcss tampere tanh tarjan tbc tbd tbps tcolorbox tcsh telangana telomerase telomere telomeres tem tensorial tensorrt tev tex texlive texshop
texstudio texworks thermistor thermodynamically thermosphere thomist threadsafe threeparttable thrombocyte thz tidyverse tikhonov tikz tilburg timbral
timescaledb tinymist tirana titlesec titrant tla tldr tlmgr tocloft todos tokenise tokeniser tokio toml tonelli torino torr tortfeasor tortious
totient touying tpm tpu tpus traefik tramadol transcriptase transcriptome transcriptomic transcriptomics transdisciplinary transfected transfection
transferability trastuzumab treebank treebanks treewidth trigram trigrams trilinos trimer trino trna tromsø tsv ttc ttf tubingen tukey tumorigenesis
turku tvos twh tychonoff typc typecheck typechecker typechecking typeclass typeclasses typedef typeorm typslides typst typstfmt typstyle u16 u32 u64
ubiquitin ubiquitination ucl uglify uint ukri umayyad underfit underfitting undersampling unescape unescaped unescaping unexported unicode unigram
unimodal unipotent univers unix unligated unmarshal unmarshaler unmarshalling unparsed unregister uppsala urumqi urysohn usize utf uttar vae vaes
valladolid valparaiso vancomycin varchar varistor vasp vectorise venezia verdana verilog virion virions visionos vit vitest vitro vits vivo vllm vmax
vmin voir volcanology volterra vscode vst w3c warranto warshall warszawa wasm webauthn weberian webmail webp webpage webpages webstorm weibull weimar
welch weyl wget whatwg wiesbaden wifi wikidata wilcoxon wilk winget wlog woff woff2 word2vec wordometer wordpiece workstream workstreams wrocław
wronskian wuppertal wurzburg xcolor xelatex xgboost xhtml xindy xits xml xps xrd xss yaml yandex yau yogyakarta zaragoza zarr zebraw zermelo zeromq
zettelkasten zhuangzi zika zipf zipkin zizek zoonosis zoonotic zotero zsh zstd zurich zustand łodz`)

var foreignWords = map[string]map[string]bool{
	"de": wordSet(`abend aber abhangig abschnitt absicht acht achtung ahnlich ahnung aktuell alle allein allem allen aller alles allgemein alltag alte altem alten alter
altes anbieten ander andere anderen anderer anderes andern andert anerkennen anfang anfangen angeben ankommen anlage annehmen anrufen ansehen ansicht
anspruch antrag antwort antworten antwortet anzahl april arbeit arbeiten arbeitet arbeitete arzt aspekt ass auch auf aufgabe aufhoren aufmerksamkeit
aufnehmen aufs aufstehen auge augen augenblick aus ausdruck ausfuhrlich ausgabe ausgehen aussage aussehen ausser aussere ausserhalb ausstellung
auswahl bahn bahnhof bau bauen baum baume baut beachten bedarf bedeuten bedeutend bedeutsam bedeutung bedingung befinden begann begegnung beginnen
beginnt begonnen begriff behandeln behaupten behorde bei beibringen beide beiden beim beispiel beitrag bekam bekannt bekommen bekommt beliebt bemerken
benutzen beobachten bereich bereits berge bericht berichten beruf beruhmt beschaftigen beschreiben beschreibung besitzen besonders besser beste
bestehen bestimmen bestimmt besuch besuchen beteiligen betrachten betreffen betrieb bett beurteilen bevolkerung bevor bewegen bewegung beweis beweisen
bezahlen bezeichnen beziehen beziehung bezug bibliothek bieten bild bilden bilder bildung bisherig bist bitte blau bleibe bleiben bleibt blick blieb
bloss blume blumen blut boden bose brachte brauchen braucht brauchte braun breit bringen bringt brot bruder buch bucher buchern buhne bund burger
charakter da dabei dachte dafur dagegen daher damals damen damit danach danke dann darf darfst darstellung darum das dass dauernd dein deine deinem
deinen deiner dem denke denken denkt denn der deshalb deswegen deutlich deutsch deutsche deutschen deutscher deutsches dezember dich dichter dichtung
dienen dienst dienstag diese diesem diesen dieser dieses dinge direkt diskutieren doch donnerstag dorf dort draussen drei dreissig drinnen dritte
dritten dritter druck drucken du dumm dunkel durch durchfuhren durfen durfte eben ebene ehe eigen eigene eigenen eigener eigenes eigentlich eignen ein
eindruck eine einem einen einer eines einfach einfluss einfuhren eingehen einheit einleitung eins einsatz einsetzen einzeln einzig eltern empfehlen
empfehlung ende enden endet endlich energie englisch entdecken enthalten entlang entscheiden entscheidend entscheidung entschuldigung entsprechen
entsprechend entstand entstehen entsteht entstehung entwickeln entwickelt entwicklung erde erfahren erfahrung erfassen erfolg erforderlich erfullen
ergeben ergebnis ergebnisse erhalten erheblich erhohen erinnern erinnert erkennen erkenntnis erklaren erklart erklarung erleben ermoglichen ernahren
ernahrung ernst erreichen erreicht erscheinen erste ersten erster erstes erwarten erwartung erweitern erzahlen erzahlt erziehung essen etwa etwas euch
euer eure eurem euren eurer europaisch ewig fach fahigkeit fahre fahren fahrst fahrt falle fallt falsch familie fand farbe februar fehler feld fenster
fertig feststellen feuer fiel figur finde finden findet firma fisch flache fleisch flugzeug fluss folge folgen folgt fordern forderung forscher
forschung fortschritt fortsetzen frage fragen fragt fragte franzosisch frau frauen frei freiheit freitag fremd freude freund freunde freundin
freundlich frieden froh fruh fruhling fruhstuck fuhlen fuhlt fuhlte fuhr fuhren fuhrt fuhrte funf fur furchten furs fuss fusse gaben galt ganz ganze
ganzen ganzer ganzes garten gearbeitet gebaude gebaut gebe geben gebiet geblieben gebracht gedacht gedanke gedanken gedicht geehrte geehrter gefahr
gefahren gefallen gefragt gefuhl gefuhrt gefunden gegangen gegeben gegen gegensatz gegenstand gegenuber gegenwart gegessen gehabt gehalt gehalten gehe
geheissen gehen geholfen gehoren gehort gehst geht geist geistig gekannt gekommen gekonnt gelassen gelaufen gelb gelebt gelegen gelernt gelesen gelten
gemacht gemass gemeinde gemeinsam gemuse genannt genau geniessen genommen gericht gering gern gerne gesagt gesamt geschaft geschehen geschichte
geschrieben gesehen gesellschaft gesetz gesicht gespielt gesprach gesprochen gestalten gestanden gestellt gestern gestorben gesucht gesund getan
getragen getroffen getrunken gewahren gewalt gewann gewesen gewicht gewinnen gewinnt gewiss gewohnlich geworden gewusst gezeigt gezogen gibst gibt
ging gingen glaube glauben glaubt glaubte gleich gleiche gleichzeitig gluck glucklich gott grau grenze gross grosse grossem grossen grosser grosses
grosste grun grund grunde grundlage grundsatzlich gruppe gruss grusse gute gutem guten guter gutes habe haben habt halb halfte hallo halt halten hande
handen handlung hasslich hatte hatten hattest hattet haufig hauptstadt haus hause hauser hauses heimat heiss heissen heisst helfen herbst herr herren
herrlich herrn herstellen herz herzens herzlich heute hielt hier hiess hilfe hilft himmel hin hinten hintergrund hinweis hinweisen historisch hoch
hoffen hoffnung hofft hoffte hohe hohen hoher horen hort horte hund hundert ich idee ihm ihn ihnen ihr ihre ihrem ihren ihrer ihres im immer indem
inhalt innere innerhalb ins interesse interessieren irgendwo isst ist ja jahr jahre jahren jahres jahrhundert januar jede jedem jeden jeder jedes
jedoch jemand jene jener jenes jetzt jeweils judisch jugend juli jung junge jungen junger juni kaffee kalt kam kamen kampf kann kannst kannte kapitel
karte katholisch katze kaufen kauft kaufte kaum kein keine keinem keinen keiner keines kennen kennt kenntnis kindern kindes kirche klar klaren klasse
klassisch klein kleine kleinem kleinen kleiner kleines kleinste klug knapp komme kommen kommission kommst kommt konflikt konkret konnen konnt konnte
konnten kopf korper kraft krank kreis krieg kritik kuche kuhl kultur kulturell kummern kunftig kunst kunstlerisch kurz kuste lacheln lage lander
landern landes landschaft lang lange langen langer langes langsam las lassen lasst lauf laufen lauft laut leben lebendig lebens lebt lebte lediglich
legen legt legte lehre lehrer leicht leiden leider leise leisten leistung leiten lernen lernt lernte lesen leser letzte letzten letzter letztes leute
leuten licht lieb liebe lieben lieber liebes liebt liebte liefern liegen liegt liess liest literatur losen losung luft mache machen machst macht
machte magst mai mal manche mancher manchmal mangel mann manner mannern mannes markt marz mass massnahme meer mehr mehrheit mein meine meinem meinen
meiner meines meinung melden menge menschen menschlich methode mich militarisch millionen minuten mir mit mitglied mittag mitte mittel mittlere
mittwoch mochte mochten mogen moglich moglichkeit monat monate mond montag morgen mude mund musik mussen musst musste mussten nach nachdem nachricht
nachste nachsten nachster nacht nachte nahe nahm namen namens namlich nannte nase natur naturlich neben negativ nehme nehmen nein nennen nennt nett
neu neue neuem neuen neuer neues neun nicht nichts nie niemals niemand nimmst nimmt nirgends noch notig notwendig november nur nutzen oben oberhalb
obst obwohl oder offen offenbar offentlich offentlichkeit offnen offnet ohne ohr ohren oktober ordnung organisation ort partei passieren personlich
pferd pflegen pflicht philosophie planen platz politik politisch positiv praktisch preis prima privat probleme programm projekt prozess prufen prufung
punkt qualitat rahmen raum recht rechtlich rechts rede reden regel regelmassig regeln regen regierung reich reichen reihe reise reisen reist religios
richtig rief rolle rufen ruft ruhe ruhig sache sachen sagen sagst sagt sagte sah sahen sammlung samstag sass satz schade schaffen schauen scheinen
scheint schicken schien schiff schlafen schlaft schlecht schlief schliessen schliesslich schliesst schloss schnee schnell schon schone schonem schonen
schoner schones schonste schreiben schreibt schrieb schritt schuld schule schuler schutz schutzen schwach schwarz schweigen schwer schwester schwierig
schwierigkeit sechs seele sehe sehen sehr seid sein seinem seinen seit seitdem seite seiten sekunde selber selbst selbstverstandlich selten seltsam
senden september setzen setzt setzte sich sicher sicherheit sichern sicht sie sieben siehst sieht sind sinn sitz sitzen sitzt sobald sofort sogar
sogenannt sohn solange solche solcher solches soll sollen sollst sollt sollte sollten sommer sondern sonne sonntag sorgen sowie sozial sozusagen spat
speziell spielen spielt spielte sprach sprache sprachen sprachlich sprechen spricht spuren staat stadt stadte stadten stammen standig starb statt
stehen steht steigen stelle stellen stellt stellte sterben sterne stimme stimmen stirbt stoff stolz storen strasse streiten struktur stuck studenten
studie studieren studium stufe stuhl stunde stunden suche suchen sucht suchte tage tagen tages tanzen tatsache tausend technik technisch teil teile
teilen teilnehmen thema theoretisch theorie tief tiere tisch titel tochter tod traf tragen tragt trank traum traume traumen traurig treffen trifft
trinken trinkt trotz trotzdem tschus tschuss tue tur tust typisch uber uberall uberhaupt uberlegen ubernehmen uberraschen ubers ubersetzen ubersetzung
ubrig umfangreich umfassen umgebung unbedingt universitat unmoglich unser unsere unserem unseren unserer unten unterhalb unternehmen unterricht
unterscheiden unterschied unterschiedlich unterstutzen untersuchen untersuchung urlaub ursache ursprunglich urteil urteilen vater veranstalten
verantwortlich verantwortung verbessern verbinden verbindung verbringen verdienen verein vereinbaren verfahren verfasser vergangen vergangenheit
vergass vergessen vergisst vergleichen verhalten verhaltnis verhindern verkaufen verlag verlangen verlassen verlauf verlieren verliert verlor verloren
vermeiden vermuten veroffentlichen verschieden verschiedene verschiedenen verschwinden versprechen verstand verstanden verstehen versteht versuchen
versucht versuchte vertrag vertreten verursachen verwaltung verwenden viel viele vielen vielleicht vier vogel volk volkes voll vollstandig vom von vor
vorbereiten vorig vorkommen vorne vorschlag vorschlagen vorstellen vorteil wachsen wachst wahl wahlen wahr wahrend wahrhaft wahrheit wahrscheinlich
wald wandel wandern wann ware waren warf warst warten wartet wartete warum wasser wechseln weg wegen wehren weiblich weil wein weise weisen weiss
weisst weit weiter welche welchem welchen welcher welches weltweit wem wenden wenig wenige wenigen weniger wenn wer werde werden werdet werfen werk
wert wesen wesentlich weshalb wessen wichtig wichtige wichtigen wichtiger widmen wie wieder wiederholen wieso willkommen willst wir wird wirft wirken
wirklich wirklichkeit wirkung wirst wirtschaft wirtschaftlich wissen wissenschaft wissenschaftlich wo woche wochen woher wohin wohl wohnen wohnt
wohnte wohnung wollen wollt wollte wollten worden worte worten worter wuchs wunderbar wunsch wunschen wurde wurden wusste zahl zahlen zahlreich zahlt
zehn zeichen zeichnen zeigen zeigt zeigte zeit zeiten zeitung zentral zentrum zerstoren ziehen zieht ziel ziemlich zimmer zitieren zog zu zuerst
zufrieden zug zugleich zukunft zuletzt zum zunachst zur zusammen zusammenhang zusatzlich zustand zustandig zwanzig zwar zweck zwei zweifel zweite
zweiten zweiter zwingen zwischen zwolf`),
	"fr": wordSet(`absolu accepter accompagner accorder acheter achever activite actuel actuelle admettre adresser affaire affirmer age agir ai aide aider aie aient aies
ailleurs aime aiment aimer aimes aimez aimons ainsi ait ajouter allait alle allee allemand allemande aller allez allons alors ame ami amie amies amis
analyse ancien ancienne anglais anglaise annee annees aout apercevoir apparaitre apparence appartement appartenir appel appele appeler appelle
apporter apprendre approcher apres arbre arreter arrive arriver assez assurer atteindre attendre attendu au aucun aucune aujourd'hui aurai auraient
aurais aurait aurez aurions aurons auront aussi automne autorite autre autrefois autres avaient avais avait avancer avant avec avenir avez aviez avion
avions avis avoir avons avril ayez ayons baisser bas basse bateau battre beaucoup beaute beaux besoin bien bientot bienvenue blanc blanche bleu bleue
boire bois boit bon bonheur bonjour bonne bonnes bons bonsoir bouche bouger briller brun ca cacher caractere cas casser ce ceci ceder cela celle
celles celui centre certaine certaines certains ces cet cette ceux chacun chacune chambre change changement chapitre chaque chasser chaud chaude
chemin cher cherche chercher chere cheval chez chien choisi choisir choisis choix choses ciel cinq cinquante circonstance civilisation clair claire
classe coeur colere combien comme commence commencer commun communaute complet complete comprend comprendre comprends compris compte compter conclure
conduire confier connais connaissance connait connaitre connu conseil considerer construire consulter contente contexte continuer contre controle
convaincre cote couleur couper courir cours courte couter craindre creation creer crise croire crois croit croyance cru cueillir dans danser debat
debut decembre decider decision decouvrir decrire dedans defendre defense degre dehors deja dejeuner delicat demain demande demander demeurer depasser
dependre depuis dernier derniere derriere des descendre desir desirer dessous dessus destin detail deux devait devant developpement devenir devez
devoir devons devrait dieu difference different differente difficile difficulte digne dimanche diner directe diriger disait discours discuter disent
disons disparaitre distinguer dit dites dix dois doit doivent domaine donc donnait donne donnent donner donnes donnez donnons dont dormi dormir dors
dort douce douleur doute douter doux douze droit drole du durant eau eclairer ecole economique ecoute ecouter ecrire ecris ecrit effet egal egale
egalite eglise element elever elle elles eloigner embrasser emmener emotion empecher emporter enchante endroit enfant enfants enfer enfin engager
enlever ennemi enseigner ensuite entend entendre entends entendu entier entiere entre entreprise entrer envers environ environnement envoyer epoque
equipe espace espece esperance esperer espoir essai essaie essaye essentiel et etablir etaient etais etait etape etat ete etes etiez etions etoile
etonner etrange etranger etre etude etudier eu europeen europeenne eut eux evenement evident eviter excusez-moi exemple exiger exister experience
expliquer exprimer facon faible faire fais faisaient faisait faisons fait faites fameux famille fausse faute felicitations fenetre fera ferait ferme
fermer fete feu fevrier fidele fier fille filles fils fini finir finit fleur fleurs fleuve foi fois folle fonction foret forme fou foule francais
francaise frapper fraternite frere froid froide fromage furent futur gagner garcon garcons garder gare gateau general generale gentil gentille glisser
gloire gout gouter gouvernement grande grandes gris grise gros grosse groupe guerre habiter habitude hasard haut haute helas heros hesiter heure
heures heureuse heureux hier histoire historique hiver homme hommes honnete honneur hors huit humain humaine humanite hypothese ici idee identite
ignorer il ile imaginer importante inconnu indiquer inquieter interet interroger inutile inventer irai irait jamais jambe janvier jardin jaune je
jeter jeudi jeune jeunes jeunesse joie joindre joli jolie joue jouer jour journee jours jugement juger juillet juin jurer jusqu'a jusque juste la
la-bas laisse laisser lait langage langue langues laquelle le lecteur leger legere legume lequel les lesquelles lesquels lettre leur leurs liberte
libre ligne limite lis litterature livre livrer livres logique loi longue lorsque lourd lourde lu lui lumiere lundi lune lutte magasin magnifique mai
maintenant mais maison maisons maitre majeur majorite mal malade maladie malgre malheur malheureux mange maniere marche mardi marquer matiere matin
mauvais mauvaise mechant meme memes memoire mener mentir mer merci mercredi mere meriter mes mesure mesurer methode metier mets mettent mettez mettons
mettre meurt mieux mille ministre mis misere modele moderne moins mois moitie mon monde montagne monter montre montrer mordre mort mortel mourir
mouvement moyen musee musique naissance naitre nationale naturel naturelle necessaire necessite negatif neige neuf ni nier niveau noir noire nom
nombre nombreuse nombreux notre nourrir nouveau nouveaux nouvelle novembre nuit obeir objet obliger obscur obtenir occuper octobre oeil oeuvre
officiel offrir oiseau ombre ont onze ordinaire ordre oreille organisation origine ou oublie oublier oui ouvert ouvrage ouvre ouvrir paix paradis
paraitre parce pardonner parfaite parfois parlait parle parlent parler parles parlez parlons parmi partager parti particulier particuliere partie
partir partout passe patrie pauvre paysage peindre peine peinture pencher pense pensee penser perd perdre perds perdu pere periode permettre personne
personnelle personnes petit petit-dejeuner petits peu peuple peur peut peut-etre peuvent peux piece pieds pire plage plaire plaisir plait plein pleine
pleurer pluie plusieurs poesie poete poisson politique porte positif posseder possibilite poulet pourquoi pourra pourrait pousser pouvait pouvez
pouvoir pouvons pratique precieux precis preferer premiere prenait prend prendre prends prenez prennent prenons preparer pres presence presenter
president presque pression pretendre prevenir principe printemps pris prix probleme prochain prochaine produire produit professeur profond profonde
programme progres projet promettre prononcer propos propre propriete proteger prouver pu publique puis puisque puisse pur qu' qualite quand quarante
quartier quatre que quel quelle quelles quelqu'un quelque quelques quels qui quoi raconter raison rapide rappeler realite recevoir reconnaitre reduire
reel reelle reflechir reflexion refuser regarde regarder region regle regretter rejoindre relever religieux remarquer remercier remettre remplacer
remplir rencontrer rendre rendu rentrer repas repeter repond repondre reponds repondu reponse representer republique resister resoudre reste rester
resultat retenir retirer retour retourner reussir reve reveiller reveler revenir rever revolution riche richesse rien rire risquer riviere role rond
rouler rythme s'il sa sacre sais saisir sait salle salut samedi sante sauf saura saurait sauvage sauver savait savent savez savoir savons scene
scientifique se securite selon semaine semble sembler sens sentir separer sept septembre sera serai seraient serais serait seras serez serie serieuse
serieux serions serons seront serrer servir ses seul seule seulement severe si siecle signe silencieux sincere sociale societe soeur soi soient
soigner soin soir sois soit soleil solide sombre sommeil sommes songer sont sors sorte sorti sortir souci souffrir souhaiter soutenir souvent soyez
soyons special su subir succeder suffire suis suivant suivi suivre sujet superieur supposer sur surprendre surtout systeme tache tant tard telle
tellement telles tels temoin tendre tenir tenu terme terre tes tete the theatre theorie tiens tient tirer titre toi tomber tot toucher toujours
tourner tous toute toutes traduire trainer traiter tranquille travaille travailler traverser trembler trente tres triste trois tromper trop trouve
trouver tu tuer un unir univers universite utile utiliser va vais valeur valoir vas vaste vecu venait vendre vendredi venez venir venons venu verifier
veritable verite verra vers verte veulent veut veux viande victoire vide vieille viendra viennent viens vient vieux vif ville villes vin vingt vis vit
vivant vivre voici voient voir vois voit voiture voix voler vont vos votre voudrais voudrait voulait voulez vouloir voulons voulu vous voyait voyez
voyons vrai vraie vraiment vu vue yeux`),
	"es": wordSet(`abajo abril abrir accion aceptar acercar acompanar acordar acuerdo ademas adios agosto agua ahi ahora aire al alcanzar alegria aleman alguien algun
alguna algunas alguno algunos alla alli alma almuerzo alta ama amar amarillo ambiente amiga amor analisis ano anos antiguo aparecer apenas aplicar
aprender aprovechar aquel aquella aquellas aquello aquellos aqui arbol arriba arte asegurar asi asistir aspecto atencion aumentar aun aunque autor
autoridad avion ayer ayuda ayudar azul baja bajar bajo barco bastante bastar batalla bebe beber belleza bien bienvenida bienvenido blanca blanco
bonita bosque buena buenas bueno buenos busca buscar caballo cabeza cada caer caliente calle cama cambiar cambio caminar camino campo cancion cantar
capaz capitulo cara caracter carne carta casa casas casi caso cena centro cerca cerrar cielo cien ciencia ciento cierto cinco ciudad clara claro clase
coche cocina colocar comenzar comida comienzo comio como compania completo comprar comprender comun conciencia concreto condicion conmigo conoce
conocer conocimiento conocio conozco consecuencia conseguir considerar consigo construir contar contento contestar contexto contigo continuar
convertir corazon correcto correr corto cosa cosas crear crecer cree creer creo creyo cual cuales cualquier cuando cuanto cuatro cubrir cuenta cuerpo
cuestion cuidado cultura cumplir curso cuya cuyo da daba damos dan dar das debe debemos deben deber debia debil debo decia decidir decimos decir
decision deja dejar dejo del delante demasiado demostrar dentro depender derecho desaparecer desarrollo desayuno descubrir desde desear deseo
despertar despues destino destruir detras dia dias dicen dicho diciembre diez diferencia diferente dificil dificultad diga digno digo dijo dinero dio
dios dira direccion directo dirigir disculpe discurso disponer distinto diverso doble doce domingo donde doy duda dulce durante economico edad efecto
ejemplo ejercito el elegir elemento ella ellas ellos empezar empieza empresa encontrar encontro encuentra encuentro enemigo enero enorme ensenar
entender entero entiende entonces entrar entre enviar epoca equipo eramos eran eres esa esas escapar escaso escoger escribe escribio escribir escritor
escuchar escuela ese esencial eso esos espacio espanol espanola especie espera esperar espiritu esta estaba estaban establecer estado estais estamos
estan estar estara estaria estas este esto estos estoy estrella estudiar estudio estuvo evidente evitar exacto excepto existir experiencia explicacion
explicar expresar expresion extranjero extrano facil falso faltar familia famoso fe febrero feliz fiel figura flor fondo forma formar fortuna frances
frente frio fue fuego fuente fuera fueron fuerte fuerza fui funcion futuro ganar gato gente gobierno gracias grande grandes gris gritar grupo guardar
guerra gusta gustan gustar habeis haber habia habian habido habla hablado hablamos hablan hablar hablas hablo habra habria hace hacemos hacen hacer
haces hacia haga hago han hara haria hasta haya hecho hemos hermana hermano hermosa hermoso heroe hija hijo hijos historia historico hizo hola hoy
hubo humanidad humano humilde iba iban idioma ido iglesia igual imagen imaginar impedir importancia importante imposible incluso indicar informacion
ingles inglesa inmenso intentar interes interesar investigacion invierno ir ira iria jamas jardin joven juega juego jueves jugar juicio julio junio
junto justicia justo juventud lado larga las le leche lectura lejos lengua lenguaje les levantar leve ley leyo libertad libre libro ligero limite
limpiar literatura llamar llamo llega llegado llegar llego lleno lleva llevar llevo lluvia lograr los lucha luchar luego lugar luna lunes luz madre
mal mala malo manana mandar manera mano manos mantener martes marzo mas matar mayoria mediante medida medio mejor memoria menor menos mes metodo mi
miedo miembro mientras miercoles millon ministro minuto mirar mis misma mismas mismo mismos moderno modo momento montana morir mostrar movimiento
mucha muchas mucho muchos muerte mujer mujeres mundo musica muy nacer nacion nacional nadie naturaleza necesario necesidad necesita necesitar negar
negativo negocio negra ni nina ninas ningun ninguna ninguno nino ninos nivel noche noches nombre nosotras nosotros notar noviembre nuestra nuestras
nuestro nuestros nueva nueve nuevo numero nunca objeto obligar obra observar obtener ocasion ocho octubre ocupar ocurrir oficina ofrecer oir ojo ojos
olvidar opinion orden organizacion origen os oscuro otono otra otras otro otros pagar pais paisaje pajaro palabra palabras papel parar parece parecer
parecio parte partido partir pasa pasado pasar paso paz pedir pelicula pena pensamiento pensar penso peor pequena pequeno perder perdon perfecto
periodico periodo permitir pero perro pertenecer pez piensa pienso playa poblacion pobre poca pocas poco pocos podemos poder podia podido podra podria
poesia poeta politica politico poner pongo por porque posibilidad posible positivo precioso preferir pregunta preguntar preparar presencia presentar
presidente primavera primera primero principio problema proceso produccion producir profesor profundo programa progreso prometer propio proponer
proximo proyecto publico pudo pueda puede pueden puedes puedo puerta pues puesto punto puro puso que queda quedar quedo queremos querer queria querido
queso quien quienes quiere quieren quieres quiero quiso quiza quizas rapido raro razon realidad realizar realmente recibir reciente reconocer recordar
recuerdo reducir region relacion religion religioso repetir representar respuesta resultado reunir revolucion rico riesgo rio robar roja rojo sabado
sabe sabemos saben sabes sabia sabido sacar sagrado salgo salio salir salud salvaje sangre santo satisfacer se sean secreto seguir segun seguro seis
semana senalar sencillo senor senora sentido sentimiento sentir separar septiembre ser sera seran seria serie serio servicio servir severo si sido
siempre siente siento siete siglo sigo sigue siguio silencio silla sincero sino sintio sistema situacion sobre sociedad sois sola solamente solo
sombra somos sonreir su subir suelo sueno suerte sufrir supo suponer surgir tal tambien tampoco tanta tantas tanto tantos tarde tema temprano tendra
tendria teneis tenemos tener tenga tengo tenia tenian tenido teoria termina terminar tiempo tiene tienen tienes tierra tipo titulo tocar toda todas
todavia todos toma tomar tomo trabaja trabajar trabajo tradicion traer tranquilo tras tratar treinta tren tres triste tu tus tuvo ultima ultimo un
unas unico unir universidad universo unos usar uso usted ustedes util utilizar va vacio vais valer vamos varias varios vas vasto vaya vea veces veia
veinte vemos ven vender vengo venido venir ventana veo ver vera verano verdad verdadero verde ves vez viajar viaje victoria vida vieja viejo viene
viento viernes vio vision visitar visto vive vivio vivir vivo volar volver volvio vosotras vosotros voy voz vuelve vuestra vuestro`),
	"it": wordSet(`abbia abbiamo accadere accettare accompagnare accordo acqua adesso aereo affare aggiungere agli agosto ai aiutare aiuto al albero alcune alcuni alla
alle allo allora alta altra altre altri altro alzare ama amare amato ambiente amica amici amico amo amore analisi anche ancora andare andate andato
andava andiamo ando andra anima animale anni anno antico anzi aperto apparire appartenere apre aprile aprire argomento arrivare arrivederci arte
ascoltare aspetta aspettare aspetto attendere attenzione attivita attuale auguri aumentare autore autorita autunno avere avete aveva avevano avevo
avra avrebbe avrei avro avuto azzurro bambina bambini bambino bassa bastare bella bellezza belli bello bene benvenuta benvenuto bere beve bevo bevuto
bianca bianco bisogno blu bocca bosco braccio brutto buona buonanotte buonasera buone buongiorno buoni buono cadere caffe calda caldo cambiare
camminare campo cantare canzone capace capire capisce capisco capito capitolo cara carattere carne caro casa caso cattiva cattivo cavallo cena cento
centro cerca cercare cercato cerco certa certi certo che chiama chiamare chiamato chiamo chiaro chiedere chiesa chiude chiudere chiuso ci ciascuno
cibo cielo cinque cio citta civilta classe coi colazione colore cominciare completo complimenti comprare comprendere comune comunque concreto
condizione condurre conosce conoscenza conoscere conosciuto conosco conseguenza considerare contento contesto continuare contro controllo correre
corretto corso corto cosa coscienza cose cosi costruire creare crede credere creduto crescere crudele cucina cui cultura cuore da dagli dai dal dalla
dalle dallo danno dato davanti davvero debole decidere decisione degli dei del della delle dello denaro dentro descrivere desiderare desiderio destino
detto deve devi devo devono di diamo dicembre diceva dici diciamo dico dicono dieci diede dietro differenza difficile difficolta dimenticare
dimostrare dio dipendere direzione discorso discutere disse distinguere divenire diventare diverso dobbiamo dodici dolce dolore domanda domandare
domani domenica donna donne dopo doppio dorme dormire dormo dottore dovere dovete doveva dovrebbe dovuto dubbio dunque durante durare ebbe economico
effetto egli elemento ella enorme entra entrare entrato epoca erano eravamo eri ero errore esatto esce esempio esistere esperienza espressione
esprimere essa esse essenziale essere essi esso evidente evitare faccia facciamo faccio faceva fai falso famiglia famoso fanno fara farebbe fatto
favore febbraio fece fede fedele felice fermare figli figlia figlio figura finestra finire fiore fiori fiume fondo forma formaggio formare forse
fortuna forza fra francese fratello fredda freddo fu fui funzione fuoco fuori furono futuro gatto generale genitori gennaio gente gia giallo giardino
gioca giocare gioco gioia giornale giornata giorni giorno giovane giovani giovedi giu giudizio giugno giungere giustizia gli governo grande grandi
grazie grigio gruppo guarda guardare guardato guerra guidare hai hanno ieri il immaginare immagine immenso imparare importante importanza impossibile
impresa incontrare indicare infatti informazione inglese inizio inoltre insegnare insomma intendere interesse interno intero inutile invece inverno io
isola italiana italiano la lago lascia lasciare lasciato lato lavora lavorare lavoro le legge leggere leggero leggo lettera letto lettura levare li
libero liberta libri libro lieto limite lingua linguaggio lontano loro lotta luce luglio lui luna lunedi lunga lungo luogo macchina madre magari
maggio maggioranza maggiore mai mancare mandare mangia mangiare mangiato mangio mani maniera mano mantenere martedi marzo mattina meglio memoria meno
mentre mercoledi mese messo metodo mette mettere metto mia mie miei milione mille ministro minore minuto mio moderno modo molta molte molti molto
momento mondo montagna morire morte morto mostrare movimento muore muovere musica nascere nata nato natura naturale nazionale ne necessario necessita
negativo negli nei nel nella nelle nello nemico nera nero nessuna nessuno neve niente noi nome nostra nostre nostri nostro notare notte nove novembre
nulla numero nuova nuovi nuovo occasione occhi occhio occupare offrire oggi ogni oltre opinione oppure ora ordine orecchio origine oscuro ottenere
otto ottobre paesaggio paese pagare pagina parere parla parlano parlare parlato parli parliamo parlo parola parte particolare partire partito passare
passato paura pazzo peggio pensa pensare pensato pensiero penso perche perdere perfetto periodo permettere pero personale persone pesce piacere
piangere piccola piccoli piede piedi pieno pioggia piu poca poche pochi poco poesia poeta poiche politica popolazione popolo porre porta portare
portato positivo possiamo possibile possibilita posso possono posto potere potete poteva potra potrebbe potuto povero pranzo preciso preferire pregare
prego prende prendere prendo preparare presentare presidente preso presso prezioso prezzo prima primavera primo principale principio problema processo
produrre profondo progetto progresso promettere proporre proprio prossimo provare pubblico punto puo puoi puro qualche qualcosa qualcuno quale quali
quando quanti quanto quattro quei quel quella quelle quelli quello questa queste questi questo qui quindi raccontare ragazza ragazzi ragazzo
raggiungere ragione rapido rapporto raro reale realta recente relazione religione religioso resta restare restato resto ricco ricerca ricevere
riconoscere ricordare ricordo ridere riempire rimanere rischio rispondere risposta risultato ritornare riuscire rivoluzione rompere rossa rosso ruolo
sa sabato sacro sai salire salvare sangue sanno santo sapere sapeva sappiamo saputo sara saranno sarebbe sarei saremo saro scegliere scendere scienza
scoprire scritto scrittore scrive scrivere scrivo scuola scusa scusi se secolo secondo sedia segreto seguire sei sembrare semplice sempre senso sente
sentimento sentire sentito sento senza sera serio servire servizio sette settembre settimana severo si sia siamo siano siete silenzio sincero sistema
situazione smettere sociale societa soffrire sognare sogno sola soldi solido soltanto soluzione sono sopra sorella sorridere sotto spazio speciale
speranza sperare spesso spiaggia spiegare spingere spirito sta stai stanno stata stati stato stava stazione stella stessa stessi stesso stette stiamo
sto storia strada strano studiare su sua succedere successo sugli sui sul sulla sulle sullo suo suoi suonare superiore tacere talvolta tanta tante
tanti tanto tardi tavola tavolo teatro tedesco tema tenere tengo tenuto teoria terra testa tiene tipo titolo toccare torna tornare tornato tra
tradizione tranquillo trattare tre treno trenta triste troppo trova trovare trovato trovo tu tua tue tuo tuoi tutta tuttavia tutte tutto uccello
ultima umano un un' undici unico universita uomini uomo usare uscire uscito uso utile va vado vai valere valore vanno vasto vecchia vecchio vede
vedere vedi vediamo vedo vedono vendere venerdi vengo vengono veniamo venire venne venti vento venuto vera verde verita vero viaggio vicino vide viene
vieni vincere visione visitare viso vissuto visto vive vivere vivo voce vogliamo voglio vogliono voi volare volere voleva volta volte voluto vorrebbe
vorrei vostra vostre vostri vostro vuoi vuole vuoto`),
	"pt": wordSet(`abaixo abril abrir acao aceitar acha achar acho achou acima acompanhar acontecer acordo acreditar adeus agora agosto agua ai ainda ajuda ajudar
alcancar aldeia alegria alem alemao alguem algum alguma algumas alguns ali alma almoco alta ama amanha amar amarelo ambiente amiga amor analise ano
anos antigo ao aos aparecer apenas apos aprender aquela aquelas aquele aqueles aqui aquilo ar arte arvore as aspecto assim ate atencao atual aumentar
autor autoridade aviao azul baixa baixo barco bastar bebe beber beleza bem bem-vinda bem-vindo bom bonita bons branca branco brasileira brasileiro
cabeca cachorro cada cadeira cair cama caminhar caminho campo cancao cantar cao capaz capitulo cara carater carne carro carta casa casas caso cavalo
cedo cem cento centro certo ceu chama chamar chamo chamou chega chegar chego chegou cheio chuva cidade ciencia cinco cinza cinzento claro classe coisa
coisas colocar comboio comeca comecar comeco comeu comida comigo como completo comprar compreender comum concreto condicao conforme conhece conhecer
conheceu conhecimento conheco conosco consciencia conseguir consequencia considerar construir contar contente contexto contigo continuar controle
contudo coracao correr correto cozinha cre creio crer crescer crianca criancas criar cultura curso curto da damos dao dar das dava decidir decisao
deixa deixar deixou dentro depois desaparecer descobrir desculpa desculpe desde desejar desejo desenvolvimento destino destruir deu deus deve devem
devemos dever devia devo dez dezembro dia dias diferenca diferente dificil dificuldade diga digno digo dinheiro dira direcao direto dirigir discurso
disse disso dito diverso diz dizem dizemos dizer dizes dizia doce dois domingo dor dormir dou dum duma durante duvida economico efeito ela elas ele
elemento eles embora empresa encontra encontrar encontro encontrou enorme enquanto ensinar entao entende entender entrar entre entregar entretanto
enviar epoca equipe eram eramos erro es escola escolher escreve escrever escreveu escritor escuro escutar espaco especie espera esperar espirito
esquecer essa essas esse essencial esses esta estado estamos estao estar estara estaria estas estava estavam este esteja estes esteve estou
estrangeiro estranho estrela estudar estudo eu evidente evitar exato exemplo existir experiencia explicacao explicar expressao faca facil faco fala
falado falam falamos falar falas falo falou falso familia famoso fara faria fato faz fazem fazemos fazer fazia fe feito feliz festa fevereiro fica
ficado ficar fico ficou fiel figura filha filho filhos filme fim flor floresta fogo foi fomos foram forca forma formar fortuna fraco frances frio fui
funcao fundo futuro ganhar gato gente geral gosta gostar governo grande grandes gritar grupo guardar guerra ha haver havera havia havido historia
historico hoje homem homens houve humano humilde ia iam ideia ido igreja igual imagem imaginar imenso importancia importante impossivel indicar
informacao ingles inteiro interesse inverno ir ira iria irma irmao isso isto ja jamais janeiro janela jantar jardim joga jogar jogo jornal jovem juizo
julho junho justica justo juventude la lado le leite leitura lembrar ler leu leva levantar levar leve levou lhe lhes liberdade ligar linda lindo
lingua linguagem livre livro longa longe longo louco lua lugar luta lutar luz ma mae maio maior maioria mais mal mandar maneira manha manter mao maos
marco matar mau medida medo meio melhor membro memoria menina menino meninos menor menos mes mesma mesmo metodo meu meus milhao mim minha minhas
ministro minuto moderno modo momento montanha morrer morte mostrar movimento mudar muita muitas muito muitos mulher mulheres mundo musica na nacao
nacional nao nas nascer natureza necessario necessidade negar negativo nem nenhum nenhuma ninguem nivel noite nome nos nossa nossas nosso nossos notar
nove novembro novo num numa numero nunca objeto obra obrigada obrigado obter ocasiao ocupar oferecer oito ola olhar olho olhos onde ontem onze opiniao
ordem organizacao origem os ou outono outra outras outubro ouvir pagar pai pais paisagem palavra palavras pao papel parabens parar parece parecer
pareceu parte partido partir passa passar passaro passo passou paz pe pedir peixe pela pelas pelo pelos pena pensa pensamento pensar penso pensou
pequena pequeno perante perder perfeito pergunta perguntar periodo permitir perto pes pessoa pessoal pessoas pior pobre pode podem podemos poder
podera poderia podes podia podido poe poesia poeta pois politica politico ponho ponto populacao por porem porque porta portugues portuguesa pos
positivo possa possibilidade possivel posso posto pouca poucas pouco poucos povo praia precioso precisa precisar preparar presenca presentar
presidente preta preto primavera primeira primeiro principio problema processo procura procurar producao produzir profundo programa progresso projeto
prometer propor proprio proximo publico puro quais qual qualquer quando quanto quarta-feira quase quatro que queijo quem quente quer querem queremos
querer queres queria querido quero quinta-feira quis rapido raro razao realidade realmente receber recente reconhecer regiao relacao religiao
religioso repetir representar resposta resultado revolucao rico rio risco rosto rua sabado sabe sabem sabemos sabes sabia sabido sagrado sai saio sair
saiu sangue santo sao saudade saude se seculo segredo seguir seguiu segunda-feira segundo seguro sei seis seja sejam sem semana sempre senhor senhora
sente sentido sentimento sentir sentiu ser sera serao seria serie serio servico servir sete setembro seu seus severo sexta-feira si sido sigo silencio
simples sincero sinto sistema situacao so sobre sociedade sofrer sombra somente somos sonho sorrir sorte soube sozinho sua suas subir supor talvez
tambem tampouco tanta tanto tarde tchau tem tema temos tenha tenho teoria ter tera terca-feira teria termina terminar terra terrivel teu teus teve
tido tinha tinham tipo titulo tocar toda todas todavia todos toma tomar tomou trabalha trabalhar trabalho tradicao tranquilo tras tratar trazer trem
tres trinta triste tu tua tuas tudo ultima ultimo uma umas unico universidade universo usar uso util utilizar va vai vais valer vamos vao varias
varios vasto vazio ve veem veio veja vejo velha velho vem vemos vender venho vento ver vera verao verdade verdadeiro verde vermelha vermelho ves vez
vezes viagem viajar vida vimos vindo vinho vinte vir visao visitar visto vitoria viu vive viver viveu vivo voar voce voces volta voltar voltou vos
vossa vosso vou voz`),
	"nl": wordSet(`aan aanbieden aandacht aannemen aantal aanwezig aarde aardig acht achter actueel afhangen afhankelijk afstand al algemeen alle alleen allemaal alles
alsjeblieft alstublieft altijd ander andere antwoord antwoorden april augustus avond bedankt bedoelen beeld beginnen begreep begrepen begrijpen
begrijpt begrip beheren behoefte behouden bekend bekijken belang belangrijk beleid beloven ben bepaald bepalen bericht beroemd beschikbaar beschouwen
beschrijven beslissen beslissing bespreken bestaan bestuur betalen betekenen betekenis beter bevolking beweging bewijzen bezoek bezoeken bieden bij
bijdrage bijna bijzonder binnen bladzijde blauw bleef blij blijf blijft blijken blijven bloem boek boeken boodschap bos bouwen boven brengen broer
buiten buurt cijfer controleren cultuur daar dacht dagen dan dat december deden deel degelijk delen denk denken denkt der derde dertig deur deze
dichtbij dienst dier dingen dinsdag dit dochter doei doel doen doet dom donderdag donker dood dorp drie drinken drinkt dronk droom druk duidelijk
duits duizend duren dus echt een eenvoudig eerlijk eerst eerste eet eeuw eigen eigenlijk eigenschap einde elke engels enkele enorm ergens ervaring
eten familie februari feit fiets fout frans ga gaan gaat gaf gaven gebeuren gebied gebleven gebouw gebruiken gedaan gedacht gedachte gedicht gedronken
geef geeft geel geen gefeliciteerd gegaan gegeten gegeven gehad geheim gehouden gekocht gekomen gekregen gekund gelaten gelegen gelezen gelijk geloven
geluk gelukkig gemaakt gemeente gemoeten genomen geschiedenis geschikt geschreven gesprek gesproken gestaan getal gevaar geval geven gevoel gevonden
geweest gewerkt geweten gewoon gewoonte geworden gezegd gezeten gezicht gezien gezin gezond ging gingen gisteren goedemiddag goedemorgen goedenavond
graag grens grijs groeien groen groente groep grond groot grootste groter haar hadden hallo handen heb hebben hebt heeft heet helder hele hemel herfst
herinneren het hield hier hij hoeveel hoewel hond honderd hoofd hoofdstuk hoofdzakelijk hoog hopen hou houden houdt huis huizen hulp hun idee ieder
iedere iemand iets ik ingewikkeld inhoud instelling ja jaar januari jaren je jeugd jij jong jou jouw juist juli jullie juni kaas kamer kan kans kant
kat keer kende kennen kennis kent kerk keuken keuze kiezen kinderen klant klein kleiner kleur klinken kocht koffie kom komen komend komt kon konden
koopt kopen kort koud kracht kreeg krijg krijgen krijgt kunnen kunst kunt kwam kwamen kwestie laag laat laatst laatste lang langs langzaam las laten
leefde leeft leeg leerde leerling leert leest lelijk lente leraar leren leven lezen lezer lichaam licht liefde liet liggen ligt lijken lucht luid
luisteren maak maakt maakte maan maand maandag maar maart maatregel maatschappij macht maken makkelijk manier markt meer mei melk meneer mening mens
menselijk mensen mevrouw middag middel mij mijn miljoen minst minuut misschien missen mocht mochten moe moeder moeilijk moeite moest moesten moet
moeten mogelijk mogen mond mooi morgen muziek na naam naar naast nacht nadat nadruk nam namen natuur natuurlijk nederlands nederlandse neem neemt
negen nemen nergens neus niemand niet niets nieuw nieuwe nodig noemen nog noodzakelijk nooit november ochtend ogen oktober omdat onbekend onder
onderwijs onderzoek onderzoeken ongeveer onmogelijk ons ontdekken ontmoeten ontstaan ontvangen ontwikkelen ontwikkeling onze oog ook oor oorlog
opdracht openbaar oplossing opnemen opvatting organisatie oud ouder ouders overal paard partij periode persoonlijk plaats plein plek plotseling
politiek praat praten precies prijs proberen probleem proces proost raam recht reden regel regelmatig regen regering reizen rekenen richting rijk
rivier rond ruimte rustig samen samenleving schijnen schreef schrijft schrijven schrijver september sinds situatie slaapt slapen slecht sliep sluiten
sneeuw snel sociaal sommige soms soort speelde speelt spel spelen sprak spreekt spreken sta staan staat stad steden stellen ster sterk sterven stil
stoel stond stoppen straat straks studeren stuk systeem taak taal tafel tegelijk tegen tekst tellen terwijl tevreden tien tijd tijdens toch toekomst
toen toestand totdat traag trein trekken tuin tussen twaalf tweede twintig uit uitdrukking uiteindelijk uitgebreid uitkomst uitleggen universiteit uur
uw vaak vader vak vallen vanaf vandaag vechten veel ver veranderen verandering verantwoordelijk verband verdienen verdrietig vergelijken vergeten
verhaal verhouding verkeerd verklaren verliezen verschil verschillend vertalen vertaling vertellen verwachten verwachting verwijzen vier vijf vind
vinden vindt vis vlees vliegtuig voelen voet voeten vogel voldoende volgen volgende volgens volk volledig vond voor voorbeeld voordat voorkomen
voorstel voorwaarde vorm vraag vragen vrede vreemd vreugde vriend vriendin vrij vrijdag vrijheid vroeg vrouw vuur waar waarde waarheid waarom
waarschijnlijk wachten wandelen wanneer waren weet weg weinig wel welk welke welkom wensen werd werden wereld werk werkelijkheid werken werkt werkte
weten wetenschap wetenschappelijk wetenschapper wie wij wijn wil wilde wilden willen winkel winnen wisten woensdag wonen woonde woont woord woorden
worden wordt zaak zag zagen zal zat zaterdag ze zee zeer zeg zeggen zegt zei zeiden zeker zelf zelfde zes zetten zeven zich zie ziek zien ziens ziet
zij zijn zin zingen zitten zo zoals zocht zodat zoeken zoekt zomer zon zondag zonder zoon zorg zorgen zou zouden zul zulk zulke zullen zult zus zwaar
zwak zwart`),
	"la": wordSet(`accepit accidens accipio actus aer aetas aeterna aeternus agere agit albus alia aliquid aliquis aliud alius alta altera alterum altus amamus amant
amare amas amat amavit amica amicus amo amor amoris anima anni annus antequam antiquus apparet apud argumentum artis atque auctoritas auctoritatis
audire audivit aut autem auxilii auxilium avis beata beatus belli bellum bene beneficium bona boni bonitas bonum brevis cadit cado caelorum caelum
canis canit cano capere capio capit caput caritas carmen carnis caro casa castra castrorum causa causae centum cepit certe cetera ceterae ceteri cibus
circum cives civis civitas clara clarus cogitat cogito cognosco cognovit colit colo consilii consilium constat corporis cras creatura credere crimen
criminis cui cuius culpa cura curae curat curo currit curro damus dant das dat datis dea debet decem decet dedit definitio dei deinde deleo demonstrat
demonstratio demonstro denique deorum deus di dicere dicis dicit dicitur dico dicunt dicuntur diei difficilis dignitas dignitatis disciplina diu
divina divinus dixit doceo docere docet doctrina docuit doloris domina dominus domus donec duae dubitat dubito ducere ducis ducit duco dum dux duxit
ea eadem eam earum eas ecclesia ecclesiae egit ei eis eius eloquentia enim entis eo eorum eos equus eram eramus erant erat eratis erimus eris erit
eritis ero erunt esse essent essentia esset estis et etiam eum eunt exempla exemplum exercitus expecto exspecto fabula facere facilis facimus facio
facis facit faciunt factum falsus fatum fecit felicis felix femina feminae fere fero ferre fert fidei fides fieri filia filio filius finem fio fiunt
flumen forma forsitan fortasse fortis fortuna frater fuerunt fui fuisse fuit gaudium generis gentis gloria graecus gratia gratiae gravis habebat
habemus habent habeo habere habes habet habetis habetur habuit haec hanc heri hic historia hodie homines hominis hostes hostis huic huius humana
humanitas humanitatis humanus hunc iam igitur ignis illa illam ille illud illum immortalis imperat imperator imperatoris imperium impero imus ingenium
initium iniuria intellegit intellego interdum intra invenio invenire invenit ipsa ipse ipsum ista iste istud ita itaque iter itis iubeo iubet iudex
iudicis iudicium iuris ius iustitia iuxta iuxtaque ivit laboris latina latinus latus laudat laudo legere legis lego levis liber libera libertas
libertatis libri licet lingua littera litterae longus loqui loquitur loquor luna magis magna magnus mala malle malo malum malus maneo manet manus
materia maxime maximus mea medius mei memoria memoriae mensis metus meum meus mihi militis mille minime minimus misera misit mittere mittit mitto modo
modus moneo mons montis mori morior moritur mors mortalis mortis moveo movet mox mulier multa multae multum multus mundus nam narrat narro nascitur
nascor nata natum natura natus ne nec negotium nemo neque nescio nescit niger nihil nihilo nisi nobis noctis nolle nolo nomen nominis noster nostra
novem novum novus nox nulla nullum nullus numerus numquam nunc octo oculi oculus officium omne omnes omnia omnis omnium operis oportet oppidum orat
oratio orationis ordo orior oritur oro otium pacis paene panis parat paro partis parum parva parvus pater patet pati patior patitur patri patria
paucae pauci pax peccatum pecunia pedis periculi periculum pes petere petit peto philosophia pietas pietatis piscis placet plenus poena ponere ponit
pono populus portat porto possumus possunt postquam posuit potentia poterat potes potest potestas potestatis potestis potuit prae praeter prima primum
primus princeps principis principium priusquam privatus proelii proelium prope propter provincia provinciae publica publicus puella puer pugnat pugno
putare putat puto quae quaerere quaerit quaero quaestio quaestionis quam quando quas quattuor quem qui quia quibus quidam quidem quinque quis quisque
quod quoniam quoque quos rationis recipio regina regis regnat regno regnum rei relinquit relinquo rerum respondeo respondit resurrectio rex rogat rogo
romana romanus ruber sacer saecula saeculorum saeculum saepe salus salutis salvete sancta sanctus sanguis sapientia satis sceleris scelus scientia
scio scire scis scit sciunt scribere scribit scribo scripsit se secundum secundus semper senatus sententia sententiae sentio sentit septem sequi
sequor servat servus si sibi sicut signi significat signum silva simul sint solum soror spectat specto sperat spero spes spiritus statim stella studia
studium sua substantia sui summa summus sumus sunt suum suus tamen tamquam tantum templum temporis tempus teneo tenere terra terrae tertius tibi timeo
timet timor tota totum totus tres tria tu tua tui tulit tunc tuum tuus ubi ullus ultima ultimus unde unitas unum urbis urbs usque ut uter uti utitur
utor valde valete vel velle velut venerunt veni venio venire venit ventus vera verba verbum veritas veritatis vero verum verus vester vestra vestrum
vetus vici vicit victoria videmus vident videntur videre vides videt videtur vidi vidit vinco vinum vir viri viris virtus virtutis vis visum vivere
vivit vivo vixit vobis vocat vocis voco volo volumus volunt voluntas voluntatis vos vox vult vultis`),
}
