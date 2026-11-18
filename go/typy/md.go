package main

import (
	"slices"
	"strings"
	"unicode"
)

type mdExt uint32

const (
	xTables mdExt = 1 << iota
	xTasks
	xStrike
	xAutolink
	xFootnotes
	xCallouts
	xMath
	xFront
	xWiki
	xTags
	xMark
	xComments
	xBlockID
	xEmoji
	xSubSup
	xDefList
	xAttrs
	xDivs
	xShortcodes
	xBreaks
	xHTML
)

// the extensions by name, in bit order
var mdExts = [][2]string{
	{"tables", "| pipe | tables |"},
	{"tasks", "- [ ] task lists"},
	{"strikethrough", "~~struck~~ text"},
	{"autolinks", "bare https:// and www. links"},
	{"footnotes", "[^1] references and [^1]: notes"},
	{"callouts", "> [!note] alerts and callouts"},
	{"math", "$inline$ and $$display$$ maths"},
	{"frontmatter", "--- YAML or +++ TOML metadata at the top"},
	{"wikilinks", "[[Note]] links and ![[embeds]]"},
	{"tags", "#tags"},
	{"highlight", "==highlighted== text"},
	{"comments", "%% comments %%"},
	{"blockids", "^block-id anchors"},
	{"emoji", ":shortcode: emoji"},
	{"subsup", "H~2~O and x^2^"},
	{"deflists", "definition lists: a term, then : its definition"},
	{"attributes", "{#id .class} attributes"},
	{"divs", "::: fenced divs"},
	{"shortcodes", "{{ shortcode() }} and {% blocks %}"},
	{"breaks", "a single newline breaks the line"},
	{"html", "inline and block HTML"},
}

const xGFM = xHTML | xTables | xTasks | xStrike | xAutolink | xFootnotes | xCallouts | xMath | xFront | xEmoji

var mdPresets = []struct {
	name string
	x    mdExt
	doc  string
}{
	{"commonmark", xHTML, "CommonMark: the standard and nothing else"},
	{"gfm", xGFM, "GitHub Flavored Markdown: tables, tasks, footnotes, alerts, maths"},
	{"obsidian", xGFM&^xEmoji | xWiki | xTags | xMark | xComments | xBlockID | xBreaks, "Obsidian: wikilinks, embeds, tags, highlights, comments, callouts"},
	{"pandoc", xHTML | xTables | xTasks | xStrike | xAutolink | xFootnotes | xMath | xFront | xSubSup | xDefList | xAttrs | xDivs, "Pandoc: definition lists, sub/superscript, attributes, divs"},
	{"zola", xHTML | xTables | xTasks | xStrike | xAutolink | xFootnotes | xFront | xShortcodes | xEmoji, "Zola and Hugo sites: TOML front matter and shortcodes"},
	{"all", 1<<len(mdExts) - 1, "every extension typy knows"},
}

func mdParse(spec string, auto mdExt) (mdExt, string) {
	x, name := auto, "auto"
	for _, w := range strings.Fields(strings.ToLower(spec)) {
		on := w[0] != '-'
		w = strings.TrimLeft(w, "+-")
		for _, p := range mdPresets {
			if p.name == w {
				x, name = p.x, w
			}
		}
		for i, e := range mdExts {
			if e[0] == w {
				x = x&^(1<<i) | b2x(on)<<i
			}
		}
	}
	return x, name
}

func b2x(b bool) mdExt {
	if b {
		return 1
	}
	return 0
}

// what a rendered view makes of a rune
const (
	fBold uint8 = 1 << iota
	fItal
	fStrike
	fMark
	fCode
	fLink
	fHide // syntax: the rendered view leaves it out
	fUnder
)

// kinds of line, for the rendered view and the editing commands
const (
	mkPara uint8 = iota
	mkBlank
	mkHead
	mkCode   // a line of a code block
	mkFence  // the ``` that opens or closes one
	mkRule   // ---
	mkTHead  // a table's header row,
	mkTDelim // the |---| under it,
	mkTRow   // and its other rows
	mkHTML
	mkMath
	mkFront  // front matter
	mkFrontD // and its --- or +++
	mkHidden // rendered as nothing: link definitions, comments, setext underlines
)

type mdInfo struct {
	kind uint8
	lvl  uint8 // the level of a heading, the columns of a table
	call uint8 // callout kind+1 of the quote the line is in
	lang uint8 // language+1 of the code block
	cont bool  // continues the paragraph of the line above
	pfx  int32 // where the content starts: after > markers, list markers and indentation
}

type mdState struct {
	kind  byte   // 0 text, y and t front matter, F fence, M maths, C html comment, % comment, H html block
	fch   byte   // the fence's character,
	fn    uint8  // length
	find  uint8  // and indent
	lang  uint8  // language+1
	quote uint8  // > depth of the line
	table uint8  // cells+1 of the table we are in
	call  uint8  // callout kind+1 of the quote we are in
	bits  uint8  // mdPara…
	lists string // the content column of each list item we are in, outermost first
	sub   string // the state of the lexer of what is inside
}

const (
	mdPara   uint8 = 1 << iota // the line was paragraph text: the next may continue or underline it
	mdBlank                    // the line was blank
	mdICode                    // the line was indented code
	mdTDelim                   // the next line is a table's delimiter row
)

func (s mdState) String() string {
	return string([]byte{s.kind + '0', s.fch, s.fn, s.find, s.lang, s.quote, s.table, s.call, s.bits, byte(len(s.lists))}) + s.lists + s.sub
}

func mdStateOf(in string) mdState {
	if len(in) < 10 {
		return mdState{bits: mdBlank}
	}
	n := 10 + int(in[9])
	return mdState{in[0] - '0', in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8], in[10:n], in[n:]}
}

// mdCtx is what lexing a line needs to know about the rest of the world.
type mdCtx struct {
	x    mdExt
	wiki *wikiIndex
	refs map[string]string // the document's link definitions: where each label leads
}

type mdLexer struct {
	r   []rune
	sty []uint8
	fl  []uint8
	n   int
	c   *mdCtx
	ln  *Line
	out byte // a comment left open at the end of the line: C or %
}

