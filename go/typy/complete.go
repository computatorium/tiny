package main

import (
	"fmt"
	"maps"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"unicode/utf8"
)

type completion struct {
	start  Pos // where the word being completed begins
	prefix string
	shown  []*pickItem
	sel    int
}

// exact: Enter should keep its meaning, the word is already complete.
func (c *completion) exact() bool { return c.shown[c.sel].doc.name == c.prefix }

var docItems = map[*tyDoc]*pickItem{}

func itemFor(d *tyDoc) *pickItem {
	if it, ok := docItems[d]; ok {
		return it
	}
	it := newItem(d.name)
	it.base, it.doc = 0, d
	docItems[d] = it
	return it
}

var localDefRe = regexp.MustCompile(`(?:^|[#;{\s(])let\s+([A-Za-z_][\w-]*)\s*(\([^)]*\)?)?`)
var bindRe = regexp.MustCompile(`\bfor\s+([^{}=]*?)\s+in\b|\blet\s+(\([^()=]*\))\s*=|(\([^()]*\)|[A-Za-z_][\w-]*)\s*=>`)
var importRe = regexp.MustCompile(`import\s+("[^"]*")\s*(?::\s*\(?([\w\-, ]+(?:\s+as\s+[\w-]+)?(?:\s*,\s*[\w-]+(?:\s+as\s+[\w-]+)?)*)|\s+as\s+([\w-]+))?`)

// localDocs are the document's own definitions and imports.
func (e *Editor) localDocs() []*tyDoc {
	if e.locVer == e.version && e.locDocs != nil {
		return e.locDocs
	}
	out := []*tyDoc{}
	defer func() { e.locVer, e.locDocs = e.version, out }()
	seen := map[string]bool{}
	for L, l := range e.lines {
		for _, d := range l.lineDefs() {
			name := d[0]
			if seen[name] {
				continue
			}
			seen[name] = true
			if d[2] != "" {
				out = append(out, &tyDoc{kind: 'f', name: name, sig: name, ins: name, doc: "imported from " + d[2]})
				continue
			}
			kind := byte('k')
			if d[1] != "" {
				kind = 'f'
			}
			t := &tyDoc{kind: kind, name: name, sig: name + d[1], doc: fmt.Sprintf("defined on line %d", L+1)}
			if kind == 'f' && !strings.HasSuffix(d[1], ")") {
				t.sig += " …)" // the parameters go on below
			}
			if kind == 'k' {
				t.ins = name
			}
			out = append(out, t)
		}
	}
	return out
}

// lineDefs is lineDefs cached per line: this runs on every key typed in code.
func (l *Line) lineDefs() [][3]string {
	if !l.defOK || !l.defSty && len(l.sty) == len(l.r) {
		l.defs, l.binds, l.parOpen = lineDefs(l.r, l.sty)
		l.defOK, l.defSty = true, len(l.sty) == len(l.r)
	}
	return l.defs
}

func (e *Editor) syncSyms() {
	if e.syms != nil && e.symVer == e.version {
		return
	}
	e.symVer = e.version
	m := map[string]uint8{}
	shadow := func(w string) { // let post(title, body): in its body title is no function
		if _, ok := m[w]; !ok && stdName(w) {
			m[w] = sIdent
		}
	}
	for L, l := range e.lines {
		defs := l.lineDefs()
		for _, w := range l.binds {
			shadow(w)
		}
		for k, d := L+1, l.parOpen; d > 0 && k < len(e.lines) && k < L+60; k++ { // parameters, one to a line
			d = paramNames(e.lines[k].r, d, shadow)
		}
		for _, d := range defs {
			if _, ok := m[d[0]]; ok {
				continue
			}
			switch w := d[0]; {
			case d[1] == ".":
				m[w] = sModule
			case d[1] != "" || d[2] != "":
				m[w] = sUserFn
			default:
				shadow(w) // a variable
			}
		}
	}
	if e.syms == nil || !maps.Equal(m, e.syms.m) {
		g := uint32(1)
		if e.syms != nil {
			g = e.syms.gen + 1
		}
		e.syms = &symTab{m: m, gen: g}
	}
}

// restyle relexes lines a..b lexed with an older symTab; their states hold.
func (e *Editor) restyle(a, b int) {
	if e.lang == 'm' {
		e.mdContext()
		for L := max(a, 0); L <= b && L < e.valid; L++ {
			if l := e.lines[L]; l.symGen != e.mdGen {
				e.lexLine(L, l, e.states[L])
			}
		}
		return
	}
	if e.lang != 't' {
		return
	}
	for L := max(a, 0); L <= b && L < e.valid; L++ {
		if l := e.lines[L]; l.symGen != e.syms.gen {
			lexLineS(l, e.states[L], e.wiki, e.syms)
		}
	}
}

func stdName(w string) bool { return builtinFn[w] || namedConst[w] || modNS[w] || typeKw[w] }

func paramNames(r []rune, d int, add func(string)) int {
	start := true // a parameter may begin here
	for i := 0; i < len(r) && d > 0; i++ {
		switch c := r[i]; {
		case c == ' ' || c == '\t' || c == '.':
			continue
		case c == ',':
			start = d == 1
			continue
		case c == '"':
			for i++; i < len(r) && r[i] != '"'; i++ {
				if r[i] == '\\' {
					i++
				}
			}
		case c == '/' && i+1 < len(r) && r[i+1] == '/':
			return d
		case c == '(' || c == '[' || c == '{':
			d++
		case c == ')' || c == ']' || c == '}':
			d--
		case start && isIdStart(c):
			j := i
			for j < len(r) && (isIdCont(r[j]) || r[j] == '-') {
				j++
			}
			add(string(r[i:j]))
			i = j - 1
		}
		start = false
	}
	return d
}

func lineDefs(r []rune, sty []uint8) (out [][3]string, binds []string, open int) {
	arrow := hasRunes(r, "=>")
	if !hasRunes(r, "let") && !hasRunes(r, "import") && !arrow && !hasRunes(r, "for ") {
		return
	}
	s := string(r)
	kw := func(byteOff int, st uint8) bool {
		if len(sty) != len(r) {
			return true // not lexed yet: trust the pattern
		}
		i := utf8.RuneCountInString(s[:byteOff])
		return i < len(sty) && sty[i] == st
	}
	bind := func(w string) {
		if stdName(w) {
			binds = append(binds, w)
		}
	}
	for _, m := range localDefRe.FindAllStringSubmatchIndex(s, -1) {
		name := s[m[2]:m[3]]
		let := strings.LastIndex(s[:m[2]], "let")
		if let < 0 || !kw(let, sKeyword) {
			continue
		}
		params := ""
		if m[4] >= 0 {
			params = s[m[4]:m[5]]
			open = paramNames([]rune(s[m[4]+1:]), 1, bind)
		}
		out = append(out, [3]string{name, params, ""})
	}
	if arrow || strings.Contains(s, "for ") || strings.Contains(s, "let (") {
		for _, m := range bindRe.FindAllStringSubmatchIndex(s, -1) {
			for g, st := range []uint8{sCtl, sKeyword, sKeyword} { // for x in, let (a, b) =, (x) => and x =>
				at := m[0] // of the keyword; of an arrow, its end
				if g == 2 {
					at = m[1] - 2
				}
				if a, z := m[2+2*g], m[3+2*g]; a >= 0 && kw(at, st) {
					paramNames([]rune(strings.Trim(s[a:z], "()")), 1, bind)
				}
			}
		}
	}
	for _, m := range importRe.FindAllStringSubmatchIndex(s, -1) {
		if !kw(m[0], sKeyword) {
			continue
		}
		src := s[m[2]:m[3]]
		switch {
		case m[4] >= 0: // : a, b as c
			for _, n := range strings.Split(s[m[4]:m[5]], ",") {
				n = strings.TrimSpace(n)
				if _, alias, ok := strings.Cut(n, " as "); ok {
					n = strings.TrimSpace(alias)
				}
				if n != "" && n != "*" {
					out = append(out, [3]string{n, "", src})
				}
			}
		case m[6] >= 0: // as name
			out = append(out, [3]string{s[m[6]:m[7]], ".", src})
		default: // the module under its own name: "@preview/cetz:0.3.0" → cetz, "lib/util.typ" → util
			n := strings.Trim(src, `"`)
			n = filepath.Base(n)
			n, _, _ = strings.Cut(n, ":")
			n = strings.TrimSuffix(n, ".typ")
			if n != "" && isIdStart([]rune(n)[0]) {
				out = append(out, [3]string{n, ".", src})
			}
		}
	}
	return
}

// hasRunes is strings.Contains for an ASCII needle, without building a string.
func hasRunes(r []rune, sub string) bool {
	for i := 0; i+len(sub) <= len(r); i++ {
		j := 0
		for j < len(sub) && r[i+j] == rune(sub[j]) {
			j++
		}
		if j == len(sub) {
			return true
		}
	}
	return false
}

