package main

import (
	"regexp"
	"slices"
	"strings"
	"unicode"
)

type Line struct {
	r       []rune
	sty     []uint8
	wrap    []int
	wrapW   int
	wc      int
	defs    [][3]string // let/import names found on this line: name, params ("." for a module), import source
	binds   []string    // builtin names it binds to something else: parameters, loop variables, let (a, b)
	parOpen int         // depth of a let f( parameter list still open at its end
	defOK   bool
	defSty  bool   // defs were found with the line's styles at hand
	symGen  uint32 // the symTab generation sty was lexed with
	in      string // the state sty was lexed from, and the one it left
	out     string
	lexEp   uint32 // the editor's lexEp+1 when sty was lexed; 0 after an edit
	refs    *lineRefs
	fl      []uint8  // Markdown: what a rendered view makes of each rune
	md      mdInfo   // Markdown: the kind of line it is
	code    *langDef // Typst: the language of the raw block the line opens or is in,
	codeIn  string   // and the state its lexer entered the line in
	codeOut string   // and left it in
}

func newLine(r []rune) *Line { return &Line{r: r, wc: -1} }

var (
	stmtKw  = set("let", "set", "show", "import", "include", "if", "for", "while", "return", "break", "continue", "context")
	codeKw  = set("let", "set", "show", "import", "include", "if", "else", "for", "while", "return", "break", "continue", "context", "in", "not", "and", "or", "as")
	constKw = set("true", "false", "none", "auto")
	typeKw  = set("int", "float", "str", "bool", "array", "dictionary", "content", "length", "angle", "ratio", "relative", "fraction",
		"color", "gradient", "stroke", "regex", "datetime", "duration", "bytes", "version", "type", "function", "module", "label",
		"selector", "location", "counter", "state", "decimal", "arguments", "symbol", "alignment", "direction")
	ctlKw = set("if", "else", "for", "while", "return", "break", "continue", "in", "not", "and", "or")
	// the standard library's functions and elements, as opposed to the document's own
	builtinFn = set("text", "strong", "emph", "underline", "overline", "strike", "highlight", "smallcaps", "sub", "super", "upper",
		"lower", "lorem", "raw", "linebreak", "parbreak", "heading", "par", "list", "enum", "terms", "link", "footnote", "quote", "cite",
		"bibliography", "ref", "outline", "figure", "table", "grid", "image", "document", "numbering", "page", "pagebreak", "colbreak",
		"columns", "align", "block", "box", "h", "v", "pad", "stack", "place", "move", "rotate", "scale", "skew", "hide", "repeat",
		"measure", "layout", "rect", "square", "circle", "ellipse", "line", "polygon", "path", "curve", "query", "here", "locate",
		"metadata", "assert", "panic", "repr", "eval", "read", "json", "yaml", "toml", "csv", "xml", "cbor", "plugin", "range", "rgb",
		"luma", "cmyk", "oklab", "oklch", "color", "smartquote", "title", "equation", "tiling", "pattern", "gradient", "stroke", "regex",
		"datetime", "duration", "label", "counter", "state", "selector", "version", "bytes", "decimal", "symbol", "type", "arguments")
	namedConst = set("black", "gray", "silver", "white", "navy", "blue", "aqua", "teal", "eastern", "purple", "fuchsia", "maroon",
		"red", "orange", "yellow", "olive", "green", "lime", "left", "right", "center", "start", "end", "top", "bottom", "horizon",
		"ltr", "rtl", "ttb", "btt")
	modNS = set("calc", "sys", "math", "sym", "emoji", "std", "pdf", "html", "str", "array", "dictionary", "datetime", "color")
	// maths words typeset upright as operators, not as products of letters
	mathOpName = set("sin", "cos", "tan", "cot", "sec", "csc", "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "coth", "exp",
		"log", "ln", "lg", "lim", "liminf", "limsup", "inf", "sup", "max", "min", "det", "dim", "ker", "gcd", "lcm", "mod", "arg",
		"deg", "hom", "id", "im", "Pr", "tr", "sgn", "frac", "sqrt", "root", "vec", "mat", "cases", "binom", "abs", "norm", "floor",
		"ceil", "round", "lr", "cancel", "attach", "op", "bold", "upright", "italic", "cal", "bb", "frak", "mono", "sans", "serif",
		"overline", "underline", "overbrace", "underbrace", "hat", "tilde", "macron", "breve", "ddot", "dddot", "acute", "grave",
		"display", "inline", "script", "sscript", "stretch", "limits", "scripts", "class", "mid", "primes", "accent")
	tomlKnown = map[string]byte{"title": 's', "date": 'd', "updated": 'd', "draft": 'b', "description": 's', "slug": 's', "path": 's',
		"template": 's', "weight": 'n', "aliases": 'a', "sort_by": 's', "redirect_to": 's', "in_search_index": 'b', "render": 'b',
		"transparent": 'b', "paginate_by": 'n', "taxonomies": 't', "extra": 't'}
	dateRe = regexp.MustCompile(`^\d{4}-\d{2}-\d{2}([Tt ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?([Zz]|[+-]\d{2}:\d{2})?)?$`)
	numRe  = regexp.MustCompile(`^[+-]?(\d[\d_]*)(\.\d[\d_]*)?([eE][+-]?\d+)?$|^[+-]?(inf|nan)$|^0[xob][0-9a-fA-F_]+$`)
	listRe = regexp.MustCompile(`^(\s*)(?:([-+/])|(\d+)\.)\s+`)
)