var mdCallouts = []struct{ name, glyph, col, also string }{
	{"note", "✎", "b", ""}, {"abstract", "≡", "c", "summary tldr"}, {"info", "ℹ", "b", ""}, {"todo", "☐", "b", ""},
	{"tip", "✦", "c", "hint"}, {"important", "❢", "p", ""}, {"success", "✓", "g", "check done"}, {"question", "?", "y", "help faq"},
	{"warning", "▲", "o", "caution attention"}, {"failure", "✗", "r", "fail missing"}, {"danger", "◆", "r", "error"}, {"bug", "⁂", "r", ""},
	{"example", "❖", "p", ""}, {"quote", "❝", "m", "cite"},
}

func mdCallout(name string) uint8 {
	name = strings.ToLower(name)
	for i, c := range mdCallouts {
		if c.name == name || slices.Contains(strings.Fields(c.also), name) {
			return uint8(i + 1)
		}
	}
	return 1
}

func mdLexLine(l *Line, in string, next []rune, c *mdCtx) string {
	n := len(l.r)
	if cap(l.sty) < n {
		l.sty = make([]uint8, n, n+16)
	}
	if cap(l.fl) < n {
		l.fl = make([]uint8, n, n+16)
	}
	l.sty, l.fl = l.sty[:n], l.fl[:n]
	clear(l.sty)
	clear(l.fl)
	l.md = mdInfo{}
	x := &mdLexer{r: l.r, sty: l.sty, fl: l.fl, n: n, c: c, ln: l}
	if in == "^" { // the first line: front matter starts here or nowhere
		if t := strings.TrimRight(string(l.r), " \t"); c.x&xFront != 0 && (t == "---" || t == "+++") {
			fill(l.sty, 0, n, sTDelim)
			l.md.kind = mkFrontD
			return mdState{kind: map[string]byte{"---": 'y', "+++": 't'}[t]}.String()
		}
	}
	return x.line(mdStateOf(in), next).String()
}

func (x *mdLexer) hide(a, z int, s uint8) {
	for ; a < z && a < x.n; a++ {
		x.sty[a], x.fl[a] = s, x.fl[a]|fHide
	}
}

func (x *mdLexer) quotes(i, max int) (int, int) {
	depth := 0
	for depth < max {
		j := i
		for j < x.n && j < i+3 && x.r[j] == ' ' {
			j++
		}
		if j >= x.n || x.r[j] != '>' {
			break
		}
		x.sty[j] = sQuoteBar
		if j++; j < x.n && x.r[j] == ' ' {
			j++
		}
		i = j
		depth++
	}
	return depth, i
}

func (x *mdLexer) blank(i int) bool {
	for ; i < x.n; i++ {
		if x.r[i] != ' ' && x.r[i] != '\t' {
			return false
		}
	}
	return true
}

func (x *mdLexer) line(s mdState, next []rune) mdState {
	r, n, md := x.r, x.n, &x.ln.md
	switch s.kind {
	case 'y', 't': // front matter
		t := strings.TrimRight(string(r), " \t")
		if s.kind == 'y' && (t == "---" || t == "...") || s.kind == 't' && t == "+++" {
			fill(x.sty, 0, n, sTDelim)
			md.kind = mkFrontD
			return mdState{bits: mdBlank}
		}
		md.kind = mkFront
		if s.kind == 'y' {
			s.sub = yamlLex(r, x.sty, s.sub)
		} else {
			t := &lexer{r: r, sty: x.sty, n: n, st: []byte("t" + s.sub)}
			t.toml()
			s.sub = strings.TrimPrefix(string(t.st), "t")
		}
		return s
	case 'F', 'M':
		depth, i := x.quotes(0, int(s.quote))
		if depth < int(s.quote) { // the quote it was in ended, and the block with it
			clear(x.sty)
			s = mdState{bits: mdBlank}
			break
		}
		md.call, md.pfx = s.call, int32(i)
		if s.kind == 'M' {
			md.kind = mkMath
			if k := findRunes(r, i, "$$"); k >= 0 {
				latexLex(r[i:k], x.sty[i:k])
				x.hide(k, k+2, sMathD)
				s.kind = 0
			} else {
				latexLex(r[i:], x.sty[i:])
			}
			return s
		}
		j := i
		for j < n && r[j] == ' ' {
			j++
		}
		k := j
		for k < n && r[k] == rune(s.fch) {
			k++
		}
		if k-j >= int(s.fn) && x.blank(k) {
			fill(x.sty, j, k, sRawDelim)
			md.kind = mkFence
			s.kind, s.sub, s.bits = 0, "", 0
			return s
		}
		a := min(j, i+int(s.find)) // the fence's own indent is not code
		md.kind, md.lang, md.pfx = mkCode, s.lang, int32(a)
		if s.lang == 0 {
			fill(x.sty, a, n, sRaw)
		} else {
			s.sub = langs[s.lang-1].lex(r[a:], x.sty[a:], s.sub)
		}
		return s
	case 'C', '%':
		end := map[byte]string{'C': "-->", '%': "%%"}[s.kind]
		md.kind = mkHidden
		k := findRunes(r, 0, end)
		if k < 0 {
			x.hide(0, n, sComment)
			return s
		}
		x.hide(0, k+len(end), sComment)
		s.kind = 0
		x.inline(k+len(end), n, sText)
		return x.leave(s)
	case 'H':
		if x.blank(0) {
			s.kind, s.sub = 0, ""
			break
		}
		md.kind = mkHTML
		s.sub = tagLex(r, x.sty, s.sub)
		return s
	}

	depth, i := x.quotes(0, 99)
	out := mdState{quote: uint8(depth), lists: s.lists}
	if depth > 0 && s.quote > 0 {
		out.call = s.call
	}
	if x.blank(i) {
		md.kind, md.pfx, md.call = mkBlank, int32(n), out.call
		out.bits = mdBlank
		return out
	}
	base := sText
	if depth > 0 {
		base = sQuote
	}
	para := s.bits&mdPara != 0 && depth == int(s.quote)
	lazy := s.bits&mdPara != 0 && depth < int(s.quote) // text right under a quote still belongs to it
	wasBlank := s.bits&mdBlank != 0
	fresh := false  // a list marker on this line opened a new container
	inList := false // the line is in or right under a list
	j, col := i, 0
	for iter := 0; ; iter++ {
		k, c := j, col
		for k < n && (r[k] == ' ' || r[k] == '\t') {
			if c++; r[k] == '\t' {
				c = (c + 3) &^ 3
			}
			k++
		}
		if k == n { // an empty item or quote
			j = n
			break
		}
		rel := c - col
		if iter == 0 { // which of the list items around is this line inside?
			lv := len(s.lists)
			for lv > 0 && c < int(s.lists[lv-1]) {
				lv--
			}
			if lv > 0 {
				rel = c - int(s.lists[lv-1])
			}
			if _, _, isItem := mdMarkerOK(r, k); lv < len(s.lists) && (isItem || wasBlank || !para && !lazy) {
				out.lists = s.lists[:lv] // else text straight under an item still belongs to it
			}
			inList = lv > 0 || len(s.lists) > 0
			if rel >= 4 && !para && !lazy {
				md.kind, md.pfx, md.call = mkCode, int32(min(k, j+4)), out.call
				fill(x.sty, j, n, sRaw)
				out.bits = mdICode
				return out
			}
		}
		j, col = k, c
		if rel >= 4 && iter == 0 && (para || lazy) {
			break // too deep to start anything: more of the paragraph
		}
		if r[j] == '>' {
			d, e := x.quotes(j, 99)
			depth += d
			out.quote, base, para, lazy = uint8(depth), sQuote, false, false
			col += e - j
			j = e
			continue
		}
		if e, ord, num := mdMarker(r, j); e > 0 && !x.isRule(j) && !(para && !inList && (ord && num != 1 || x.blank(e) || x.setext(j))) {
			fill(x.sty, j, e, sMarker)
			sp := 0
			for e+sp < n && r[e+sp] == ' ' {
				sp++
			}
			if sp > 4 || e+sp == n {
				sp = 1
			}
			col += e - j + sp
			j = min(e+sp, n)
			out.lists += string(rune(min(col, 120)))
			para, lazy, fresh = false, false, true
			if x.c.x&xTasks != 0 && j+2 < n && r[j] == '[' && r[j+2] == ']' && (j+3 == n || r[j+3] == ' ') && r[j+1] != '^' {
				st := sTaskDone
				if r[j+1] == ' ' {
					st = sTask
				}
				fill(x.sty, j, j+3, st)
				col += 4
				j = min(j+4, n)
			}
			continue
		}
		break
	}
	md.pfx, md.call = int32(j), out.call
	if j >= n {
		return out
	}
	x.block(s, &out, next, i, j, base, para, lazy, fresh, depth)
	md.call = out.call
	return x.leave(out)
}