// Methods by receiver type: type|name(params)|what it does
const methodTable = `str|len()|length in bytes
str|first(default:)|first grapheme cluster, or default when empty
str|last(default:)|last grapheme cluster, or default when empty
str|at(index, default:)|grapheme cluster at a byte index
str|slice(start, end, count:)|part between two byte indices, or count bytes from start
str|clusters()|grapheme clusters as an array
str|codepoints()|code points as an array
str|contains(pattern)|whether it contains a string or regex
str|starts-with(pattern)|whether it starts with a pattern
str|ends-with(pattern)|whether it ends with a pattern
str|find(pattern)|first match as a string, or none
str|position(pattern)|byte index of the first match, or none
str|match(pattern)|first match with start, end and captures, or none
str|matches(pattern)|all matches with their captures
str|replace(pattern, replacement, count:)|replace matches with a string or function
str|rev()|reversed by grapheme clusters
str|split(pattern)|split into an array at a pattern, or at whitespace
str|trim(pattern, at:, repeat: true)|strip whitespace or a pattern from the ends
str|normalize(form: "nfc")|unicode normalization: "nfc", "nfd", "nfkc" or "nfkd"
array|len()|number of items
array|first(default:)|first item, or default when empty
array|last(default:)|last item, or default when empty
array|at(index, default:)|item at an index; negative counts from the end
array|push(value)|append (mutates)
array|pop()|remove and return the last item (mutates)
array|insert(index, value)|insert (mutates)
array|remove(index, default:)|remove and return the item at an index (mutates)
array|slice(start, end, count:)|part between two indices, or count items from start
array|contains(value)|whether it holds a value; also value in array
array|find(searcher)|first item where searcher is true, or none
array|position(searcher)|index of the first such item, or none
array|filter(test)|items where test is true
array|map(mapper)|transform every item
array|enumerate(start: 0)|(index, item) pairs
array|zip(exact: false, ..others)|pair up with other arrays
array|fold(init, folder)|reduce with an initial value
array|reduce(reducer)|reduce without an initial value
array|sum(default:)|add all items; default when empty
array|product(default:)|multiply all items; default when empty
array|any(test)|whether test holds for some item
array|all(test)|whether test holds for every item
array|flatten()|nested arrays into one
array|rev()|reversed
array|split(at)|split at a value
array|join(separator, last:, default:)|join into one value, with a different last separator
array|intersperse(separator)|put a separator between items
array|chunks(chunk-size, exact: false)|split into chunks of chunk-size items
array|windows(window-size)|overlapping windows of window-size items
array|sorted(key:, by:)|sorted copy, by a key function or a comparison
array|dedup(key:)|without duplicates
array|to-dict()|(key, value) pairs into a dictionary
dictionary|len()|number of pairs
dictionary|at(key, default:)|value for a key, or default when missing
dictionary|insert(key, value)|add or replace a pair (mutates)
dictionary|remove(key, default:)|remove a pair and return its value (mutates)
dictionary|keys()|the keys
dictionary|values()|the values
dictionary|pairs()|(key, value) pairs
dictionary|filter(test)|the pairs whose value passes the test
dictionary|map(mapper)|the same keys, every value transformed
arguments|pos()|the positional arguments, as an array
arguments|named()|the named arguments, as a dictionary
arguments|at(key, default:)|the argument at a position or of a name
arguments|filter(test)|the arguments that pass a test
arguments|map(mapper)|every argument transformed
str|to-unicode()|the code point of a single character
content|func()|the element function
content|has(field)|whether a field is set
content|at(field, default:)|a field's value
content|fields()|all fields as a dictionary
content|location()|where it is in the document
content|text|its text, for text elements
content|body|its body
function|with(..arguments)|pre-apply arguments
function|where(..fields)|a selector for elements with these fields
color|lighten(factor)|lighter
color|darken(factor)|darker
color|saturate(factor)|more saturated
color|desaturate(factor)|less saturated
color|negate(space: oklab)|complementary colour
color|rotate(angle, space: oklch)|rotate the hue
color|transparentize(scale)|more transparent
color|opacify(scale)|less transparent
color|components(alpha: true)|its components as an array
color|space()|its colour space, such as oklab or rgb
color|to-hex()|#rrggbb or #rrggbbaa
datetime|display(pattern: auto)|formatted: "[day].[month].[year]"
datetime|year()|the year
datetime|month()|the month
datetime|day()|the day
datetime|weekday()|day of the week, Monday = 1
datetime|hour()|the hour
datetime|minute()|the minute
datetime|second()|the second
datetime|ordinal()|day of the year
duration|seconds()|length in seconds
duration|minutes()|length in minutes
duration|hours()|length in hours
duration|days()|length in days
duration|weeks()|length in weeks
counter|get()|value here (needs context)
counter|final()|value at the end (needs context)
counter|at(selector)|value at a place (needs context)
counter|display(numbering: auto, both: false)|formatted value (needs context); both: true adds the final value
counter|step(level: 1)|increase
counter|update(update)|set to a value, or change with a function
state|get()|value here (needs context)
state|final()|value at the end (needs context)
state|at(selector)|value at a place (needs context)
state|update(update)|set to a value, or change with a function
location|page()|page number
location|position()|page and coordinates
location|page-numbering()|the page numbering pattern there
length|to-absolute()|resolved to an absolute length (needs context)
length|pt()|in points
length|mm()|in millimetres
length|cm()|in centimetres
length|inches()|in inches
length|abs|the absolute part
length|em|the font-relative part
angle|deg()|in degrees
angle|rad()|in radians
relative|ratio|the percentage part
relative|length|the length part
bytes|len()|number of bytes
bytes|at(index, default:)|byte at an index
bytes|slice(start, end, count:)|part between two indices
selector|or(..others)|matches any of the selectors
selector|and(..others)|matches all of the selectors
selector|before(end, inclusive: true)|only matches before end
selector|after(start, inclusive: true)|only matches after start
alignment|axis()|horizontal or vertical
alignment|inv()|the opposite alignment
alignment|x|the horizontal part
alignment|y|the vertical part
direction|axis()|horizontal or vertical
direction|start()|the alignment it starts at
direction|end()|the alignment it ends at
direction|inv()|the opposite direction
direction|sign()|1 or -1
gradient|stops()|the colour stops
gradient|space()|its colour space
gradient|relative()|what it is relative to
gradient|angle()|its angle
gradient|kind()|linear, radial or conic
gradient|sample(t)|colour at a position
gradient|samples(..ts)|colours at several positions
gradient|sharp(steps, smoothness: 0%)|hard steps instead of a smooth blend
gradient|repeat(repetitions, mirror: false)|repeat the gradient
gradient|center()|centre of a radial or conic gradient
gradient|radius()|radius of a radial gradient
gradient|focal-center()|focal centre of a radial gradient
gradient|focal-radius()|focal radius of a radial gradient
int|signum()|-1, 0 or 1
int|bit-not()|bitwise not
int|bit-and(rhs)|bitwise and
int|bit-or(rhs)|bitwise or
int|bit-xor(rhs)|bitwise xor
int|bit-lshift(shift)|shift bits left
int|bit-rshift(shift, logical: false)|shift bits right
int|to-bytes(endian: "little", size: 8)|as bytes
float|is-nan()|whether it is not a number
float|is-infinite()|whether it is infinite
float|signum()|-1.0 or 1.0
float|to-bytes(endian: "little", size: 8)|as bytes
version|at(index)|a component of the version`

type method struct{ recv, name, sig, doc string }

var methods = func() []method {
	var out []method
	for _, ln := range strings.Split(methodTable, "\n") {
		f := strings.SplitN(ln, "|", 3)
		name, _, _ := strings.Cut(f[1], "(")
		out = append(out, method{f[0], name, f[1], f[2]})
	}
	return out
}()

// guessType reads `let name = …` for what kind of value name holds.
func (e *Editor) guessType(name string) string {
	switch name {
	case "it", "body", "doc":
		return "content"
	}
	if d := lookupDoc(name, false); d != nil && (d.kind == 'f' || d.kind == 'c') {
		return "function" // heading.where, text.with
	}
	pre := "let " + name + " ="
	for L := e.cur.L; L >= 0; L-- {
		ln := string(e.lines[L].r)
		i := strings.Index(ln, pre)
		if i < 0 {
			continue
		}
		if sty := e.lines[L].sty; len(sty) == len(e.lines[L].r) {
			if ri := utf8.RuneCountInString(ln[:i]); ri < len(sty) && sty[ri] != sKeyword {
				continue // "let x =" in prose, a comment or raw text
			}
		}
		v := strings.TrimSpace(ln[i+len(pre):])
		switch {
		case v != "" && (isDigit(rune(v[0])) || v[0] == '-' && len(v) > 1 && isDigit(rune(v[1]))):
			return "number" // no methods worth listing
		case strings.HasPrefix(v, `"`), strings.HasPrefix(v, "read("), strings.HasPrefix(v, "upper("), strings.HasPrefix(v, "lower("):
			return "str"
		case strings.HasPrefix(v, "("):
			if depth := 0; true {
				for _, c := range v {
					switch c {
					case '(', '[', '{':
						depth++
					case ')', ']', '}':
						depth--
					case ':':
						if depth == 1 {
							return "dictionary"
						}
					}
				}
			}
			return "array"
		case strings.HasPrefix(v, "range("), strings.HasPrefix(v, "csv("):
			return "array"
		case strings.HasPrefix(v, "["):
			return "content"
		case strings.HasPrefix(v, "counter("):
			return "counter"
		case strings.HasPrefix(v, "state("):
			return "state"
		case strings.HasPrefix(v, "datetime"):
			return "datetime"
		case strings.HasPrefix(v, "rgb("), strings.HasPrefix(v, "luma("), strings.HasPrefix(v, "cmyk("), strings.HasPrefix(v, "color."):
			return "color"
		case strings.HasPrefix(v, "here()"):
			return "location"
		}
		return ""
	}
	return ""
}