func init() { // what the newer Typst added, and every operator maths knows
	for _, w := range strings.Fields(tyMathOps + " underparen overparen undershell overshell scr dif Dif") {
		mathOpName[strings.TrimSuffix(w, "*")] = true
	}
	builtinFn["target"], builtinFn["divider"], typeKw["path"] = true, true, true
	delete(builtinFn, "path")
}

func set(w ...string) map[string]bool {
	m := make(map[string]bool, len(w))
	for _, s := range w {
		m[s] = true
	}
	return m
}

func isIdStart(r rune) bool { return r == '_' || unicode.IsLetter(r) }
func isIdCont(r rune) bool  { return r == '_' || unicode.IsLetter(r) || unicode.IsDigit(r) }
func isDigit(r rune) bool   { return r >= '0' && r <= '9' }

type lexer struct {
	r        []rune
	sty      []uint8
	n, i     int
	st       []byte
	wiki     *wikiIndex
	sy       *symTab
	parNext  bool   // the ( after `let f` declares parameters
	parDepth int    // stack depth of a parameter list being declared, or 0
	grp      uint64 // bit d: the ( at stack depth d is a group or dictionary, not a call
	pathNext bool   // after import/include: a string is a file
	forBind  bool   // between for and in: the names bound
	inl      bool
	inlDepth int
	inlBody  bool // the inline statement ends with its [body] or {body}: #if, #for, #while, #context, else
	afterLet bool
	lastSig  rune
	strong   bool
	emph     bool
	base     uint8
	first    [2]int // toml: first value token
	blkStart bool   // a content block was just opened: a list, enum, term or heading marker may follow
	headD    int    // stack depth of a heading begun inside a block: it ends when the block closes
	headB    uint8  // the base style before that heading
	bindD    int    // stack depth of a #let (a, b) destructuring pattern, or 0
}

func lexLine(l *Line, in string, w *wikiIndex) string { return lexLineS(l, in, w, nil) }

type symTab struct {
	m   map[string]uint8
	gen uint32
}

func (t *symTab) get(w string) (uint8, bool) {
	if t == nil {
		return 0, false
	}
	s, ok := t.m[w]
	return s, ok
}

// lexLineS is lexLine that knows the document's own names.
func lexLineS(l *Line, in string, w *wikiIndex, sy *symTab) string {
	if sy != nil {
		l.symGen = sy.gen
	}
	n := len(l.r)
	if cap(l.sty) < n {
		l.sty = make([]uint8, n, n+16)
	} else {
		l.sty = l.sty[:n]
	}
	clear(l.sty)
	x := &lexer{r: l.r, sty: l.sty, n: n, wiki: w, sy: sy}
	if in == "^" {
		t := strings.TrimSpace(string(l.r))
		if t == "" {
			return "^"
		}
		if t == "+++" {
			x.mark(0, n, sTDelim)
			return "t"
		}
		in = ""
	}
	x.st = []byte(in)
	x.base = sText
	if t := x.top(); t == 0 || t == '[' {
		x.lineStart()
	}
	for x.i < x.n {
		x.step()
	}
	wpMark(l.r, l.sty)
	return string(x.st)
}

func (x *lexer) mark(a, b int, s uint8) {
	for ; a < b && a < x.n; a++ {
		x.sty[a] = s
	}
}
func (x *lexer) top() byte {
	if len(x.st) == 0 {
		return 0
	}
	return x.st[len(x.st)-1]
}
func (x *lexer) push(b byte) {
	x.st = append(x.st, b)
	if b == '[' {
		x.blkStart = true
	}
}
func (x *lexer) at(i int) rune {
	if i < 0 || i >= x.n {
		return 0
	}
	return x.r[i]
}
func (x *lexer) codeTop() bool {
	t := x.top()
	return t == '{' || t == '(' || (x.inl && len(x.st) == x.inlDepth)
}
func (x *lexer) pop(cont bool) {
	var b byte
	if len(x.st) > 0 {
		b = x.st[len(x.st)-1]
		x.st = x.st[:len(x.st)-1]
	}
	if x.inl && len(x.st) < x.inlDepth {
		x.inl = false
	}
	if x.inl && x.inlBody && len(x.st) == x.inlDepth && (b == '[' || b == '{') {
		x.inl = false // `#if c [yes] and more`: the text after the body is markup again (cont sees an else)
	}
	if x.headD > 0 && len(x.st) < x.headD {
		x.base, x.headD = x.headB, 0 // #[= Head] more: the heading ends with its block
	}
	if len(x.st) < x.bindD {
		x.bindD = 0
	}
	if cont && !x.codeTop() {
		x.cont()
	}
}