// leave notes a comment still open at the end of the line.
func (x *mdLexer) leave(out mdState) mdState {
	if x.out != 0 {
		out.kind = x.out
	}
	return out
}

func mdMarker(r []rune, j int) (int, bool, int) {
	n := len(r)
	if j < n && (r[j] == '-' || r[j] == '*' || r[j] == '+') && (j+1 == n || r[j+1] == ' ' || r[j+1] == '\t') {
		return j + 1, false, 0
	}
	k, num := j, 0
	for k < n && k < j+9 && isDigit(r[k]) {
		num = num*10 + int(r[k]-'0')
		k++
	}
	if k > j && k < n && (r[k] == '.' || r[k] == ')') && (k+1 == n || r[k+1] == ' ' || r[k+1] == '\t') {
		return k + 1, true, num
	}
	return 0, false, 0
}

// mdMarkerOK is mdMarker as a yes or no.
func mdMarkerOK(r []rune, j int) (int, bool, bool) {
	e, ord, _ := mdMarker(r, j)
	return e, ord, e > 0 && !mdRule(r[j:])
}

// isRule: the rest of the line from j is a thematic break: ***, - - -, ___.
func (x *mdLexer) isRule(j int) bool { return mdRule(x.r[j:]) }

func mdRule(r []rune) bool {
	if len(r) == 0 || !strings.ContainsRune("*-_", r[0]) {
		return false
	}
	c := 0
	for _, ch := range r {
		if ch == r[0] {
			c++
		} else if ch != ' ' && ch != '\t' {
			return false
		}
	}
	return c >= 3
}

// setext: the rest of the line from j underlines a heading: === or ---.
func (x *mdLexer) setext(j int) bool { return mdSetext(x.r[j:]) != 0 }

func mdSetext(r []rune) uint8 {
	t := strings.TrimRight(string(r), " \t")
	t = strings.TrimLeft(t, " ")
	if t != "" && strings.Trim(t, "=") == "" {
		return 1
	}
	if t != "" && strings.Trim(t, "-") == "" {
		return 2
	}
	return 0
}

// mdUnquote drops the > markers and indentation a line starts with.
func mdUnquote(r []rune) []rune {
	i := 0
	for i < len(r) && (r[i] == ' ' || r[i] == '>') {
		i++
	}
	return r[i:]
}

func mdCells(r []rune, a int) [][2]int {
	n := len(r)
	for n > a && (r[n-1] == ' ' || r[n-1] == '\t') {
		n--
	}
	for a < n && r[a] == ' ' {
		a++
	}
	if a < n && r[a] == '|' {
		a++
	}
	var out [][2]int
	from := a
	for i := a; i <= n; i++ {
		if i == n || r[i] == '|' && r[i-1] != '\\' {
			if i < n || from < n {
				out = append(out, [2]int{from, i})
			}
			from = i + 1
		}
	}
	return out
}

// mdDelimRow reports the cells of a table's delimiter row, |:--|--:|, or 0.
func mdDelimRow(r []rune) int {
	r = mdUnquote(r)
	if !hasRunes(r, "-") || !hasRunes(r, "|") && !hasRunes(r, ":") {
		return 0
	}
	cells := mdCells(r, 0)
	for _, c := range cells {
		t := strings.TrimSpace(string(r[c[0]:c[1]]))
		t = strings.TrimSuffix(strings.TrimPrefix(t, ":"), ":")
		if t == "" || strings.Trim(t, "-") != "" {
			return 0
		}
	}
	return len(cells)
}