// Values for named arguments, by parameter name. Quoted ones go in as strings.
var paramValues = map[string][]string{
	"fill":       colorNames,
	"stroke":     append([]string{"none", "1pt", "0.5pt + gray"}, colorNames...),
	"paint":      colorNames,
	"color":      colorNames,
	"align":      alignNames,
	"alignment":  alignNames,
	"numbering":  {`"1."`, `"1.1"`, `"1.a)"`, `"a)"`, `"i."`, `"I."`, `"(1)"`, `"1 / 1"`, "none"},
	"weight":     {`"regular"`, `"bold"`, `"light"`, `"medium"`, `"semibold"`, `"thin"`, `"extralight"`, `"extrabold"`, `"black"`, "700"},
	"style":      {`"normal"`, `"italic"`, `"oblique"`},
	"paper":      {`"a4"`, `"a5"`, `"a3"`, `"us-letter"`, `"us-legal"`, `"presentation-16-9"`, `"presentation-4-3"`},
	"lang":       {`"en"`, `"de"`, `"fr"`, `"es"`, `"it"`, `"nl"`, `"pt"`, `"sv"`, `"da"`, `"pl"`, `"ru"`, `"zh"`, `"ja"`},
	"dir":        {"ltr", "rtl", "ttb", "btt"},
	"kind":       {"image", "table", "raw", "math.equation"},
	"position":   {"top", "bottom"},
	"placement":  {"top", "bottom", "auto", "none"},
	"cap":        {`"butt"`, `"round"`, `"square"`},
	"join":       {`"miter"`, `"round"`, `"bevel"`},
	"supplement": {"auto", "none", "[Figure]"},
	"columns":    {"1", "2", "(1fr, 1fr)", "(auto, 1fr)"},
	"width":      {"100%", "auto", "1fr"},
	"height":     {"auto", "100%", "1fr"},
	"margin":     {"2cm", "(x: 2cm, y: 2.5cm)", "(top: 2cm, rest: 1.5cm)", "auto"},
	"inset":      {"5pt", "(x: 8pt, y: 4pt)"},
	"outset":     {"0pt", "(y: 3pt)"},
	"radius":     {"2pt", "4pt", "50%"},
	"spacing":    {"0.65em", "1.2em", "auto"},
	"leading":    {"0.65em"},
	"size":       {"11pt", "10pt", "12pt", "1.2em"},
	"depth":      {"1", "2", "3", "none"},
	"level":      {"1", "2", "3"},
	"indent":     {"0pt", "1em", "auto"},
	"gutter":     {"1em", "12pt"},
	"region":     {`"US"`, `"GB"`, `"DE"`, `"FR"`},
}

// more values, by parameter or by function.parameter
var _ = func() bool {
	maps.Copy(paramValues, map[string][]string{
		"top-edge":           {`"cap-height"`, `"ascender"`, `"x-height"`, `"baseline"`, `"bounds"`, "1em"},
		"bottom-edge":        {`"baseline"`, `"descender"`, `"bounds"`, "-0.2em"},
		"form":               {`"normal"`, `"prose"`, `"full"`, `"author"`, `"year"`, "none"},
		"fit":                {`"cover"`, `"contain"`, `"stretch"`},
		"bibliography.style": {`"ieee"`, `"apa"`, `"chicago-author-date"`, `"chicago-notes"`, `"mla"`, `"harvard-cite-them-right"`, `"nature"`, `"american-physics-society"`, `"nlm-citation-sequence"`},
		"cite.style":         {`"ieee"`, `"apa"`, `"chicago-author-date"`, `"mla"`, "auto"},
		"counter.key":        {"page", "heading", "figure", "math.equation", "footnote", `"‸"`},
		"text.dir":           {"auto", "ltr", "rtl"},
		"number-type":        {`"lining"`, `"old-style"`, "auto"},
		"number-width":       {`"proportional"`, `"tabular"`, "auto"},
		"hyphenate":          {"auto", "true", "false"},
		"marker":             {"[•]", "([•], [‣], [–])"},
		"body-indent":        {"0.5em", "1em"},
		"first-line-indent":  {"1em", "(amount: 1em, all: true)", "0pt"},
	})
	return true
}()

var colorNames = []string{"black", "gray", "silver", "white", "navy", "blue", "aqua", "teal", "eastern", "purple", "fuchsia", "maroon", "red", "orange", "yellow", "olive", "green", "lime", "luma(‸)", "rgb(\"#‸\")", "none"}
var alignNames = []string{"left", "center", "right", "top", "horizon", "bottom", "start", "end", "center + horizon"}

// generic values that fit almost any named argument
var anyValues = []string{"auto", "none", "true", "false"}

// functions whose first string argument is a file path, and the files they read
var pathFns = map[string][]string{
	"image": {".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp", ".pdf"}, "bibliography": {".bib", ".yml", ".yaml"},
	"json": {".json"}, "csv": {".csv", ".tsv"}, "yaml": {".yml", ".yaml"}, "toml": {".toml"}, "xml": {".xml", ".svg"},
	"cbor": {".cbor"}, "read": nil, "include": {".typ"}, "import": {".typ"}, "plugin": {".wasm"},
}

var labelRe = regexp.MustCompile(`<([A-Za-z_][\w\-:.]*)>`)
var bibPathRe = regexp.MustCompile(`bibliography\(\s*"([^"]+)"`)
var bibKeyRe = regexp.MustCompile(`(?m)^\s*@\w+\s*\{\s*([^,\s]+)\s*,`)
var hayKeyRe = regexp.MustCompile(`(?m)^([A-Za-z0-9_\-:.]+):\s*$`)

type bibCache struct {
	at   stamp
	keys []string
}

var bibs = map[string]*bibCache{}

func (e *Editor) labels() []*tyDoc {
	var out []*tyDoc
	seen := map[string]bool{}
	var bibFiles []string
	for L, l := range e.lines {
		x := l.refDefs()
		for _, n := range x.labels {
			if !seen[n] {
				seen[n] = true
				out = append(out, &tyDoc{kind: 'l', name: n, sig: n, ins: n, doc: fmt.Sprintf("label on line %d", L+1)})
			}
		}
		bibFiles = append(bibFiles, x.bibs...)
	}
	for _, b := range bibFiles {
		p := e.resolvePath(b)
		st := modTime(p)
		c := bibs[p]
		if c == nil || !c.at.Equal(st) {
			c = &bibCache{at: st}
			if data, err := os.ReadFile(p); err == nil && len(data) < 16<<20 {
				re := bibKeyRe
				if !strings.HasSuffix(p, ".bib") {
					re = hayKeyRe
				}
				for _, m := range re.FindAllSubmatch(data, -1) {
					c.keys = append(c.keys, string(m[1]))
				}
			}
			bibs[p] = c
		}
		for _, k := range c.keys {
			if !seen[k] {
				seen[k] = true
				out = append(out, &tyDoc{kind: 'l', name: k, sig: k, ins: k, doc: "cite · " + filepath.Base(b)})
			}
		}
	}
	return out
}

// lineRefs is what one line gives @references to point at.
type lineRefs struct {
	labels []string // <name>
	code   []string // label("name")
	bibs   []string // bibliography("file")
	open   bool     // an include, or a bibliography named some other way: labels we cannot see
}

var noRefs = &lineRefs{}

// refDefs is cached per line: every @ on screen asks after every edit.
func (l *Line) refDefs() *lineRefs {
	if l.refs != nil {
		return l.refs
	}
	l.refs = noRefs
	lab, call := hasRunes(l.r, "<"), hasRunes(l.r, "label(") || hasRunes(l.r, "bibliography(")
	incl := hasRunes(l.r, "include \"")
	if !lab && !call && !incl {
		return noRefs
	}
	x := &lineRefs{open: incl}
	s := string(l.r)
	if lab {
		for _, m := range labelRe.FindAllStringSubmatch(s, -1) {
			x.labels = append(x.labels, m[1])
		}
	}
	if call {
		for _, m := range codeLabelRe.FindAllStringSubmatch(s, -1) {
			x.code = append(x.code, m[1])
		}
		for _, m := range bibPathRe.FindAllStringSubmatch(s, -1) {
			x.bibs = append(x.bibs, m[1])
		}
		x.open = x.open || len(x.bibs) == 0 && strings.Contains(s, "bibliography(")
	}
	l.refs = x
	return x
}

// refIndex is what each @name can refer to, for one version of the text.
type refIndex struct {
	ver   int
	path  string
	known map[string]byte // 'l' a label, 'c' a bibliography key
	open  bool            // labels may come from elsewhere (#include, an unread bibliography): never flag
}