func (x *lexer) hasPrefix(s string) bool {
	i := x.i
	for _, c := range s {
		if i >= x.n || x.r[i] != c {
			return false
		}
		i++
	}
	return true
}

func (x *lexer) step() {
	t := x.top()
	if x.blkStart {
		x.blkStart = false
		if t == '[' {
			x.lineStartAt(x.i) // #box[- a], #[= Head]: a block starts like a line
			if x.i >= x.n {
				return
			}
		}
	}
	switch {
	case t == 't' || t == 'A':
		x.toml()
	case t == 'c':
		x.blockComment()
	case t == '"':
		x.strBody()
	case t >= 0x80:
		x.rawBody()
	case x.inl && len(x.st) == x.inlDepth, t == '{', t == '(':
		x.code()
	case t == '$':
		x.math()
	default:
		x.markup()
	}
}

func (x *lexer) blockComment() {
	for x.i < x.n {
		if x.hasPrefix("*/") {
			x.mark(x.i, x.i+2, sComment)
			x.i += 2
			x.pop(false)
			return
		}
		if x.hasPrefix("/*") {
			x.mark(x.i, x.i+2, sComment)
			x.i += 2
			x.push('c')
			continue
		}
		x.sty[x.i] = sComment
		x.i++
	}
}

func (x *lexer) lineComment() {
	x.mark(x.i, x.n, sComment)
	x.i = x.n
}

func (x *lexer) lineStart() { x.lineStartAt(0) }

func (x *lexer) lineStartAt(j int) {
	for j < x.n && (x.r[j] == ' ' || x.r[j] == '\t') {
		j++
	}
	if j >= x.n {
		return
	}
	switch c := x.r[j]; {
	case c == '=':
		k := j
		for k < x.n && x.r[k] == '=' {
			k++
		}
		if k == x.n || x.r[k] == ' ' || x.r[k] == '\t' {
			x.mark(j, k, sMarker)
			if d := len(x.st); d > 0 {
				x.headD, x.headB = d, x.base
			}
			x.base = sHead2
			if k-j == 1 {
				x.base = sHead1
			} else if k-j >= 3 {
				x.base = sHead3
			}
			x.i = k
		}
	case c == '-' || c == '+':
		if j+1 == x.n || x.r[j+1] == ' ' || x.r[j+1] == '\t' {
			x.mark(j, j+1, sMarker)
			x.i = j + 1
		}
	case isDigit(c):
		k := j
		for k < x.n && isDigit(x.r[k]) {
			k++
		}
		if k < x.n && x.r[k] == '.' && (k+1 == x.n || x.r[k+1] == ' ') {
			x.mark(j, k+1, sMarker)
			x.i = k + 1
		}
	case c == '/' && x.at(j+1) == ' ':
		for k := j + 2; k < x.n; k++ {
			if x.r[k] == ':' {
				x.mark(j, j+1, sMarker)
				x.mark(j+1, k, sDef)
				x.mark(k, k+1, sMarker)
				x.i = k + 1
				return
			}
		}
	}
}

func textual(s uint8) bool {
	switch s {
	case sText, sCText, sStrong, sEmph, sStrongEmph, sHead1, sHead2, sHead3:
		return true
	}
	return false
}

func (x *lexer) textStyle() uint8 {
	switch {
	case x.strong && x.base != sText:
		return x.base // a heading is bold already: keep its colour
	case x.strong && x.emph:
		return sStrongEmph
	case x.strong:
		return sStrong
	case x.emph:
		return sEmph
	}
	if x.base == sText && slices.Contains(x.st, '[') {
		return sCText
	}
	return x.base
}

func (x *lexer) closer(c rune) bool {
	sq, par := 0, 0
	for j := x.i + 1; j < x.n; j++ {
		switch r := x.r[j]; {
		case r == '\\':
			j++
		case r == '`':
			for j++; j < x.n && x.r[j] != '`'; j++ {
			}
		case r == '[':
			sq++
		case r == ']':
			if sq > 0 {
				sq--
			} else if t := x.top(); t == '[' || t == 'b' {
				return false // the block ends first
			}
		case r == '(' && (par > 0 || isIdCont(x.at(j-1))):
			par++
		case r == ')' && par > 0:
			par--
		case r == '"' && par > 0:
			for j++; j < x.n && x.r[j] != '"'; j++ {
				if x.r[j] == '\\' {
					j++
				}
			}
		case r == c && sq == 0 && par == 0 && x.r[j-1] != ' ' && x.r[j-1] != '\t' && !(j+1 < x.n && isIdCont(x.r[j+1])):
			return true
		}
	}
	return false
}