var mdBlockTags = set("address", "article", "aside", "base", "blockquote", "body", "caption", "center", "col", "colgroup", "dd", "details", "dialog",
	"dir", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head",
	"header", "hr", "html", "iframe", "legend", "li", "link", "main", "menu", "nav", "noframes", "ol", "optgroup", "option", "p", "param", "picture",
	"pre", "script", "search", "section", "style", "summary", "table", "tbody", "td", "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul",
	"video", "audio", "img", "source", "svg")

// block lexes what follows the containers of a line, from j.
func (x *mdLexer) block(s mdState, out *mdState, next []rune, qi, j int, base uint8, para, lazy, fresh bool, depth int) {
	r, n, md, ext := x.r, x.n, &x.ln.md, x.c.x
	c := r[j]
	rest := r[j:]
	// a callout's heading: > [!note] Title
	if depth > 0 && ext&xCallouts != 0 && c == '[' && j+2 < n && r[j+1] == '!' {
		if k := findRunes(r, j, "]"); k > j+2 && !slices.ContainsFunc(r[j+2:k], func(c rune) bool { return !unicode.IsLetter(c) && c != '-' }) {
			out.call = mdCallout(string(r[j+2 : k]))
			e := k + 1
			if e < n && (r[e] == '+' || r[e] == '-') {
				e++
			}
			x.hide(j, e, sCallout)
			for e < n && r[e] == ' ' {
				x.fl[e] |= fHide
				e++
			}
			md.kind, md.lvl = mkPara, 1 // lvl 1: the heading of a callout
			x.inline(e, n, sCallout)
			for i := e; i < n; i++ {
				x.fl[i] |= fBold
			}
			return
		}
	}
	switch {
	case (c == '`' || c == '~') && mdFence(rest) > 0:
		k := j + mdFence(rest)
		fill(x.sty, j, k, sRawDelim)
		fill(x.sty, k, n, sRawLang)
		md.kind = mkFence
		out.kind, out.fch, out.fn, out.find = 'F', byte(c), uint8(min(k-j, 250)), uint8(min(j-qi, 250))
		if d := langOf(string(r[k:])); d != nil {
			for i, l := range langs {
				if l == d {
					out.lang = uint8(i + 1)
				}
			}
		}
		md.lang = out.lang
		return
	case c == '$' && ext&xMath != 0 && runesAt(r, j, "$$"):
		md.kind = mkMath
		x.hide(j, j+2, sMathD)
		if k := findRunes(r, j+2, "$$"); k >= 0 && x.blank(k+2) {
			latexLex(r[j+2:k], x.sty[j+2:k])
			x.hide(k, k+2, sMathD)
		} else {
			latexLex(r[j+2:], x.sty[j+2:])
			out.kind = 'M'
		}
		return
	case c == '#':
		k := j
		for k < n && r[k] == '#' {
			k++
		}
		if k-j <= 6 && (k == n || r[k] == ' ' || r[k] == '\t') {
			e := k
			for e < n && r[e] == ' ' {
				e++
			}
			x.hide(j, e, sMarker)
			z := n // a closing run of #s is decoration
			for z > e && r[z-1] == ' ' {
				z--
			}
			q := z
			for q > e && r[q-1] == '#' {
				q--
			}
			if q < z && (q == e || r[q-1] == ' ') {
				x.hide(q, n, sMarker)
				z = q
			}
			md.kind, md.lvl, md.pfx = mkHead, uint8(k-j), int32(e)
			x.inline(e, z, mdHeadStyle(k-j))
			return
		}
	case para && !fresh && mdSetext(rest) != 0:
		x.hide(j, n, sMarker)
		md.kind = mkHidden
		return
	case mdRule(rest):
		fill(x.sty, j, n, sRule)
		md.kind = mkRule
		return
	case c == '<' && ext&xHTML != 0 && !para:
		if runesAt(r, j, "<!--") {
			md.kind = mkHidden
			k := findRunes(r, j+4, "-->")
			if k < 0 {
				x.hide(j, n, sComment)
				out.kind = 'C'
				return
			}
			if x.blank(k + 3) {
				x.hide(j, n, sComment)
				return
			}
			md.kind = mkPara
		} else {
			k := j + 1
			if k < n && r[k] == '/' {
				k++
			}
			e := k
			for e < n && (isIdCont(r[e]) || r[e] == '-') {
				e++
			}
			if mdBlockTags[strings.ToLower(string(r[k:e]))] && (e == n || strings.ContainsRune(" \t/>", r[e])) {
				md.kind = mkHTML
				out.kind, out.sub = 'H', tagLex(r[j:], x.sty[j:], "")
				return
			}
		}
	case c == ':' && ext&xDivs != 0 && runesAt(r, j, ":::"):
		x.hide(j, n, sMarker)
		md.kind = mkHidden
		return
	case c == '%' && ext&xComments != 0 && runesAt(r, j, "%%") && findRunes(r, j+2, "%%") < 0:
		x.hide(j, n, sComment)
		md.kind = mkHidden
		out.kind = '%'
		return
	}
	if ext&xTables != 0 { // rows of a table, or the header of one
		switch {
		case s.bits&mdTDelim != 0 && mdDelimRow(r) > 0:
			fill(x.sty, j, n, sRule)
			md.kind, md.lvl = mkTDelim, s.table-1
			out.table = s.table
			return
		case s.table > 0 && s.bits&mdTDelim == 0 && !fresh:
			md.kind, md.lvl = mkTRow, s.table-1
			out.table = s.table
			x.row(j, base)
			return
		case hasRunes(rest, "|") && len(next) > 0 && mdDelimRow(next) > 0 && mdDelimRow(next) == len(mdCells(r, j)):
			cells := x.row(j, sStrong)
			md.kind, md.lvl = mkTHead, uint8(min(cells, 250))
			out.table, out.bits = uint8(min(cells, 250))+1, mdTDelim
			return
		}
	}
	if c == '[' && !para { // [label]: destination, [^note]: text
		if k := findRunes(r, j, "]:"); k > j+1 && !strings.ContainsRune(string(r[j+1:k]), '[') {
			if r[j+1] == '^' {
				if ext&xFootnotes != 0 {
					fill(x.sty, j, k+2, sFoot)
					e := k + 2
					for e < n && r[e] == ' ' {
						e++
					}
					md.pfx = int32(e)
					out.lists = "\x04" // more of the note is indented under it
					x.inline(e, n, base)
					out.bits = mdPara
					return
				}
			} else {
				x.hide(j, k+1, sLabel)
				x.hide(k+1, k+2, sPunct)
				e := k + 2
				for e < n && r[e] == ' ' {
					e++
				}
				z := e
				for z < n && r[z] != ' ' {
					z++
				}
				x.hide(e, z, sLink)
				x.hide(z, n, sString)
				md.kind = mkHidden
				return
			}
		}
	}
	if c == ':' && ext&xDefList != 0 && j+1 < n && r[j+1] == ' ' && !fresh {
		x.sty[j] = sMarker
		md.pfx = int32(j + 2)
		x.inline(j+2, n, base)
		out.bits = mdPara
		return
	}
	// paragraph text; the line below may make it a heading
	md.cont = (para || lazy) && !fresh
	if lazy {
		out.quote, out.call, base = s.quote, s.call, sQuote
		md.call = s.call
	}
	if lv := mdSetext(mdUnquote(next)); lv != 0 && len(next) > 0 && !mdRuleOnly(next, lv) {
		md.kind, md.lvl, base = mkHead, lv, mdHeadStyle(int(lv))
	}
	x.inline(j, n, base)
	out.bits = mdPara
}