var codeLabelRe = regexp.MustCompile(`\blabel\(\s*"([^"]+)"`)

// refStyle is how to show @name: a known label, a citation, or a dangling one.
func (e *Editor) refStyle(name string) uint8 {
	x := e.refs
	if x == nil || x.ver != e.version || x.path != e.path {
		x = &refIndex{ver: e.version, path: e.path, known: map[string]byte{}}
		bib := false
		for _, l := range e.lines {
			d := l.refDefs()
			x.open = x.open || d.open
			for _, n := range d.code {
				x.known[n] = 'l'
			}
			bib = bib || len(d.bibs) > 0
		}
		cites := 0
		for _, d := range e.labels() {
			if strings.HasPrefix(d.doc, "cite") {
				if x.known[d.name] == 0 {
					x.known[d.name] = 'c'
				}
				cites++
			} else {
				x.known[d.name] = 'l'
			}
		}
		x.open = x.open || bib && cites == 0
		e.refs = x
	}
	switch x.known[name] {
	case 'l':
		return sRef
	case 'c':
		return sCite
	}
	if x.open {
		return sRef
	}
	return sRefBad
}

// refRuns lists the @references on line L that show other than plain sRef.
func (e *Editor) refRuns(L int) [][3]int {
	l := e.lines[L]
	if !hasRunes(l.r, "@") {
		return nil
	}
	var out [][3]int
	for c := 0; c < len(l.sty) && c < len(l.r); c++ {
		if l.sty[c] != sRef || l.r[c] != '@' {
			continue
		}
		z := c + 1
		for z < len(l.sty) && l.sty[z] == sRef && l.r[z] != '@' {
			z++
		}
		if s := e.refStyle(string(l.r[c+1 : z])); s != sRef {
			out = append(out, [3]int{c, z, int(s)})
		}
		c = z - 1
	}
	return out
}

// danglingRef is the @name under the cursor when no label of that name exists.
func (e *Editor) danglingRef() string {
	if e.cur.L >= len(e.lines) {
		return ""
	}
	e.lexTo(e.cur.L)
	for _, r := range e.refRuns(e.cur.L) {
		if r[2] == int(sRefBad) && e.cur.C >= r[0] && e.cur.C <= r[1] {
			return string(e.lines[e.cur.L].r[r[0]+1 : r[1]])
		}
	}
	return ""
}

func (e *Editor) resolvePath(p string) string {
	if strings.HasPrefix(p, "/") {
		root := e.root
		if root == "" {
			root = filepath.Dir(e.path)
		}
		return filepath.Join(root, p)
	}
	return filepath.Join(filepath.Dir(e.path), p)
}

// pathDocs lists files (and folders) matching what has been typed of a path.
func (e *Editor) pathDocs(typed string, exts []string) []*tyDoc {
	if e.path == "" {
		return nil
	}
	dirPart := ""
	if i := strings.LastIndex(typed, "/"); i >= 0 {
		dirPart = typed[:i+1]
	}
	dir := e.resolvePath(dirPart)
	if dirPart == "" {
		dir = filepath.Dir(e.path)
	}
	ents, err := os.ReadDir(dir)
	if err != nil {
		return nil
	}
	var out []*tyDoc
	for _, en := range ents {
		n := en.Name()
		if strings.HasPrefix(n, ".") || len(out) > 400 {
			continue
		}
		if en.IsDir() {
			if !skipDir[n] {
				out = append(out, &tyDoc{kind: 'd', name: dirPart + n + "/", sig: dirPart + n + "/", ins: dirPart + n + "/", doc: "folder"})
			}
			continue
		}
		ext := strings.ToLower(filepath.Ext(n))
		if (len(exts) > 0 && !slices.Contains(exts, ext)) || dir == filepath.Dir(e.path) && n == filepath.Base(e.path) {
			continue
		}
		out = append(out, &tyDoc{kind: 'P', name: dirPart + n, sig: dirPart + n, ins: dirPart + n, doc: "file"})
	}
	return out
}

// fonts come from `typst fonts`, asked once in the background.
func (e *Editor) fontDocs() []*tyDoc {
	if e.fonts == nil && !e.fontsAsked && e.typst != "" {
		e.fontsAsked = true
		typst := e.typst
		go func() {
			out, _ := exec.Command(typst, "fonts").Output()
			var fs []string
			for _, f := range strings.Split(string(out), "\n") {
				if f = strings.TrimSpace(f); f != "" {
					fs = append(fs, f)
				}
			}
			e.fontRes <- fs
		}()
	}
	var out []*tyDoc
	for _, f := range e.fonts {
		out = append(out, &tyDoc{kind: 'v', name: f, sig: f, ins: f, doc: "installed font"})
	}
	return out
}

func (e *Editor) complete(force bool) {
	e.comp = nil
	if e.lang == 'm' {
		e.mdComplete(force)
	}
	if e.hasSel || e.lang != 't' {
		return
	}
	line := e.lines[e.cur.L].r
	if e.cur.C < len(line) && isIdCont(line[e.cur.C]) {
		return // in the middle of a word
	}
	if e.completeString(line, force) || e.completeLabel(line, force) {
		return
	}
	a := identBack(line, e.cur.C)
	for a < e.cur.C && (line[a] == '.' || line[a] == '-' || isDigit(line[a])) {
		a++
	}
	prefix := string(line[a:e.cur.C])
	hash := a > 0 && line[a-1] == '#' && !(a > 1 && line[a-2] == '\\')
	mode := e.modeAt(Pos{e.cur.L, a})
	if mode == 'x' {
		return
	}
	// a method or field: x.le, f(x).le, "s".le, (1, 2).ma, calc.ab, or "x." just typed
	if mode != 'm' || hash {
		dot := -1
		if i := strings.LastIndex(prefix, "."); i > 0 {
			dot = a + utf8.RuneCountInString(prefix[:i])
		} else if a > 1 && line[a-1] == '.' && !isDigit(line[a-2]) {
			dot = a - 1
		}
		if dot > 0 {
			recv := recvBack(line, dot)
			sty := e.lines[e.cur.L].sty // modeAt is markup after an embedded #expr; its styles tell
			if recv != "" && (mode == 'c' || dot-1 < len(sty) && isCodeStyle(sty[dot-1])) {
				e.completeMember(recv, string(line[dot+1:e.cur.C]), Pos{e.cur.L, dot + 1}, false)
				return
			}
		}
	} else if i := strings.LastIndex(prefix, "."); i > 0 && !e.isModule(prefix[:i]) {
		return // a field in math: nothing to offer
	}
	pre := strings.TrimRight(string(line[:a]), " \t")
	if mode == 'k' && !hash { // markup: only the else of an if block just closed
		if kw := e.kwBefore(e.cur.L, pre); kw == "else{" || kw == "else[" {
			if prefix != "" && strings.HasPrefix("else", prefix) {
				e.showComp(elseItems(kw, prefix), Pos{e.cur.L, a}, prefix)
			}
		}
		return
	}
	math := mode == 'm' && !hash
	var call callCtx
	inCall := false
	if !math {
		call, inCall = e.callAt(Pos{e.cur.L, a})
	}
	value := inCall && !call.key // after "name:" or inside an expression argument
	kw := ""                     // what the text before the word leaves room for: set, show, for x, a block of if
	if !math {
		kw = e.kwBefore(e.cur.L, pre)
	}
	if a > 0 && line[a-1] == '<' && mode == 'c' && !hash {
		kw = "<" // a label in code: ref(<intro>), show <x>: …
	}
	switch {
	case kw != "" && (prefix != "" || force):
	case hash:
	case utf8.RuneCountInString(prefix) < 2 && !force && !(value && call.param != ""):
		return // single letters are mostly variables
	}
	if prefix == "" && !force && !(value && call.param != "" && e.cur.C > 0 && line[e.cur.C-1] == ' ') {
		return
	}
	toks := fzTokens([]rune(prefix))
	var cands []scored
	add := func(it *pickItem, bonus int) {
		d := it.doc
		mathy := d.kind == 'm' || d.kind == 's'
		local := strings.HasPrefix(d.doc, "defined") || strings.HasPrefix(d.doc, "imported") || strings.HasPrefix(d.doc, "bound")
		if d.kind == 'M' || d.kind == 'H' || d.kind == 'e' || mathy != math && !local && d.kind != 'v' || hash && d.kind == 'p' {
			return
		}
		if d.kind == 'k' && !local && (inCall || math) && argNoKw[d.name] {
			return // let, set, show … are statements, not arguments
		}
		v := 0
		if len(toks) > 0 {
			if v = fuzzy(toks[0], it, nil); v == fzNone {
				return
			}
		}
		cands = append(cands, scored{it, v + matchBonus(d.name, prefix) + bonus})
	}
	docItem := func(d *tyDoc) *pickItem {
		it := newItem(d.name)
		it.base, it.doc = 0, d
		return it
	}
	start := Pos{e.cur.L, a}
	switch kw { // places where only a few things fit
	case "set":
		for _, d := range elemDocs(setElems) {
			add(docItem(d), 0)
		}
		e.showComp(cands, start, prefix)
		return
	case "show":
		for _, d := range elemDocs(showElems) {
			d.ins = d.name
			add(docItem(d), 0)
		}
		for _, n := range whereElems {
			add(docItem(&tyDoc{kind: 'f', name: n + ".where", sig: n + ".where(field: value)", ins: n + ".where(‸)", doc: "the " + n + " elements with these fields"}), 0)
		}
		for _, s := range [][2]string{{`"text"`, `"‸"`}, {"regex", `regex("‸")`}, {"<label>", "<‸>"}, {"selector", "selector(‸)"}} {
			add(docItem(&tyDoc{kind: 'v', name: s[0], sig: s[0], ins: s[1], doc: "selector: what the rule applies to"}), -50)
		}
		for _, d := range e.labels() {
			if !strings.HasPrefix(d.doc, "cite") {
				add(docItem(&tyDoc{kind: 'l', name: d.name, sig: "<" + d.name + ">", ins: "<" + d.name + ">", doc: d.doc}), -20)
			}
		}
		e.showComp(cands, start, prefix)
		return
	case "in":
		add(docItem(&tyDoc{kind: 'k', name: "in", sig: "for x in collection", ins: "in ", doc: "what the loop goes over"}), 0)
		e.showComp(cands, start, prefix)
		return
	case "else{", "else[":
		for _, s := range elseItems(kw, prefix) {
			add(s.it, 400)
		}
	case "<":
		for _, d := range e.labels() {
			if d.name == prefix {
				continue // the label being typed, closed by a paired ">"
			}
			add(docItem(&tyDoc{kind: 'l', name: d.name, sig: "<" + d.name + ">", ins: d.name + ">", doc: d.doc}), 0)
		}
		e.showComp(cands, start, prefix)
		return
	case "show:":
		add(docItem(&tyDoc{kind: 'k', name: "set", sig: "show …: set func(arg: value)", ins: "set ‸", doc: "style what matches"}), 250)
		add(docItem(&tyDoc{kind: 'k', name: "it", sig: "it => …", ins: "it => ‸", doc: "a function of what matches: transform it"}), 240)
	}
	fn := strings.TrimSuffix(strings.TrimSuffix(call.name, ".where"), ".with")
	var ps []sigParam
	if inCall {
		if d := e.findDoc(fn, false); d != nil {
			ps = sigParams(d.sig, fn)
		}
	}
	if inCall && call.key { // the call's own parameters first, minus those already given
		for _, p := range ps {
			if p.named && !call.used[p.name] {
				sig := p.name + ":"
				if p.def != "" {
					sig += " " + p.def
				}
				add(docItem(&tyDoc{kind: 'p', name: p.name, sig: sig, ins: p.name + ": ", doc: "parameter of " + call.name}), 300)
			}
		}
		if call.pos == 0 && (fn == "ref" || fn == "cite") && call.name == fn {
			for _, d := range e.labels() {
				if fn == "ref" || strings.HasPrefix(d.doc, "cite") {
					add(docItem(&tyDoc{kind: 'l', name: d.name, sig: "<" + d.name + ">", ins: "<" + d.name + ">", doc: d.doc}), 350)
				}
			}
		}
		if p, ok := positional(ps, call.pos); ok && call.name == fn { // the value of a positional argument: align(center)
			for _, v := range append(slices.Clone(paramValues[fn+"."+p.name]), paramValues[p.name]...) {
				add(docItem(valueDoc(v, p.name)), 150)
			}
		}
	}
	if value && call.param != "" {
		if call.param == "font" {
			for _, f := range e.fontDocs() {
				f.ins = strconv.Quote(f.name)
				add(docItem(f), 170)
			}
		}
		for _, v := range paramVals(fn, call.param, ps) {
			add(docItem(valueDoc(v, call.param)), 150) // below a plain prefix match: fill: st → stack
		}
	}
	if !math {
		for _, n := range e.scopeBinds(start) {
			add(docItem(&tyDoc{kind: 'k', name: n, sig: n, ins: n, doc: "bound here"}), 80)
		}
	}
	for _, d := range e.localDocs() {
		add(docItem(d), 60)
	}
	for _, d := range tyDocs {
		add(itemFor(d), 0)
	}
	e.showComp(cands, start, prefix)
}