func (x *lexer) markup() {
	i := x.i
	c := x.r[i]
	switch c {
	case '/':
		if x.at(i+1) == '/' {
			x.lineComment()
			return
		}
		if x.at(i+1) == '*' {
			x.mark(i, i+2, sComment)
			x.i += 2
			x.push('c')
			return
		}
	case '`':
		x.rawOpen()
		return
	case '$':
		x.sty[i] = sMathD
		x.i++
		x.push('$')
		return
	case '#':
		x.hash()
		return
	case '\\':
		if i+1 >= x.n || x.r[i+1] == ' ' || x.r[i+1] == '\t' {
			x.sty[i] = sMarker // a line break
			x.i++
			return
		}
		e := x.escEnd(i)
		x.mark(i, e, sEsc)
		x.i = e
		return
	case '*', '_':
		prev := x.at(i - 1)
		open := !(isIdCont(prev)) && i+1 < x.n && x.r[i+1] != ' '
		on := &x.strong
		if c == '_' {
			on = &x.emph
		}
		if *on {
			x.sty[i] = sMarker
			*on = false
			x.i++
			return
		}
		if open && x.closer(c) {
			*on = true
			x.sty[i] = sMarker
			x.i++
			return
		}
	case '@':
		if isIdStart(x.at(i + 1)) {
			j := i + 1
			for j < x.n && (isIdCont(x.r[j]) || x.r[j] == '-' || x.r[j] == ':' || x.r[j] == '.') {
				j++
			}
			for j > i+1 && strings.ContainsRune(".:-", x.r[j-1]) {
				j--
			}
			x.mark(i, j, sRef)
			x.i = j
			if x.at(j) == '[' { // @intro[Chapter]: a supplement
				x.sty[j] = sCBrk
				x.push('[')
				x.i++
			}
			return
		}
	case '<':
		if isIdStart(x.at(i + 1)) {
			j := i + 1
			for j < x.n && (isIdCont(x.r[j]) || x.r[j] == '-' || x.r[j] == ':' || x.r[j] == '.') {
				j++
			}
			if j < x.n && x.r[j] == '>' {
				x.mark(i, j+1, sLabel)
				x.i = j + 1
				return
			}
		}
	case '[':
		if x.at(i+1) == '[' && x.wikilink() {
			return
		}
		if t := x.top(); t == '[' || t == 'b' {
			x.push('b')
		}
	case ']':
		switch x.top() {
		case 'b':
			x.pop(false)
		case '[':
			x.sty[i] = sCBrk
			x.i++
			x.pop(true)
			return
		}
	case 'h':
		if (x.hasPrefix("http://") || x.hasPrefix("https://")) && (i == 0 || !isIdCont(x.r[i-1])) {
			j, par := i, 0 // wiki/Foo_(bar) keeps its balanced parens
			for ; j < x.n && !unicode.IsSpace(x.r[j]) && !strings.ContainsRune("]>\"", x.r[j]); j++ {
				if x.r[j] == '(' {
					par++
				} else if x.r[j] == ')' {
					if par == 0 {
						break
					}
					par--
				}
			}
			for j > i && strings.ContainsRune(".,;:!?", x.r[j-1]) {
				j--
			}
			x.mark(i, j, sLink)
			x.i = j
			return
		}
	case '~':
		x.sty[i] = sOp
		x.i++
		return
	case '"':
		x.sty[i] = sOp // a smart quote
		x.i++
		return
	case '\'':
		if !(isIdCont(x.at(i-1)) && isIdCont(x.at(i+1))) { // not don't, it's
			x.sty[i] = sOp
			x.i++
			return
		}
	case '-':
		if x.at(i+1) == '?' { // soft hyphen
			x.mark(i, i+2, sOp)
			x.i += 2
			return
		}
		if x.at(i+1) == '-' {
			j := i + 2
			if x.at(j) == '-' {
				j++
			}
			x.mark(i, j, sOp)
			x.i = j
			return
		}
		if unicode.IsDigit(x.at(i+1)) && (i == 0 || !textual(x.sty[i-1]) || x.r[i-1] == ' ' || x.r[i-1] == '\t') {
			x.sty[i] = sOp // -1 starts a token: a minus sign (in a-1 or (-1) it is text)
			x.i++
			return
		}
	case '.':
		if x.hasPrefix("...") {
			x.mark(i, i+3, sOp)
			x.i += 3
			return
		}
	}
	// plain run
	s := x.textStyle()
	x.sty[i] = s
	x.i++
}

// wikilink handles [[Target#Heading|Text]]; reports false if unterminated.
func (x *lexer) wikilink() bool {
	i := x.i
	end := -1
	for j := i + 2; j+1 < x.n; j++ {
		if x.r[j] == ']' && x.r[j+1] == ']' {
			end = j
			break
		}
	}
	if end < 0 {
		return false
	}
	inner := x.r[i+2 : end]
	bar := slices.Index(inner, '|')
	tgt := inner
	if bar >= 0 {
		tgt = inner[:bar]
	}
	hash := slices.Index(tgt, '#')
	name := tgt
	if hash >= 0 {
		name = tgt[:hash]
	}
	st := sWiki
	if !x.wiki.has(string(name)) {
		st = sWikiBad
	}
	x.mark(i, i+2, sPunct)
	a := i + 2
	x.mark(a, a+len(name), st)
	a += len(name)
	if hash >= 0 {
		x.mark(a, a+len(tgt)-len(name), sMarker)
		a += len(tgt) - len(name)
	}
	if bar >= 0 {
		x.mark(a, a+1, sPunct)
		x.mark(a+1, end, sWikiText)
	}
	x.mark(end, end+2, sPunct)
	x.i = end + 2
	return true
}