// mdRuleOnly: a --- that can only be a rule, since it has spaces inside.
func mdRuleOnly(next []rune, lv uint8) bool {
	return lv == 2 && strings.ContainsAny(strings.TrimSpace(string(mdUnquote(next))), " \t")
}

func mdHeadStyle(level int) uint8 {
	switch level {
	case 1:
		return sHead1
	case 2:
		return sHead2
	}
	return sHead3
}

// mdFence is the length of the code fence r starts with, or 0.
func mdFence(r []rune) int {
	k := 0
	for k < len(r) && r[k] == r[0] {
		k++
	}
	if k < 3 || r[0] == '`' && hasRunes(r[k:], "`") {
		return 0
	}
	return k
}

// row lexes the cells of a table row and returns how many there are.
func (x *mdLexer) row(j int, base uint8) int {
	cells := mdCells(x.r, j)
	for i := j; i < x.n; i++ {
		if x.r[i] == '|' && (i == 0 || x.r[i-1] != '\\') {
			x.sty[i] = sRule
		}
	}
	for _, c := range cells {
		x.inline(c[0], c[1], base)
	}
	return len(cells)
}

// latexLex colours LaTeX maths: commands, operators, numbers, variables.
func latexLex(r []rune, sty []uint8) {
	for i := 0; i < len(r); i++ {
		switch c := r[i]; {
		case c == '\\':
			j := i + 1
			for j < len(r) && unicode.IsLetter(r[j]) {
				j++
			}
			j = max(j, min(i+2, len(r)))
			fill(sty, i, j, sMathFn)
			i = j - 1
		case isDigit(c):
			sty[i] = sNumber
		case unicode.IsLetter(c):
			sty[i] = sMathVar
		case strings.ContainsRune("+-*/=<>^_&|!,;:'", c):
			sty[i] = sMathOp
		case c == '{' || c == '}':
			sty[i] = sPunct
		case c != ' ':
			sty[i] = sMath
		}
	}
}

type mdDelim struct {
	at, n, orig int
	ch          rune
	open, close bool
}

type mdBracket struct {
	at  int
	img bool
}

// html tags that mean a style, and the flag they give what they enclose
var mdTagFlags = map[string]uint8{"b": fBold, "strong": fBold, "i": fItal, "em": fItal, "u": fUnder, "ins": fUnder, "s": fStrike,
	"del": fStrike, "strike": fStrike, "mark": fMark, "code": fCode, "kbd": fCode, "samp": fCode, "sub": 0, "sup": 0, "br": 0, "small": 0, "span": 0}

func isMdPunct(c rune) bool { return unicode.IsPunct(c) || unicode.IsSymbol(c) }