// matchBonus ranks an exact match over a prefix match over the rest.
func matchBonus(name, prefix string) int {
	switch {
	case prefix == "":
		return 0
	case name == prefix:
		return 300
	case strings.HasPrefix(name, prefix):
		return 200
	case strings.HasPrefix(strings.ToLower(name), strings.ToLower(prefix)):
		return 120
	}
	return 0
}

func valueDoc(v, param string) *tyDoc {
	n := strings.ReplaceAll(v, "‸", "")
	return &tyDoc{kind: 'v', name: n, sig: n, ins: v, doc: "value for " + param}
}

// elseItems are else and else if, after the block of an if.
func elseItems(kw, prefix string) []scored {
	o, c := "{", "}"
	if kw == "else[" {
		o, c = "[", "]"
	}
	var out []scored
	for i, d := range []*tyDoc{
		{kind: 'k', name: "else", sig: "else " + o + " … " + c, ins: "else " + o + "‸" + c, doc: "otherwise"},
		{kind: 'k', name: "else if", sig: "else if cond " + o + " … " + c, ins: "else if ‸ " + o + c, doc: "otherwise, if"},
	} {
		it := newItem(d.name)
		it.base, it.doc = 0, d
		out = append(out, scored{it, 10 - i})
	}
	return out
}

// keywords that start a statement, never an argument or maths
var argNoKw = map[string]bool{"let": true, "set": true, "show": true, "import": true, "include": true, "return": true}

// Element functions, as typst 0.15 accepts them in set and show rules.
var setElems = strings.Fields(`text strong emph underline overline strike highlight smallcaps sub super raw linebreak heading par
	list enum terms link footnote footnote.entry quote cite bibliography ref outline outline.entry figure figure.caption
	table table.header table.footer table.cell table.hline table.vline grid grid.cell grid.header grid.footer grid.hline grid.vline
	math.equation title smartquote image document page pagebreak colbreak columns align block box h v pad stack place move rotate
	scale skew repeat rect square circle ellipse line polygon curve enum.item par.line math.frac math.vec math.mat math.cases
	math.lr math.attach math.op math.cancel math.binom math.root math.class math.accent math.underbrace math.overbrace
	math.overline math.underline math.stretch math.limits`)
var showElems = append(strings.Fields("hide parbreak metadata list.item terms.item place.flush math.primes math.mid math.scripts"), setElems...)
var whereElems = []string{"heading", "figure", "raw", "math.equation", "list", "enum", "link", "ref", "cite", "table.cell"}

// elemDocs gives the reference entries of element functions, called name(…).
func elemDocs(names []string) []*tyDoc {
	var out []*tyDoc
	for _, n := range names {
		t := &tyDoc{kind: 'f', name: n, sig: n + "(…)", ins: n + "(‸)", doc: "element function"}
		if d := lookupDoc(n, false); d != nil && (d.kind == 'f' || d.kind == 'c') {
			t.sig, t.doc = strings.TrimPrefix(d.sig, "set "), d.doc
		}
		out = append(out, t)
	}
	return out
}

func (e *Editor) kwBefore(L int, pre string) string {
	e.lexTo(L)
	sty := e.lines[L].sty
	isKw := func(byteOff int) bool {
		i := utf8.RuneCountInString(pre[:byteOff])
		return i >= len(sty) || sty[i] == sKeyword || sty[i] == sCtl
	}
	word := func(w string) int { // where w ends pre as a word, or -1
		if !strings.HasSuffix(pre, w) {
			return -1
		}
		i := len(pre) - len(w)
		if i > 0 && (isIdCont(rune(pre[i-1])) || pre[i-1] == '.' || pre[i-1] == '-') || !isKw(i) {
			return -1
		}
		return i
	}
	switch {
	case word("set") >= 0:
		return "set"
	case word("show") >= 0:
		return "show"
	case forInRe.MatchString(pre):
		if m := forInRe.FindStringIndex(pre); isKw(m[0] + strings.Index(pre[m[0]:], "for")) {
			return "in"
		}
	case strings.HasSuffix(pre, ":"):
		for i := strings.LastIndex(pre, "show"); i >= 0; i = strings.LastIndex(pre[:i], "show") {
			if (i == 0 || !isIdCont(rune(pre[i-1]))) && isKw(i) {
				depth, colons := 0, 0
				for _, c := range pre[i+4 : len(pre)-1] {
					switch c {
					case '(', '[', '{':
						depth++
					case ')', ']', '}':
						depth--
					case ':':
						if depth == 0 {
							colons++
						}
					}
				}
				if depth == 0 && colons == 0 {
					return "show:"
				}
				break
			}
		}
	case strings.HasSuffix(pre, "}") || strings.HasSuffix(pre, "]"):
		if o, ok := e.openerOf(Pos{L, utf8.RuneCountInString(pre) - 1}); ok && e.ifBefore(o) {
			if strings.HasSuffix(pre, "}") {
				return "else{"
			}
			return "else["
		}
	}
	return ""
}