func (x *lexer) ident(i int) int {
	j := i
	for j < x.n {
		c := x.r[j]
		if isIdCont(c) || (c == '-' && j+1 < x.n && isIdCont(x.r[j+1]) && j > i) {
			j++
		} else {
			break
		}
	}
	return j
}

func (x *lexer) hash() {
	i := x.i
	nx := x.at(i + 1)
	switch {
	case nx == '{' || nx == '(' || nx == '[':
		x.mark(i, i+2, sPunct)
		if nx == '[' {
			x.sty[i+1] = sCBrk
		}
		x.sty[i] = sHash
		x.push(byte(nx))
		x.group(nx == '(')
		x.i = i + 2
	case nx == '"':
		x.sty[i] = sHash
		x.i = i + 1
		x.strOpen()
	case isIdStart(nx):
		j := x.ident(i + 1)
		w := string(x.r[i+1 : j])
		x.sty[i] = sHash
		switch {
		case w == "context" && x.contextExpr(j):
			x.mark(i+1, j, sKeyword) // #context counter(page).display() of …: one expression, then markup
		case stmtKw[w]:
			x.mark(i+1, j, kwStyle(w))
			x.pathNext = w == "import" || w == "include"
			x.forBind = w == "for"
			x.i = j
			x.inl, x.inlDepth, x.afterLet = true, len(x.st), w == "let"
			x.inlBody = w == "if" || w == "for" || w == "while" || w == "context"
			x.lastSig = 'a'
		case constKw[w]:
			x.mark(i+1, j, sConst)
			x.chain(j)
		default:
			x.mark(i+1, j, x.nameStyle(w, x.at(j)))
			x.chain(j)
		}
	default:
		x.sty[i] = x.textStyle()
		x.i++
	}
}

func (x *lexer) contextExpr(j int) bool {
	k := j
	for k < x.n && x.r[k] == ' ' {
		k++
	}
	if k == j || !isIdStart(x.at(k)) {
		return false
	}
	z := x.ident(k)
	if w := string(x.r[k:z]); stmtKw[w] {
		return false
	}
	x.mark(k, z, x.nameStyle(string(x.r[k:z]), x.at(z)))
	x.chain(z)
	return true
}

func kwStyle(w string) uint8 {
	if ctlKw[w] {
		return sCtl
	}
	return sKeyword
}

func (x *lexer) nameStyle(w string, nx rune) uint8 {
	call := nx == '(' || nx == '['
	if s, ok := x.sy.get(w); ok && !(s == sIdent && call) { // a shadowed name that is called: elsewhere, the real one
		return s
	}
	switch {
	case modNS[w] && nx == '.':
		return sModule
	case typeKw[w]:
		return sType
	case builtinFn[w]:
		return sFunc
	case namedConst[w] && !call:
		return sConst
	case call:
		return sUserFn // not the standard library's, so the document's (or a module's it imports with *)
	}
	return sIdent
}

func (x *lexer) group(g bool) {
	if d := len(x.st) - 1; d >= 0 && d < 64 {
		if g {
			x.grp |= 1 << d
		} else {
			x.grp &^= 1 << d
		}
	}
}

func (x *lexer) arrowAfter(i int) bool {
	d := 0
	for j := i; j < x.n && j < i+200; j++ {
		switch x.r[j] {
		case '"':
			for j++; j < x.n && x.r[j] != '"'; j++ {
				if x.r[j] == '\\' {
					j++
				}
			}
		case '(':
			d++
		case ')':
			if d--; d == 0 {
				k := j + 1
				for k < x.n && x.r[k] == ' ' {
					k++
				}
				return x.at(k) == '=' && x.at(k+1) == '>'
			}
		}
	}
	return false
}

func (x *lexer) chain(j int) {
	for j < x.n {
		c := x.r[j]
		switch {
		case c == '.' && isIdStart(x.at(j+1)):
			x.sty[j] = sOp
			k := x.ident(j + 1)
			s := sField
			if d := x.at(k); d == '(' || d == '[' {
				s = sFunc
			}
			x.mark(j+1, k, s)
			j = k
		case c == '(' || c == '[':
			x.sty[j] = sPunct
			if c == '[' {
				x.sty[j] = sCBrk
			}
			x.push(byte(c))
			x.group(false)
			x.i = j + 1
			return
		case c == ';':
			x.sty[j] = sPunct // #x;more: the semicolon ends the expression
			x.i = j + 1
			return
		default:
			x.i = j
			return
		}
	}
	x.i = j
}