func (x *mdLexer) inline(a, b int, base uint8) {
	r, sty, fl, ext := x.r, x.sty, x.fl, x.c.x
	var ds []mdDelim
	var br []mdBracket
	type openTag struct {
		name string
		at   int
	}
	var tags []openTag
	at := func(i int) rune {
		if i < a || i >= b {
			return ' '
		}
		return r[i]
	}
	for i := a; i < b; i++ {
		c := r[i]
		switch c {
		case '\\':
			if i+1 < b && r[i+1] < 128 && isMdPunct(r[i+1]) {
				x.hide(i, i+1, sEsc) // the character after it is text, whatever it is
				i++
			} else if i+1 == b && b == x.n {
				x.hide(i, i+1, sMarker) // a line break
			}
		case '`':
			k := i
			for k < b && r[k] == '`' {
				k++
			}
			w := k - i
			e := -1
			for p := k; p < b; p++ {
				if r[p] != '`' {
					continue
				}
				q := p
				for q < b && r[q] == '`' {
					q++
				}
				if q-p == w {
					e = p
					break
				}
				p = q - 1
			}
			if e < 0 {
				i = k - 1
				break
			}
			x.hide(i, k, sRawDelim)
			for p := k; p < e; p++ {
				sty[p], fl[p] = sRaw, fl[p]|fCode
			}
			x.hide(e, e+w, sRawDelim)
			i = e + w - 1
		case '$':
			if ext&xMath == 0 {
				break
			}
			w := 1
			if at(i+1) == '$' {
				w = 2
			}
			if at(i+w) == ' ' {
				break
			}
			e := -1
			for p := i + w; p+w <= b; p++ {
				if r[p] == '\\' {
					p++
				} else if r[p] == '$' && (w == 1 || at(p+1) == '$') && r[p-1] != ' ' && !(w == 1 && isDigit(at(p+1))) && p > i+w {
					e = p
					break
				}
			}
			if e < 0 {
				break
			}
			x.hide(i, i+w, sMathD)
			latexLex(r[i+w:e], sty[i+w:e])
			for p := i + w; p < e; p++ {
				if sty[p] == 0 {
					sty[p] = sMath
				}
			}
			x.hide(e, e+w, sMathD)
			i = e + w - 1
		case '%':
			if ext&xComments == 0 || at(i+1) != '%' {
				break
			}
			if k := findRunes(r[:b], i+2, "%%"); k >= 0 {
				x.hide(i, k+2, sComment)
				i = k + 1
			} else if b == x.n {
				x.hide(i, b, sComment)
				x.out = '%'
				i = b
			}
		case '<':
			if runesAt(r, i, "<!--") && ext&xHTML != 0 {
				if k := findRunes(r[:b], i+4, "-->"); k >= 0 {
					x.hide(i, k+3, sComment)
					i = k + 2
				} else if b == x.n {
					x.hide(i, b, sComment)
					x.out = 'C'
					i = b
				}
				break
			}
			k := i + 1
			for k < b && r[k] != '>' && r[k] != '<' {
				k++
			}
			if k >= b || r[k] != '>' || k == i+1 {
				break
			}
			in := string(r[i+1 : k])
			if !strings.ContainsAny(in, " \t") && (strings.Contains(in, "://") || strings.HasPrefix(in, "mailto:") || strings.Contains(in, "@") && !strings.ContainsAny(in, "/\\")) {
				x.hide(i, i+1, sPunct) // an <autolink>
				for p := i + 1; p < k; p++ {
					sty[p], fl[p] = sLink, fl[p]|fLink
				}
				x.hide(k, k+1, sPunct)
				i = k
				break
			}
			if ext&xHTML == 0 || !(isIdStart(r[i+1]) || r[i+1] == '/' && i+2 < k && isIdStart(r[i+2])) {
				break
			}
			tagLex(r[i:k+1], sty[i:k+1], "")
			for p := i; p <= k; p++ {
				if sty[p] == 0 {
					sty[p] = sHTML
				}
			}
			name := strings.ToLower(strings.TrimLeft(in, "/"))
			if e := strings.IndexAny(name, " \t/"); e >= 0 {
				name = name[:e]
			}
			if f, ok := mdTagFlags[name]; ok {
				for p := i; p <= k; p++ {
					fl[p] |= fHide
				}
				if in[0] != '/' {
					tags = append(tags, openTag{name, k + 1})
				} else {
					for t := len(tags) - 1; t >= 0; t-- {
						if tags[t].name == name {
							for p := tags[t].at; p < i; p++ {
								fl[p] |= f
							}
							tags = tags[:t]
							break
						}
					}
				}
			}
			i = k
		case '&':
			k := i + 1
			for k < b && k < i+12 && (isIdCont(r[k]) || r[k] == '#') {
				k++
			}
			if k < b && r[k] == ';' && k > i+1 {
				fill(sty, i, k+1, sEsc)
				i = k
			}
		case '!':
			if at(i+1) == '[' {
				if ext&xWiki != 0 && at(i+2) == '[' {
					if e := x.wikilink(i+1, b); e > 0 {
						x.hide(i, i+1, sPunct)
						i = e - 1
						break
					}
				}
				br = append(br, mdBracket{i, true})
				i++
			}
		case '[':
			if ext&xWiki != 0 && at(i+1) == '[' {
				if e := x.wikilink(i, b); e > 0 {
					i = e - 1
					break
				}
			}
			if ext&xFootnotes != 0 && at(i+1) == '^' {
				k := i + 2
				for k < b && r[k] != ']' && r[k] != ' ' && r[k] != '[' {
					k++
				}
				if k < b && r[k] == ']' && k > i+2 {
					fill(sty, i, k+1, sFoot)
					i = k
					break
				}
			}
			br = append(br, mdBracket{i, false})
		case ']':
			if len(br) == 0 {
				break
			}
			o := br[len(br)-1]
			br = br[:len(br)-1]
			if e := x.link(o, i, b); e > 0 {
				if !o.img { // links do not nest: no enclosing [ can open one
					br = slices.DeleteFunc(br, func(q mdBracket) bool { return !q.img })
				}
				i = e - 1
			}
		case '*', '_', '~', '=', '^':
			if c == '~' && ext&(xStrike|xSubSup) == 0 || c == '=' && (ext&xMark == 0 || at(i+1) != '=') || c == '^' && ext&(xSubSup|xFootnotes|xBlockID) == 0 {
				break
			}
			if c == '^' {
				if at(i+1) == '[' && ext&xFootnotes != 0 { // ^[an inline note]
					if k := findRunes(r[:b], i+2, "]"); k > 0 {
						fill(sty, i, i+2, sFoot)
						sty[k] = sFoot
						i++
					}
					break
				}
				if ext&xBlockID != 0 && b == x.n && (i == a || r[i-1] == ' ') && i+1 < b && mdBlockID(r[i+1:b]) {
					x.hide(i, b, sLabel)
					i = b
					break
				}
				if ext&xSubSup == 0 {
					break
				}
			}
			k := i
			for k < b && r[k] == c {
				k++
			}
			bf, af := at(i-1), at(k)
			if i == a {
				bf = ' '
			}
			wsB, wsA := unicode.IsSpace(bf), unicode.IsSpace(af)
			pB, pA := isMdPunct(bf), isMdPunct(af)
			left := !wsA && (!pA || wsB || pB)
			right := !wsB && (!pB || wsA || pA)
			d := mdDelim{at: i, n: k - i, orig: k - i, ch: c, open: left, close: right}
			if c == '_' {
				d.open, d.close = left && (!right || pB), right && (!left || pA)
			}
			ds = append(ds, d)
			i = k - 1
		case '#':
			if ext&xTags == 0 || i > a && !unicode.IsSpace(r[i-1]) && !strings.ContainsRune("([{>", r[i-1]) {
				break
			}
			k, letter := i+1, false
			for k < b && (isIdCont(r[k]) || r[k] == '/' || r[k] == '-') {
				letter = letter || !isDigit(r[k])
				k++
			}
			if letter {
				fill(sty, i, k, sTag)
				i = k - 1
			}
		case ':':
			if ext&xEmoji == 0 {
				break
			}
			k := i + 1
			for k < b && k < i+32 && (isIdCont(r[k]) || r[k] == '+' || r[k] == '-') {
				k++
			}
			if k < b && r[k] == ':' && k > i+1 && mdEmoji[string(r[i+1:k])] != "" {
				fill(sty, i, k+1, sEsc)
				i = k
			}
		case '{':
			if ext&xShortcodes != 0 && (at(i+1) == '{' || at(i+1) == '%') {
				end := "}}"
				if r[i+1] == '%' {
					end = "%}"
				}
				if k := findRunes(r[:b], i+2, end); k > 0 {
					fill(sty, i, k+2, sUserFn)
					i = k + 1
					break
				}
			}
			if ext&xAttrs != 0 && (at(i+1) == '#' || at(i+1) == '.' || at(i+1) == ':') {
				if k := findRunes(r[:b], i+1, "}"); k > 0 {
					x.hide(i, k+1, sLabel)
					i = k
				}
			}
		case 'h', 'w':
			if ext&xAutolink == 0 || i > a && (isIdCont(r[i-1]) || r[i-1] == '/' || r[i-1] == '.') {
				break
			}
			if e := mdURL(r[:b], i); e > 0 {
				for p := i; p < e; p++ {
					sty[p], fl[p] = sLink, fl[p]|fLink
				}
				i = e - 1
			}
		}
	}
	x.emphasis(ds)
	for i := a; i < b; i++ {
		if sty[i] == 0 {
			sty[i] = mdTextStyle(base, fl[i])
		}
	}
}