// openerOf finds the code bracket that the one at p closes.
func (e *Editor) openerOf(p Pos) (Pos, bool) {
	depth := 0
	for L, n := p.L, 0; L >= 0 && n < 400; L, n = L-1, n+1 {
		e.lexTo(L)
		r, sty := e.lines[L].r, e.lines[L].sty
		i := len(r) - 1
		if L == p.L {
			i = p.C
		}
		for ; i >= 0; i-- {
			if i >= len(sty) || sty[i] != sPunct && sty[i] != sCBrk {
				continue
			}
			switch r[i] {
			case ')', ']', '}':
				depth++
			case '(', '[', '{':
				if depth--; depth == 0 {
					return Pos{L, i}, true
				}
			}
		}
	}
	return Pos{}, false
}

// ifBefore: the block opening at o is the body of an if (or else if).
func (e *Editor) ifBefore(o Pos) bool {
	r, sty := e.lines[o.L].r, e.lines[o.L].sty
	for i := o.C - 2; i >= 0; i-- {
		if i < len(sty) && (sty[i] == sPunct || sty[i] == sCBrk) && (r[i] == '[' || r[i] == '{' || r[i] == ']' || r[i] == '}') {
			return false // another block in between
		}
		if r[i] == 'i' && r[i+1] == 'f' && (i == 0 || !isIdCont(r[i-1])) && (i+2 >= len(r) || !isIdCont(r[i+2]) && r[i+2] != '-') {
			return i < len(sty) && (sty[i] == sKeyword || sty[i] == sCtl)
		}
	}
	return false
}

var forInRe = regexp.MustCompile(`(?:^|[^\w-])for\s+(?:\([^()]*\)|[A-Za-z_][\w-]*)$`)

func (e *Editor) scopeBinds(p Pos) []string {
	var out []string
	seen := map[string]bool{}
	addName := func(n string) {
		if !seen[n] {
			seen[n] = true
			out = append(out, n)
		}
	}
	scan := func(seg string) {
		if !strings.Contains(seg, "=>") && !strings.Contains(seg, "for") && !strings.Contains(seg, "let") {
			return
		}
		for _, m := range bindRe.FindAllStringSubmatch(seg, -1) {
			for _, g := range m[1:] {
				if g != "" {
					paramNames([]rune(strings.Trim(g, "()")+")"), 1, addName)
				}
			}
		}
		for _, m := range localDefRe.FindAllStringSubmatch(seg, -1) {
			if len(m[2]) > 1 {
				paramNames([]rune(m[2][1:]), 1, addName)
			}
		}
	}
	e.lexTo(p.L)
	r := e.lines[p.L].r
	scan(string(r[:min(p.C, len(r))]))
	depth := 0
	for L, n := p.L, 0; L >= 0 && n < 200; L, n = L-1, n+1 {
		e.lexTo(L)
		r, sty := e.lines[L].r, e.lines[L].sty
		i := len(r)
		if L == p.L {
			i = min(p.C, len(r))
		}
		for i--; i >= 0; i-- {
			if i >= len(sty) || sty[i] != sPunct && sty[i] != sCBrk {
				continue
			}
			switch r[i] {
			case ')', ']', '}':
				depth++
			case '(', '[', '{':
				if depth > 0 {
					depth--
				} else if L != p.L {
					scan(string(r[:i]))
				}
			}
		}
	}
	return out
}

// recvBack finds the receiver of the "." at dot: x, x.y, f(x).g(y), "str", (1, 2).
func recvBack(line []rune, dot int) string {
	i := dot
scan:
	for i > 0 {
		switch ch := line[i-1]; {
		case ch == ')' || ch == ']':
			depth, j := 0, i-1
			for ; j >= 0; j-- {
				if c := line[j]; c == ')' || c == ']' || c == '}' {
					depth++
				} else if c == '(' || c == '[' || c == '{' {
					if depth--; depth == 0 {
						break
					}
				}
			}
			if j < 0 {
				return ""
			}
			i = j
		case ch == '"':
			j := i - 2
			for j >= 0 && (line[j] != '"' || j > 0 && line[j-1] == '\\') {
				j--
			}
			if j < 0 {
				return ""
			}
			i = j
			break scan // a string literal starts the chain
		case isIdCont(ch) || ch == '.' || ch == '-':
			i--
		default:
			break scan
		}
	}
	return strings.TrimLeft(string(line[i:dot]), ".-")
}

// sigParam is one parameter of a signature.
type sigParam struct {
	name, def   string // def: the default the signature shows, if any
	named, rest bool   // rest: ..items takes every positional argument left
}

func sigParams(sig, fn string) []sigParam {
	var out []sigParam
	seen := map[string]bool{}
	for _, alt := range strings.Split(sig, " · ") {
		i := strings.Index(alt, fn+"(")
		if i >= 0 {
			i += len(fn)
		} else if i = strings.Index(alt, "("); i < 0 {
			continue
		}
		depth, from, inStr := 0, i+1, false
		arg := func(s string) {
			s = strings.TrimSpace(s)
			p := sigParam{rest: strings.HasPrefix(s, "..")}
			s = strings.TrimPrefix(s, "..")
			if k, v, ok := strings.Cut(s, ":"); ok && identRe.MatchString(strings.TrimSpace(k)) {
				p.name, p.def, p.named = strings.TrimSpace(k), strings.TrimSpace(v), true
			} else if identRe.MatchString(s) {
				p.name = s
			} else {
				return
			}
			if !seen[p.name] {
				seen[p.name] = true
				out = append(out, p)
			}
		}
	args:
		for j := i; j < len(alt); j++ {
			c := alt[j]
			if inStr {
				inStr = c != '"'
				continue
			}
			switch c {
			case '"':
				inStr = true
			case '(', '[', '{':
				depth++
			case ')', ']', '}':
				if depth--; depth == 0 {
					arg(alt[from:j])
					break args
				}
			case ',':
				if depth == 1 {
					arg(alt[from:j])
					from = j + 1
				}
			}
		}
	}
	return out
}

var identRe = regexp.MustCompile(`^[A-Za-z_][\w-]*$`)

// positional is the parameter that the n-th positional argument fills.
func positional(ps []sigParam, n int) (sigParam, bool) {
	k := 0
	for _, p := range ps {
		if p.named {
			continue
		}
		if k == n || p.rest {
			return p, true
		}
		k++
	}
	return sigParam{}, false
}

func paramVals(fn, param string, ps []sigParam) []string {
	out, ok := paramValues[fn+"."+param]
	if !ok {
		out, ok = paramValues[param]
	}
	out = slices.Clone(out)
	if !ok && boolParams[param] {
		out = []string{"true", "false"}
	}
	for _, p := range ps {
		if p.name == param && p.def != "" && p.def != "…" && !strings.ContainsAny(p.def, "…|") && !slices.Contains(out, p.def) {
			out = append(out, p.def)
		}
	}
	if len(out) == 0 {
		out = anyValues
	}
	return out
}

// strVals are the string values of param, without their quotes.
func strVals(fn, param string) []string {
	var out []string
	for _, v := range paramVals(fn, param, nil) {
		if len(v) > 1 && v[0] == '"' && strings.HasSuffix(v, `"`) && !strings.Contains(v, "‸") {
			out = append(out, v[1:len(v)-1])
		}
	}
	return out
}

// parameters that take true or false
var boolParams = map[string]bool{"justify": true, "block": true, "outlined": true, "breakable": true, "weak": true, "float": true,
	"clip": true, "sticky": true, "hyphenate": true, "kerning": true, "ligatures": true, "overhang": true, "enabled": true,
	"alternative": true, "repeat": true, "tight": true, "reversed": true, "full": true, "evade": true, "background": true,
	"flipped": true, "limits": true, "exact": true, "inclusive": true, "bookmarked": true, "smallcaps": true, "discretionary-ligatures": true,
	"historical-ligatures": true, "slashed-zero": true, "fractions": true}

// modNames are the modules whose members are not all in the reference.
var modNames = map[string]bool{"sym": true, "math": true, "std": true, "sys": true, "calc": true}

func (e *Editor) modMembers(recv string) []*tyDoc {
	root, _, _ := strings.Cut(recv, ".")
	pre := recv + "."
	if !modNames[root] && !e.isModule(recv) {
		return nil
	}
	out := []*tyDoc{}
	seen := map[string]bool{}
	member := func(d *tyDoc, short string) {
		if short == "" || seen[short] {
			return
		}
		seen[short] = true
		ins := d.snippet()
		if strings.HasPrefix(ins, d.name) {
			ins = short + ins[len(d.name):]
		} else {
			ins = short
		}
		out = append(out, &tyDoc{kind: d.kind, name: short, sig: d.sig, ins: ins, doc: d.doc, also: d.also})
	}
	sub := strings.TrimPrefix(pre, root+".")
	for _, d := range tyDocs {
		switch {
		case strings.HasPrefix(d.name, pre):
			member(d, d.name[len(pre):])
		case (root == "sym" || root == "math") && d.kind == 's' && strings.HasPrefix(d.name, sub),
			root == "math" && d.kind == 'm' && strings.HasPrefix(d.name, sub),
			root == "std" && recv == "std" && (d.kind == 'f' || d.kind == 'c'):
			member(d, d.name[len(sub):])
		}
	}
	if recv == "sys" {
		member(&tyDoc{kind: 'v', name: "version", sig: "sys.version", doc: "the version of typst compiling"}, "version")
		member(&tyDoc{kind: 'v', name: "inputs", sig: "sys.inputs", doc: "strings given with --input key=value"}, "inputs")
	}
	if recv == "std" {
		for m := range modNames {
			if m != "std" {
				member(&tyDoc{kind: 'v', name: m, sig: "std." + m, doc: "module"}, m)
			}
		}
	}
	if d := lookupDoc(recv, false); d != nil && (d.kind == 'f' || d.kind == 'c') {
		for _, m := range methods {
			if m.recv == "function" {
				member(&tyDoc{kind: '.', name: m.name, sig: m.sig, ins: m.name + "(‸)", doc: "function · " + m.doc}, m.name)
			}
		}
	}
	return out
}