// cont continues a #call chain after a closing ) or ].
func (x *lexer) cont() {
	if x.i >= x.n {
		return
	}
	c := x.r[x.i]
	switch {
	case c == '(' || c == '[':
		x.sty[x.i] = sPunct
		if c == '[' {
			x.sty[x.i] = sCBrk
		}
		x.push(byte(c))
		x.group(false)
		x.i++
	case c == '.' && isIdStart(x.at(x.i+1)):
		x.chain(x.i)
	case c == ';':
		x.sty[x.i] = sPunct // #f(1);more
		x.i++
	case c == ' ':
		j := x.i
		for j < x.n && x.r[j] == ' ' {
			j++
		}
		if j+4 <= x.n && string(x.r[j:j+4]) == "else" {
			k := j + 4
			for k < x.n && x.r[k] == ' ' {
				k++
			}
			if k < x.n && (x.r[k] == '[' || x.r[k] == '{' || x.r[k] == 'i') {
				x.mark(j, j+4, sCtl)
				x.i = j + 4
				x.inl, x.inlDepth, x.inlBody = true, len(x.st), true
			}
		}
	}
}

func (x *lexer) rawOpen() {
	i := x.i
	n := 0
	for i+n < x.n && x.r[i+n] == '`' {
		n++
	}
	x.mark(i, i+n, sRawDelim)
	x.i = i + n
	if n == 2 {
		return
	}
	if n >= 3 {
		j := x.i
		for j < x.n && !unicode.IsSpace(x.r[j]) && x.r[j] != '`' {
			j++
		}
		x.mark(x.i, j, sRawLang)
		x.i = j
	}
	x.push(0x80 | byte(min(n, 127)))
}

func (x *lexer) rawBody() {
	n := int(x.top() & 0x7f)
	for x.i < x.n {
		if x.r[x.i] == '`' {
			m := 0
			for x.i+m < x.n && x.r[x.i+m] == '`' {
				m++
			}
			if m == n {
				x.mark(x.i, x.i+m, sRawDelim)
				x.i += m
				x.pop(false)
				return
			}
			x.mark(x.i, x.i+m, sRaw)
			x.i += m
			continue
		}
		x.sty[x.i] = sRaw
		x.i++
	}
}

// escEnd is the end of the escape sequence at the backslash at i: \u{1F600} or \x.
func (x *lexer) escEnd(i int) int {
	if x.at(i+1) == 'u' && x.at(i+2) == '{' {
		for k := i + 3; k < x.n; k++ {
			if x.r[k] == '}' {
				return k + 1
			}
			if !unicode.Is(unicode.ASCII_Hex_Digit, x.r[k]) {
				break
			}
		}
	}
	return i + 2
}

func (x *lexer) strOpen() {
	x.sty[x.i] = sString
	x.i++
	x.push('"')
}

func (x *lexer) strBody() {
	for x.i < x.n {
		c := x.r[x.i]
		if c == '\\' && x.i+1 < x.n {
			e := x.escEnd(x.i)
			x.mark(x.i, e, sEsc)
			x.i = e
			continue
		}
		x.sty[x.i] = sString
		x.i++
		if c == '"' {
			x.pop(true) // #"abc".len(): a chain may follow a string embedded in markup
			return
		}
	}
}

func (x *lexer) number() {
	i := x.i
	j := i
	if x.r[j] == '0' && strings.ContainsRune("xXbBoO", x.at(j+1)) {
		j += 2
		for j < x.n && (unicode.Is(unicode.ASCII_Hex_Digit, x.r[j]) || x.r[j] == '_') {
			j++
		}
	} else {
		for j < x.n && (isDigit(x.r[j]) || x.r[j] == '_') {
			j++
		}
		if x.at(j) == '.' && isDigit(x.at(j+1)) {
			j++
			for j < x.n && isDigit(x.r[j]) {
				j++
			}
		}
		if c := x.at(j); (c == 'e' || c == 'E') && (isDigit(x.at(j+1)) || (strings.ContainsRune("+-", x.at(j+1)) && isDigit(x.at(j+2)))) {
			j += 2
			for j < x.n && isDigit(x.r[j]) {
				j++
			}
		}
	}
	x.mark(i, j, sNumber)
	k := j
	for k < x.n && (unicode.IsLetter(x.r[k]) || x.r[k] == '%') {
		k++
	}
	x.mark(j, k, sUnit)
	x.i = k
}