func mdBlockID(r []rune) bool {
	for _, c := range r {
		if !(c < 128 && (isIdCont(c) || c == '-')) {
			return false
		}
	}
	return len(r) > 0
}

// mdURL is where the bare link starting at r[i] ends, or 0 if none starts there.
func mdURL(r []rune, i int) int {
	if !runesAt(r, i, "http://") && !runesAt(r, i, "https://") && !runesAt(r, i, "www.") {
		return 0
	}
	j, par := i, 0
	for ; j < len(r) && !unicode.IsSpace(r[j]) && !strings.ContainsRune("<>\"`", r[j]); j++ {
		if r[j] == '(' {
			par++
		} else if r[j] == ')' {
			if par == 0 {
				break
			}
			par--
		}
	}
	for j > i && strings.ContainsRune(".,;:!?'*_~", r[j-1]) {
		j--
	}
	if !strings.ContainsRune(string(r[i:j]), '.') || j-i < 7 {
		return 0
	}
	return j
}

func mdTextStyle(base, f uint8) uint8 {
	head := base == sHead1 || base == sHead2 || base == sHead3
	switch {
	case f&fCode != 0:
		return sRaw
	case f&fStrike != 0:
		return sStrike
	case f&fMark != 0:
		return sMark
	case f&fLink != 0:
		return sLinkText
	case head || base == sCallout:
		return base
	case f&fBold != 0 && f&fItal != 0:
		return sStrongEmph
	case f&fBold != 0:
		return sStrong
	case f&fItal != 0:
		return sEmph
	}
	return base
}

func (x *mdLexer) emphasis(ds []mdDelim) {
	ext := x.c.x
	for ci := range ds {
		c := &ds[ci]
		for c.close && c.n > 0 {
			found := false
			for oi := ci - 1; oi >= 0; oi-- {
				o := &ds[oi]
				if o.ch != c.ch || !o.open || o.n == 0 {
					continue
				}
				star := c.ch == '*' || c.ch == '_'
				if star && (o.close || c.open) && (o.orig+c.orig)%3 == 0 && (o.orig%3 != 0 || c.orig%3 != 0) {
					continue
				}
				use, flag := 1, fItal
				switch {
				case star:
					if o.n >= 2 && c.n >= 2 {
						use, flag = 2, fBold
					}
				case c.ch == '~':
					if o.n != c.n || c.n > 2 {
						continue
					}
					use, flag = c.n, fStrike
					if use == 1 && ext&xSubSup != 0 || ext&xStrike == 0 {
						flag = 0
					}
				case c.ch == '=':
					if o.n < 2 || c.n < 2 {
						continue
					}
					use, flag = 2, fMark
				default:
					flag = 0
				}
				x.hide(o.at+o.n-use, o.at+o.n, sMarker)
				x.hide(c.at, c.at+use, sMarker)
				for p := o.at + o.n; p < c.at; p++ {
					x.fl[p] |= flag
				}
				o.n -= use
				c.n -= use
				c.at += use
				for k := oi + 1; k < ci; k++ {
					ds[k].n = 0
				}
				found = true
				break
			}
			if !found {
				break
			}
		}
	}
}

// wikilink lexes [[Target#Heading|Text]] at i and returns its end, or 0.
func (x *mdLexer) wikilink(i, b int) int {
	r := x.r
	end := findRunes(r[:b], i+2, "]]")
	if end < 0 || findRunes(r[:end], i+2, "[[") >= 0 {
		return 0
	}
	inner := r[i+2 : end]
	bar := runeIndex(inner, '|')
	tgt := inner
	if bar >= 0 {
		tgt = inner[:bar]
	}
	name := tgt
	if h := runeIndex(tgt, '#'); h >= 0 {
		name = tgt[:h]
	}
	st := sWiki
	if len(name) > 0 && !x.c.wiki.has(string(name)) && !strings.Contains(string(name), ".") {
		st = sWikiBad
	}
	x.hide(i, i+2, sPunct)
	p := i + 2
	for k := 0; k < len(tgt); k++ {
		s := st
		if k >= len(name) {
			s = sMarker
		}
		x.sty[p+k], x.fl[p+k] = s, x.fl[p+k]|fLink
		if bar >= 0 {
			x.fl[p+k] |= fHide
		}
	}
	if bar >= 0 {
		x.hide(p+bar, p+bar+1, sPunct)
		for k := p + bar + 1; k < end; k++ {
			x.sty[k], x.fl[k] = sWikiText, x.fl[k]|fLink
		}
	}
	x.hide(end, end+2, sPunct)
	return end + 2
}