// what calling a function gives, for the methods after it
var callType = map[string]string{"range": "array", "datetime": "datetime", "datetime.today": "datetime", "counter": "counter",
	"state": "state", "rgb": "color", "luma": "color", "cmyk": "color", "oklab": "color", "oklch": "color", "color.mix": "color",
	"here": "location", "str": "str", "upper": "str", "lower": "str", "lorem": "str", "read": "str", "repr": "str",
	"csv": "array", "query": "array", "array": "array", "dictionary": "dictionary", "selector": "selector", "measure": "dictionary"}

// what a method gives, by receiver.method
var methodRet = map[string]string{"str.split": "array", "str.clusters": "array", "str.codepoints": "array", "str.matches": "array",
	"str.trim": "str", "str.replace": "str", "str.slice": "str", "str.rev": "str", "str.first": "str", "str.last": "str",
	"str.at": "str", "str.normalize": "str", "str.find": "str", "str.match": "dictionary",
	"array.map": "array", "array.filter": "array", "array.rev": "array", "array.sorted": "array", "array.slice": "array",
	"array.flatten": "array", "array.dedup": "array", "array.zip": "array", "array.enumerate": "array", "array.chunks": "array",
	"array.windows": "array", "array.intersperse": "array", "array.split": "array", "array.to-dict": "dictionary",
	"dictionary.keys": "array", "dictionary.values": "array", "dictionary.pairs": "array",
	"content.fields": "dictionary", "content.func": "function", "content.location": "location",
	"color.lighten": "color", "color.darken": "color", "color.saturate": "color", "color.desaturate": "color",
	"color.negate": "color", "color.rotate": "color", "color.transparentize": "color", "color.opacify": "color",
	"color.components": "array", "color.to-hex": "str", "datetime.display": "str",
	"counter.get": "array", "counter.final": "array", "counter.at": "array", "location.position": "dictionary",
	"function.with": "function", "function.where": "selector",
	"selector.or": "selector", "selector.and": "selector", "selector.before": "selector", "selector.after": "selector"}

// methods of selectors, which the method table leaves out
var selectorMethods = []method{{"selector", "or", "or(..others)", "what matches this or the others"},
	{"selector", "and", "and(..others)", "what matches this and all the others"},
	{"selector", "before", "before(end, inclusive: true)", "what matches before end"},
	{"selector", "after", "after(start, inclusive: true)", "what matches after start"}}

func (e *Editor) exprType(x string) string {
	x = strings.TrimSpace(x)
	if x == "" {
		return ""
	}
	switch c := x[0]; {
	case c == '"':
		return "str"
	case c == '[':
		return "content"
	case isDigit(rune(c)):
		return "number"
	case c == '(' && closeOf(x, 0) == len(x)-1:
		depth := 0
		for _, c := range x {
			switch c {
			case '(', '[', '{':
				depth++
			case ')', ']', '}':
				depth--
			case ':':
				if depth == 1 {
					return "dictionary"
				}
			}
		}
		return "array"
	}
	if strings.HasSuffix(x, "]") {
		return "content" // text(…)[…]
	}
	if !strings.HasSuffix(x, ")") {
		if lastTopDot(x) < 0 {
			return e.guessType(x)
		}
		return "" // a field
	}
	head := ""
	for i := range len(x) { // the call's own "("
		if x[i] == '(' && closeOf(x, i) == len(x)-1 {
			head = x[:i]
			break
		}
	}
	if head == "" {
		return ""
	}
	if t, ok := callType[head]; ok {
		return t
	}
	j := lastTopDot(head)
	if j < 0 {
		if d := lookupDoc(head, false); d != nil && d.kind == 'c' {
			return "content"
		}
		return ""
	}
	return methodRet[e.exprType(head[:j])+"."+head[j+1:]]
}

// closeOf is the index of the bracket closing the one at i in s, or -1.
func closeOf(s string, i int) int {
	depth, inStr := 0, false
	for j := i; j < len(s); j++ {
		c := s[j]
		switch {
		case inStr:
			if c == '\\' {
				j++
			} else if c == '"' {
				inStr = false
			}
		case c == '"':
			inStr = true
		case c == '(' || c == '[' || c == '{':
			depth++
		case c == ')' || c == ']' || c == '}':
			if depth--; depth == 0 {
				return j
			}
		}
	}
	return -1
}

// lastTopDot is the index of the last "." in s outside brackets and strings, or -1.
func lastTopDot(s string) int {
	last, depth, inStr := -1, 0, false
	for j := 0; j < len(s); j++ {
		c := s[j]
		switch {
		case inStr:
			if c == '\\' {
				j++
			} else if c == '"' {
				inStr = false
			}
		case c == '"':
			inStr = true
		case c == '(' || c == '[' || c == '{':
			depth++
		case c == ')' || c == ']' || c == '}':
			depth--
		case c == '.' && depth == 0:
			last = j
		}
	}
	return last
}

func (e *Editor) showComp(cands []scored, start Pos, prefix string) {
	if len(cands) == 0 {
		return
	}
	slices.SortStableFunc(cands, func(x, y scored) int {
		if x.score != y.score {
			return y.score - x.score
		}
		return len(x.it.text) - len(y.it.text)
	})
	c := &completion{start: start, prefix: prefix}
	seen := map[string]bool{}
	for _, s := range cands {
		if len(c.shown) == 40 {
			break
		}
		if k := s.it.doc.name + "\x00" + s.it.doc.ins; !seen[k] {
			seen[k] = true
			c.shown = append(c.shown, s.it)
		}
	}
	if len(c.shown) == 1 && c.exact() {
		return // nothing left to offer
	}
	e.comp = c
}

// rankDocs fuzzy-matches docs against what was typed; bonus ranks some higher.
func rankDocs(prefix string, docs []*tyDoc, bonus func(*tyDoc) int) []scored {
	toks := fzTokens([]rune(prefix))
	var out []scored
	for _, d := range docs {
		it := newItem(d.name)
		it.base, it.doc = 0, d
		v := 0
		if len(toks) > 0 {
			if v = fuzzy(toks[0], it, nil); v == fzNone {
				continue
			}
		}
		out = append(out, scored{it, v + matchBonus(d.name, prefix) + bonus(d)})
	}
	return out
}

// isModule: names with members in the reference (calc, sym, table, math…).
func (e *Editor) isModule(name string) bool {
	pre := name + "."
	for _, d := range tyDocs {
		if strings.HasPrefix(d.name, pre) {
			return true
		}
	}
	return false
}

func (e *Editor) completeMember(recv, typed string, start Pos, math bool) {
	if math {
		return
	}
	none := func(*tyDoc) int { return 0 }
	if docs := e.modMembers(recv); docs != nil {
		e.showComp(rankDocs(typed, docs, none), start, typed)
		return
	}
	t := e.exprType(recv)
	ms := methods
	if t == "selector" {
		ms = selectorMethods
	}
	var docs []*tyDoc
	seen := map[string]bool{}
	for _, m := range ms {
		if t != "" && m.recv != t || seen[m.name] {
			continue
		}
		seen[m.name] = true
		ins := m.sig
		if strings.Contains(ins, "(") {
			if strings.HasSuffix(ins, "()") {
				ins = m.name + "()"
			} else {
				ins = m.name + "(‸)"
			}
		}
		docs = append(docs, &tyDoc{kind: '.', name: m.name, sig: m.sig, ins: ins, doc: m.recv + " · " + m.doc})
	}
	e.showComp(rankDocs(typed, docs, none), start, typed)
}

// completeLabel offers labels and citation keys after @ in markup.
func (e *Editor) completeLabel(line []rune, force bool) bool {
	a := e.cur.C
	for a > 0 && (isIdCont(line[a-1]) || line[a-1] == '-' || line[a-1] == ':' || line[a-1] == '.') {
		a--
	}
	if a == 0 || line[a-1] != '@' || a > 1 && (isIdCont(line[a-2]) || line[a-2] == '\\') {
		return false // e.g. an e-mail address
	}
	if m := e.modeAt(Pos{e.cur.L, a - 1}); m != 'k' {
		return false
	}
	typed := string(line[a:e.cur.C])
	e.showComp(rankDocs(typed, e.labels(), func(*tyDoc) int { return 0 }), Pos{e.cur.L, a}, typed)
	return true
}