func (x *lexer) code() {
	i := x.i
	c := x.r[i]
	sig := true
	defer func() {
		if sig {
			x.lastSig = c
		}
	}()
	path := x.pathNext
	if c != ' ' && c != '\t' {
		x.pathNext = false
	}
	switch {
	case c == ' ' || c == '\t':
		sig = false
		x.i++
	case c == '"' && path:
		j := i + 1
		for j < x.n && x.r[j] != '"' {
			j++
		}
		if j == x.n {
			x.strOpen() // runs on past the line: an ordinary string
			break
		}
		x.mark(i, j+1, sPath)
		x.i = j + 1
	case c == '/' && x.at(i+1) == '/':
		x.lineComment()
	case c == '/' && x.at(i+1) == '*':
		x.mark(i, i+2, sComment)
		x.i += 2
		x.push('c')
	case c == '"':
		x.strOpen()
	case c == '`':
		x.rawOpen()
	case c == '$':
		x.sty[i] = sMathD
		x.i++
		x.push('$')
	case isDigit(c) || (c == '.' && isDigit(x.at(i+1)) && !isIdCont(x.lastSig)):
		x.number()
	case isIdStart(c):
		x.codeIdent()
	case c == '<' && isIdStart(x.at(i+1)):
		j := i + 1
		for j < x.n && (isIdCont(x.r[j]) || strings.ContainsRune("-:.", x.r[j])) {
			j++
		}
		if x.at(j) == '>' {
			x.mark(i, j+1, sLabel)
			x.i = j + 1
		} else {
			x.sty[i] = sOp
			x.i++
		}
	case c == '(' || c == '{' || c == '[':
		x.sty[i] = sPunct
		if c == '[' {
			x.sty[i] = sCBrk
		}
		x.i++
		x.push(byte(c))
		if c == '(' {
			p := x.at(i - 1)
			x.group(!isIdCont(p) && p != ')' && p != ']')
			if x.parNext || x.arrowAfter(i) {
				x.parDepth = len(x.st)
			}
			if x.afterLet { // #let (x, y) = …: every name in the pattern is bound
				x.bindD, x.afterLet = len(x.st), false
			}
		}
		x.parNext = false
	case c == ')' || c == '}' || c == ']':
		x.sty[i] = sPunct
		x.i++
		want := map[rune]byte{')': '(', '}': '{', ']': '['}[c]
		if x.top() == want {
			x.afterLet = false
			x.pop(true)
			if len(x.st) < x.parDepth {
				x.parDepth = 0
			}
		} else if x.inl && c == ']' {
			x.sty[i] = sBad
		}
	case strings.ContainsRune("+-*/=<>!.:,;|&%^~?@#\\", c):
		if c == '.' && x.at(i+1) == '.' {
			x.mark(i, i+2, sOp)
			x.i += 2
			return
		}
		if c == '=' && x.at(i+1) == '>' {
			x.mark(i, i+2, sKeyword) // the arrow of a closure: show heading: it => …
			x.i += 2
			return
		}
		if strings.ContainsRune("=!<>+-*/", c) && x.at(i+1) == '=' {
			x.mark(i, i+2, sOp)
			x.i += 2
			return
		}
		x.sty[i] = sOp
		if c == ',' || c == ';' || c == ':' {
			x.sty[i] = sPunct
		}
		x.i++
		if c == ';' && x.inl && len(x.st) == x.inlDepth {
			x.inl = false // `#let x = 1; text`: a semicolon ends an embedded statement
		}
	default:
		x.sty[i] = sText
		x.i++
	}
}

func (x *lexer) codeIdent() {
	i := x.i
	j := x.ident(i)
	w := string(x.r[i:j])
	nx := x.at(j)
	s := sIdent
	afterDot := x.lastSig == '.' && x.at(i-1) == '.' && x.at(i-2) != '.'
	argStart := x.lastSig == '(' || x.lastSig == ',' || x.lastSig == '.' // .. for ..rest
	switch {
	case afterDot:
		s = sField
		if nx == '(' || nx == '[' {
			s = sFunc
		}
	case x.afterLet:
		s = sDef
		x.afterLet = false
		x.parNext = nx == '('
	case x.bindD > 0 && len(x.st) >= x.bindD && argStart && !codeKw[w]:
		s = sDef
	case codeKw[w]:
		s = kwStyle(w)
		if w == "let" {
			x.afterLet = true
		}
		x.pathNext = w == "import" || w == "include"
		x.forBind = w == "for"
	case x.forBind:
		s = sDef
	case constKw[w]:
		s = sConst
	case x.parDepth > 0 && len(x.st) == x.parDepth && x.top() == '(' && argStart:
		s = sParDef
	case x.arrowNext(j):
		s = sParDef
	case nx == ':' && x.at(j+1) != ':' && x.top() == '(':
		s = sParam
		if d := len(x.st) - 1; d < 64 && x.grp&(1<<d) != 0 {
			s = sField // a dictionary key: (a: 1) is read as d.a
		}
	default:
		s = x.nameStyle(w, nx)
	}
	x.mark(i, j, s)
	x.i = j
}

// arrowNext reports whether => follows j: it => … names the closure's one parameter.
func (x *lexer) arrowNext(j int) bool {
	for j < x.n && x.r[j] == ' ' {
		j++
	}
	return x.at(j) == '=' && x.at(j+1) == '>'
}