func runeIndex(r []rune, c rune) int {
	for i, x := range r {
		if x == c {
			return i
		}
	}
	return -1
}

func mdLabel(s string) string { return strings.ToLower(strings.Join(strings.Fields(s), " ")) }

func (x *mdLexer) link(o mdBracket, i, b int) int {
	r := x.r
	ta := o.at + 1 // the text
	if o.img {
		ta++
	}
	end, da, dz, tz := 0, 0, 0, 0 // the end; the destination; where the title ends
	k := i + 1
	switch {
	case k < b && r[k] == '(':
		p := k + 1
		for p < b && r[p] == ' ' {
			p++
		}
		da = p
		if p < b && r[p] == '<' {
			for p < b && r[p] != '>' {
				p++
			}
			p = min(p+1, b)
		} else {
			for depth := 0; p < b && r[p] != ' '; p++ {
				if r[p] == '\\' {
					p++
				} else if r[p] == '(' {
					depth++
				} else if r[p] == ')' {
					if depth == 0 {
						break
					}
					depth--
				}
			}
		}
		dz = min(p, b)
		for p < b && r[p] == ' ' {
			p++
		}
		if p < b && strings.ContainsRune("\"'(", r[p]) {
			cl := r[p]
			if cl == '(' {
				cl = ')'
			}
			q := p + 1
			for q < b && r[q] != cl {
				q++
			}
			if q >= b {
				return 0
			}
			p = q + 1
			tz = p
			for p < b && r[p] == ' ' {
				p++
			}
		}
		if p >= b || r[p] != ')' {
			return 0
		}
		end = p + 1
	case k < b && r[k] == '[':
		p := k + 1
		for p < b && r[p] != ']' && r[p] != '[' {
			p++
		}
		if p >= b || r[p] != ']' {
			return 0
		}
		end = p + 1
	default:
		if _, ok := x.c.refs[mdLabel(string(r[ta:i]))]; i == ta || !ok {
			return 0
		}
		end = i + 1
	}
	x.hide(o.at, ta, sPunct)
	st := sLinkText
	if o.img {
		st = sImage
	}
	for p := ta; p < i; p++ {
		x.fl[p] |= fLink
		if x.sty[p] == 0 && o.img {
			x.sty[p] = st
		}
	}
	x.hide(i, i+1, sPunct)
	if da > 0 {
		x.hide(i+1, da, sPunct)
		x.hide(da, dz, sLink)
		if tz > 0 {
			x.hide(dz, tz, sString)
		}
		x.hide(max(dz, tz), end, sPunct)
	} else if end > i+1 {
		x.hide(i+1, end, sLabel)
	}
	return end
}

// the :shortcodes: worth knowing by heart
var mdEmoji = func() map[string]string {
	m := map[string]string{}
	f := strings.Fields(`smile 😄 grin 😁 joy 😂 rofl 🤣 wink 😉 blush 😊 heart_eyes 😍 thinking 🤔 neutral_face 😐 sob 😭 cry 😢 angry 😠 scream 😱
sunglasses 😎 sweat_smile 😅 upside_down_face 🙃 sleeping 😴 partying_face 🥳 shrug 🤷 facepalm 🤦 eyes 👀 wave 👋 pray 🙏 clap 👏 muscle 💪
+1 👍 thumbsup 👍 -1 👎 thumbsdown 👎 ok_hand 👌 point_right 👉 point_left 👈 point_up 👆 point_down 👇 raised_hands 🙌 handshake 🤝
heart ❤️ broken_heart 💔 star ⭐ sparkles ✨ fire 🔥 zap ⚡ boom 💥 tada 🎉 rocket 🚀 100 💯 bulb 💡 warning ⚠️ x ❌ white_check_mark ✅
heavy_check_mark ✔️ question ❓ exclamation ❗ bangbang ‼️ no_entry ⛔ construction 🚧 rotating_light 🚨 lock 🔒 unlock 🔓 key 🔑 bug 🐛
wrench 🔧 hammer 🔨 gear ⚙️ package 📦 memo 📝 pencil ✏️ book 📖 books 📚 bookmark 🔖 link 🔗 paperclip 📎 pushpin 📌 calendar 📅
clock 🕐 hourglass ⌛ bell 🔔 mag 🔍 email 📧 phone 📞 computer 💻 keyboard ⌨️ floppy_disk 💾 file_folder 📁 open_file_folder 📂
page_facing_up 📄 chart_with_upwards_trend 📈 chart_with_downwards_trend 📉 bar_chart 📊 art 🎨 camera 📷 movie_camera 🎥 musical_note 🎵
coffee ☕ beer 🍺 pizza 🍕 cake 🍰 apple 🍎 sunny ☀️ cloud ☁️ umbrella ☔ snowflake ❄️ rainbow 🌈 earth_africa 🌍 globe_with_meridians 🌐
moon 🌙 seedling 🌱 tree 🌳 dog 🐶 cat 🐱 bird 🐦 turtle 🐢 snake 🐍 crab 🦀 whale 🐳 octopus 🐙 robot 🤖 ghost 👻 skull 💀 alien 👽 poop 💩
money_bag 💰 gem 💎 trophy 🏆 medal 🥇 dart 🎯 game_die 🎲 gift 🎁 balloon 🎈 crown 👑 recycle ♻️ arrow_right ➡️ arrow_left ⬅️ arrow_up ⬆️
arrow_down ⬇️ information_source ℹ️ copyright ©️ registered ®️ tm ™️ checkered_flag 🏁 triangular_flag_on_post 🚩 red_circle 🔴
green_circle 🟢 yellow_circle 🟡 blue_circle 🔵 white_circle ⚪ black_circle ⚫ new 🆕 soon 🔜 infinity ♾️ test_tube 🧪 microscope 🔬
telescope 🔭 dna 🧬 brain 🧠 magic_wand 🪄 broom 🧹 ship 🚢 airplane ✈️ car 🚗 bike 🚲 house 🏠 office 🏢 hospital 🏥 school 🏫`)
	for i := 0; i+1 < len(f); i += 2 {
		m[f[i]] = f[i+1]
	}
	return m
}()