func (e *Editor) completeString(line []rune, force bool) bool {
	c := e.cur.C
	if c == 0 {
		return false
	}
	e.lexTo(e.cur.L)
	sty := e.lines[e.cur.L].sty
	str := func(k int) bool { // an import path is a string too, and so is a #wikipedia("title") once it is known
		return sty[k] == sString || sty[k] == sPath || sty[k] == sWiki || sty[k] == sWikiBad
	}
	q := c - 1
	for q >= 0 && line[q] != '"' {
		q--
	}
	if q < 0 || q >= len(sty) || !str(q) {
		return false
	}
	if c < len(sty) && c < len(line) && str(c) && line[c] != '"' {
		return false
	}
	for k := q + 1; k < c; k++ { // the quote must open this string, not close an earlier one
		if k < len(sty) && !str(k) {
			return false
		}
	}
	if q > 0 && q-1 < len(sty) && str(q-1) && line[q-1] != '(' {
		return false
	}
	typed := string(line[q+1 : c])
	start := Pos{e.cur.L, q + 1}
	before := strings.TrimRight(string(line[:q]), " ")
	if strings.HasSuffix(before, "include") || strings.HasSuffix(before, "import") {
		e.showComp(rankDocs(typed, e.pathDocs(typed, pathFns["include"]), dirLast), start, typed)
		return true
	}
	call, ok := e.callAt(Pos{e.cur.L, q})
	if !ok {
		return true // some other string: nothing to offer, and not code either
	}
	switch {
	case call.param == "font":
		var docs []*tyDoc
		for _, f := range e.fontDocs() {
			docs = append(docs, f)
		}
		e.showComp(rankDocs(typed, docs, func(*tyDoc) int { return 0 }), start, typed)
	case call.param != "":
		var docs []*tyDoc
		fn := strings.TrimSuffix(strings.TrimSuffix(call.name, ".where"), ".with")
		for _, v := range strVals(fn, call.param) {
			docs = append(docs, &tyDoc{kind: 'v', name: v, sig: v, ins: v, doc: "value for " + call.param})
		}
		e.showComp(rankDocs(typed, docs, func(*tyDoc) int { return 0 }), start, typed)
	case call.key:
		if exts, ok := pathFns[call.name]; ok {
			e.showComp(rankDocs(typed, e.pathDocs(typed, exts), dirLast), start, typed)
		}
	}
	return true
}

func dirLast(d *tyDoc) int {
	if d.kind == 'd' {
		return -5
	}
	return 0
}

func (e *Editor) acceptComp() {
	c := e.comp
	e.comp = nil
	if e.cur.L != c.start.L || e.cur.C < c.start.C || e.cur.C > e.lineLen(e.cur.L) || c.sel >= len(c.shown) {
		return // the cursor moved away from the word: never replace across it
	}
	d := c.shown[c.sel].doc
	ins := d.snippet()
	line := e.lines[e.cur.L].r
	if e.lang == 't' && e.cur.C < len(line) && (line[e.cur.C] == '(' || line[e.cur.C] == '[') {
		ins = d.name // the arguments are already there
	}
	z := e.cur
	z.C += typedAhead(ins, line[e.cur.C:])
	e.brk = true
	e.insertSnippet2(c.start, z, ins)
	if d.kind == 'd' || d.kind == 'p' {
		e.complete(true) // into the folder, or the parameter's values
	}
}

func typedAhead(ins string, rest []rune) int {
	full := []rune(strings.ReplaceAll(ins, "‸", ""))
	best := 0
	for k := len(full) - 1; k >= 0 && strings.ContainsRune(")]}>,:\" ", full[k]); k-- {
		head, tail := string(full[:k]), full[k:]
		if open := map[rune]bool{')': strings.Count(head, "(") > strings.Count(head, ")"), ']': strings.Count(head, "[") > strings.Count(head, "]"),
			'}': strings.Count(head, "{") > strings.Count(head, "}"), '>': strings.Count(head, "<") > strings.Count(head, ">"),
			'"': strings.Count(head, `"`)%2 == 1}; open[full[k]] {
			break // it closes what ins opens
		}
		i, j, hit := 0, 0, false
		for j < len(tail) {
			switch {
			case tail[j] == ' ':
				j++
			case i < len(rest) && rest[i] == ' ':
				i++
			case i < len(rest) && rest[i] == tail[j]:
				i, j, hit = i+1, j+1, true
			default:
				hit, j = false, len(tail)+1
			}
		}
		if hit && j == len(tail) {
			for tail[len(tail)-1] == ' ' && i < len(rest) && rest[i] == ' ' {
				i++
			}
			best = i
		}
	}
	return best
}

func (e *Editor) insertSnippet(at Pos, s string) { e.insertSnippet2(at, at, s) }

// insertSnippet2 replaces [a, z) with s and puts the cursor where s has ‸.
func (e *Editor) insertSnippet2(a, z Pos, s string) {
	before, after, _ := strings.Cut(s, "‸")
	end := e.edit(a, z, before+after, 'x')
	e.cur = end
	for range utf8.RuneCountInString(after) {
		e.cur = e.left1(e.cur)
	}
	e.hasSel, e.want = false, -1
}

func (e *Editor) compPopup(curX, curY int) []overlay {
	c := e.comp
	th := e.th
	n := min(len(c.shown), 8)
	top := 0
	if c.sel >= n {
		top = c.sel - n + 1
	}
	w := 0
	for _, it := range c.shown[top : top+n] {
		w = max(w, strWidth(it.doc.sig)+4)
	}
	sel := c.shown[c.sel].doc
	w = min(max(w, strWidth(sel.doc)+3, 24), e.W-2)
	x := max(curX-strWidth(c.prefix)-3, 0) // names line up with the word typed
	x = min(x, e.W-w)
	rows := n + 1
	y0 := curY + 1
	if y0+rows > e.H-1 {
		y0 = max(curY-rows, 1)
	}
	box := mix(th.p.bg, th.p.fg, .07)
	toks := fzTokens([]rune(c.prefix))
	var out []overlay
	for i, it := range c.shown[top : top+n] {
		bg := box
		if top+i == c.sel {
			bg = th.p.sel
		}
		var sb strings.Builder
		icon := map[byte]string{'f': "ƒ", 'c': "ƒ", 'k': "k", 'm': "∫", 's': "α", 'p': "·", 'v': "=", 'l': "@", 'P': "▫", 'd': "▸", '.': ".",
			'T': "τ", 'K': "=", 'e': "☺", 'M': "¶"}[it.doc.kind]
		sb.WriteString(paint(th.dim, bg, false) + " " + icon + " ")
		hl := make([]bool, len(it.text))
		for _, t := range toks {
			fuzzy(t, it, hl)
		}
		cells := 3
		for j, r := range it.text {
			if hl[j] {
				sb.WriteString(paint(th.p.org, bg, true))
			} else {
				sb.WriteString(paint(th.p.fg, bg, false))
			}
			sb.WriteRune(r)
			cells++
		}
		rest := strings.TrimPrefix(it.doc.sig, it.doc.name)
		if strings.IndexByte("skpeKT", it.doc.kind) >= 0 {
			rest = "  " + it.doc.sig
		}
		rest = fitHead(rest, w-cells)
		sb.WriteString(paint(th.dim, bg, false) + rest + strings.Repeat(" ", max(w-cells-strWidth(rest), 0)))
		out = append(out, overlay{y0 + i, x, sb.String()})
	}
	doc := fitHead(" "+sel.doc, w)
	out = append(out, overlay{y0 + n, x, paint(th.ui, box, false) + doc + strings.Repeat(" ", max(w-strWidth(doc), 0))})
	return out
}

type overlay struct {
	y, x int
	s    string
}

// reference lists every builtin and all markup, filtered by q.
func (e *Editor) reference(q string) { e.referenceAt(q, nil) }

// referenceAt opens the reference with sel selected.
func (e *Editor) referenceAt(q string, sel *tyDoc) {
	p := &picker{mode: 'r', title: "Typst reference", q: []rune(q), stale: true, selDoc: sel}
	if e.lang == 'm' {
		p.title = "Markdown reference — " + e.mdName
	}
	order := func(d *tyDoc) int { return strings.IndexByte("MHkcfTKmse", d.kind) }
	docs := slices.Clone(e.refDocs())
	slices.SortStableFunc(docs, func(a, b *tyDoc) int { return order(a) - order(b) })
	for _, d := range docs {
		it := newItem(d.name + "  " + d.also)
		it.base, it.doc, it.cut = 0, d, utf8.RuneCountInString(d.name)
		switch d.kind { // people asking in words mostly mean markup, then recipes
		case 'M':
			it.rank = 40
		case 'H':
			it.rank = 30
		}
		it.note = d.sig
		if d.kind == 's' || d.kind == 'e' {
			it.note = d.sig + "  " + d.doc
		}
		if strings.HasPrefix(d.sig, d.name+"(") {
			it.note = strings.TrimPrefix(d.sig, d.name)
		}
		p.items = append(p.items, it)
	}
	e.closePick()
	e.pick = p
}