func (x *lexer) math() {
	i := x.i
	c := x.r[i]
	switch {
	case c == '$':
		x.sty[i] = sMathD
		x.i++
		x.pop(false)
	case c == '#':
		x.hash()
	case c == '"':
		x.strOpen()
	case c == '\\' && (i+1 == x.n || x.r[i+1] == ' '): // a line break inside the equation
		x.sty[i] = sOp
		x.i++
	case c == '\\' && i+1 < x.n:
		e := x.escEnd(i)
		x.mark(i, e, sEsc)
		x.i = e
	case c == '[' && x.at(i+1) == '|', c == '|' && x.at(i+1) == ']':
		x.mark(i, i+2, sMathOp) // the shorthands for ⟦ and ⟧
		x.i += 2
	case c == '/' && x.at(i+1) == '/':
		x.lineComment()
	case c == '/' && x.at(i+1) == '*':
		x.mark(i, i+2, sComment)
		x.i += 2
		x.push('c')
	case isDigit(c):
		j := i
		for j < x.n && (isDigit(x.r[j]) || (x.r[j] == '.' && isDigit(x.at(j+1)))) {
			j++
		}
		x.mark(i, j, sNumber)
		x.i = j
	case unicode.IsLetter(c):
		j := i + 1
		for j < x.n && (unicode.IsLetter(x.r[j]) || unicode.IsDigit(x.r[j])) {
			j++
		}
		for j-i > 1 && x.at(j) == '.' && unicode.IsLetter(x.at(j+1)) { // arrow.r.long; x.y is x, a dot, y
			j++
			for j < x.n && (unicode.IsLetter(x.r[j]) || unicode.IsDigit(x.r[j])) {
				j++
			}
		}
		s := sMathSym
		w := string(x.r[i:j])
		u, own := x.sy.get(w)
		switch {
		case j-i == 1:
			s = sMathVar
		case own && u != sIdent:
			s = u // the document's own: #let dist(a, b) = … used as $dist(p, q)$
		case x.at(j) == '(' || mathOpName[w]:
			s = sMathFn
		}
		x.mark(i, j, s)
		x.i = j
	case strings.ContainsRune("+-*=<>^_&!|'~:;,/", c):
		x.sty[i] = sMathOp
		x.i++
	case c == ' ' || c == '\t':
		x.i++
	default:
		x.sty[i] = sMath
		x.i++
	}
}

// toml lexes one whole front-matter line.
func (x *lexer) toml() {
	t := strings.TrimSpace(string(x.r))
	if t == "+++" {
		x.mark(0, x.n, sTDelim)
		for x.top() == 'A' {
			x.pop(false)
		}
		x.pop(false)
		x.i = x.n
		return
	}
	i := 0
	skip := func() {
		for i < x.n && (x.r[i] == ' ' || x.r[i] == '\t') {
			i++
		}
	}
	skip()
	key := ""
	if x.top() == 't' && i < x.n {
		switch c := x.r[i]; {
		case c == '#':
			x.mark(i, x.n, sTComment)
			x.i = x.n
			return
		case c == '[':
			x.mark(0, x.n, sTKey)
			x.i = x.n
			return
		default:
			j := i
			if c == '"' || c == '\'' {
				j++
				for j < x.n && x.r[j] != c {
					j++
				}
				j = min(j+1, x.n)
			} else {
				for j < x.n && (isIdCont(x.r[j]) || x.r[j] == '-' || x.r[j] == '.') {
					j++
				}
			}
			key = strings.Trim(string(x.r[i:j]), `"'`)
			if _, ok := tomlKnown[key]; ok {
				x.mark(i, j, sTKey)
			} else {
				x.mark(i, j, sTKeyU)
			}
			i = j
			skip()
			if i < x.n && x.r[i] == '=' {
				x.sty[i] = sTPunct
				i++
			} else if i < x.n {
				x.mark(i, x.n, sBad)
				x.i = x.n
				return
			}
		}
	}
	firstDone := x.top() != 't'
	patch := func(a, b int, kind byte) {
		if firstDone {
			return
		}
		firstDone = true
		if want, ok := tomlKnown[key]; ok && want != kind {
			x.mark(a, b, sBad)
		}
	}
	for {
		skip()
		if i >= x.n {
			break
		}
		c := x.r[i]
		switch {
		case c == '#':
			x.mark(i, x.n, sTComment)
			i = x.n
		case c == '"' || c == '\'':
			j := i + 1
			for j < x.n && x.r[j] != c {
				if c == '"' && x.r[j] == '\\' {
					j++
				}
				j++
			}
			j = min(j+1, x.n)
			x.mark(i, j, sTStr)
			patch(i, j, 's')
			i = j
		case c == '[' || c == '{':
			x.sty[i] = sTPunct
			patch(i, i+1, map[rune]byte{'[': 'a', '{': 't'}[c])
			x.push('A')
			i++
		case c == ']' || c == '}':
			x.sty[i] = sTPunct
			if x.top() == 'A' {
				x.pop(false)
			}
			i++
		case c == ',' || c == '=':
			x.sty[i] = sTPunct
			i++
		default:
			j := i
			for j < x.n && !strings.ContainsRune(" \t,]}=#", x.r[j]) {
				j++
			}
			if j == i {
				x.sty[i] = sBad
				i++
				break
			}
			w := string(x.r[i:j])
			k := j
			for k < x.n && x.r[k] == ' ' {
				k++
			}
			switch {
			case k < x.n && x.r[k] == '=':
				x.mark(i, j, sTKeyU)
			case w == "true" || w == "false":
				x.mark(i, j, sTBool)
				patch(i, j, 'b')
			case dateRe.MatchString(w):
				x.mark(i, j, sTDate)
				patch(i, j, 'd')
			case numRe.MatchString(w):
				x.mark(i, j, sTNum)
				patch(i, j, 'n')
			default:
				x.mark(i, j, sBad)
			}
			i = j
		}
	}
	x.i = x.n
}
