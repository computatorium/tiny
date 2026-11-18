package main

import (
	"strconv"
	"strings"
)

// kind|name|signature|snippet|doc|search words|example, as tyTable; T is a type
const tyMore = `T|none|none||The absence of a value: what a block with no result gives. In markup it shows nothing|null nil nothing empty|#let x = none\n#if x == none [nothing here]
T|auto|auto||A value that says choose for me: the smart default of many parameters|automatic default|#set page(margin: auto)\n#image("a.png", width: auto)
T|bool|true · false||A truth value. Combine with and, or, not; comparisons give one|boolean true false logic|#let ok = 1 < 2 and not false\n#if ok [yes]
T|int|42 · 0xff · 0o17 · 0b101||A whole number of 64 bits. int(…) converts; dividing two gives a float|integer number whole|#(7 + 3 * 2)\n#int("42")\n#calc.rem(7, 2)
T|float|3.14 · 1e-3||A floating-point number. float(…) converts; float.inf and float.nan are its edges|decimal real number|#(1 / 3)\n#float("1e3")\n#calc.round(3.14159, digits: 2)
T|str|"text"||A string of characters. Join with +, repeat with *, test with in. Escapes: \\n \\t \\" \\\\ \\u{2014}|string text characters|#let s = "Hello"\n#(s + ", world")\n#s.len() #s.slice(0, 2) #("ell" in s)
T|content|[*markup*]||Document content: what markup and every element function give. Join with +; show rules transform it|markup block body|#let c = [Some *bold* text]\n#c\n#c.func()
T|array|(1, 2, 3) · (1,) · ()||An ordered list of values of any types. Index with .at(i), join with +, spread with ..|list sequence tuple|#let a = (1, 2, 3)\n#a.at(0) #a.len() #a.map(x => x * 2)\n#(..a, 4)
T|dictionary|(a: 1, b: 2) · (:)||A map from string keys to values. Read with .key or .at("key"); assigning to a key inserts it|dict map object record key value|#let d = (name: "Ann", age: 31)\n#d.name #d.at("age")\n#d.keys() #d.pairs()
T|function|let f(x) = … · (x, y) => x + y||A function: named with let, or anonymous with =>. Named parameters have defaults; ..args takes the rest|closure lambda arrow callable|#let add(a, b: 1) = a + b\n#add(2) #add(2, b: 5)\n#(1, 2, 3).map(x => x * x)
T|arguments|..args||The arguments a function was called with, when it takes ..args: .pos() the positional ones, .named() the named|variadic rest spread sink|#let count(..args) = args.pos().len()\n#count(1, 2, 3)
T|module|import "lib.typ"||A file or package brought in with import: its definitions are its fields. dictionary(module) lists them|namespace import file package|#import calc\n#calc.pi\n#dictionary(sys).keys()
T|length|12pt · 2.5cm · 10mm · 1in · 1.5em||A length: absolute (pt, mm, cm, in) or relative to the font size (em). Add them, scale them by numbers|size distance unit pt cm mm em inch|#set text(size: 11pt)\n#h(1.5em)\n#(2cm + 5mm) #(10pt * 2) #1in.pt()
T|angle|90deg · 1.57rad||An angle, in degrees or radians|degrees radians rotation|#rotate(45deg)[tilted]\n#calc.sin(90deg) #1rad.deg()
T|ratio|50%||A proportion of a whole: of the width there is, of the font size, of a colour|percent percentage|#rect(width: 50%)\n#scale(120%)[bigger]\n#(50% + 25%)
T|relative|50% + 10pt||A ratio and a length added together: half the width and 10pt more|relative length sum|#rect(width: 100% - 2cm)\n#(50% + 1em).ratio
T|fraction|1fr · 2fr||A share of the space left over: columns of 1fr and 2fr split it one to two|fr flexible remaining space fill|#grid(columns: (1fr, 2fr), [a], [b])\nleft #h(1fr) right
T|alignment|left · center · right · top · horizon · bottom · start · end||Where content goes. Add a horizontal and a vertical one: center + horizon. start and end follow the text direction|align position placement|#align(right + bottom)[corner]\n#align(center + horizon)[middle]
T|direction|ltr · rtl · ttb · btt||A direction to lay things out in|left to right text direction stack|#stack(dir: ltr, [a], [b])\n#set text(dir: rtl)
T|color|red · rgb("#3366cc") · luma(50%)||A colour: a named one, or made with rgb, luma, cmyk, oklab, oklch, color.hsl, color.hsv. Methods adjust it|colour paint fill hex|#text(fill: blue.lighten(30%))[soft blue]\n#rect(fill: rgb("#ff8800").transparentize(50%))
T|gradient|gradient.linear(red, blue)||A blend of colours for fills and strokes: gradient.linear, gradient.radial or gradient.conic|fade ramp blend|#rect(width: 100%, fill: gradient.linear(red, blue))
T|location|here() · locate(<label>)||A place in the document, known inside context: .page(), .position(), .page-numbering()|position page where introspection|#context here().page()\n= Intro <intro>\n#context locate(<intro>).position()
T|path|path("file.txt")||A file path, resolved against the file it is written in; functions that read files take one, or a string|file filename location|#read(path("data.txt"))
f|target|target()|target()|What the document is being made into: "paged" for PDF and images, "html" for HTML (needs context)|export html pdf output format|#context if target() == "html" [for the web] else [for paper]
f|divider|divider()|divider()|A break between sections, as a rule across the column|hr rule separator thematic break line|Above\n#divider()\nBelow
f|footnote.entry|footnote.entry(note, separator: line(…), clearance: 1em, gap: 0.5em, indent: 1em)||How a footnote is set at the foot of the page; set or show it to style them all|footnote style separator|#set footnote.entry(separator: line(length: 100%), gap: 0.8em)\nText.#footnote[A note.]
f|par.line|par.line(numbering: none, number-align: auto, number-margin: start, number-clearance: auto)||The lines of paragraphs: set par.line(numbering: "1") numbers them in the margin|line numbers numbering margin|#set par.line(numbering: "1")\n#lorem(40)
f|raw.line|raw.line(number, count, text, body)||One line of a code block; a show rule on it styles each line, as for line numbers|code line number listing|#show raw.line: it => [#text(gray)[#it.number] #it.body]
f|pdf.attach|pdf.attach(path, relationship: none, mime-type: none, description: none)|pdf.attach("‸")|Attach a file to the PDF|embed attachment file|#pdf.attach("data.csv", description: "the raw data")
f|pdf.artifact|pdf.artifact(kind: "other")[body]||Mark content as decoration (a header, a page number) that screen readers pass over|accessibility tagged decoration|#pdf.artifact(kind: "page")[❧]
f|json.encode|json.encode(value, pretty: true)||A value as JSON text|serialize write data|#json.encode((a: 1, b: (2, 3)))
f|yaml.encode|yaml.encode(value)||A value as YAML text|serialize write data|#yaml.encode((a: 1, b: (2, 3)))
f|toml.encode|toml.encode(value, pretty: true)||A dictionary as TOML text|serialize write data|#toml.encode((a: 1, b: "two"))
f|cbor.encode|cbor.encode(value)||A value as CBOR bytes|serialize binary data|#cbor.encode((a: 1)).len()
f|str.from-unicode|str.from-unicode(value)||The character with a code point|char code unicode|#str.from-unicode(8212)
f|str.to-unicode|str.to-unicode(character)||The code point of a character|char code unicode ord|#str.to-unicode("a") #"—".to-unicode()
f|int.from-bytes|int.from-bytes(bytes, endian: "little", signed: true)||An integer from its bytes|binary decode|#int.from-bytes(bytes((1, 0)))
f|float.from-bytes|float.from-bytes(bytes, endian: "little")||A float from its bytes|binary decode|#float.from-bytes(1.5.to-bytes())
f|array.range|array.range(end) · array.range(start, end, step: 1)||The same as range: whole numbers from start up to, not including, end|numbers sequence|#array.range(3)
f|color.linear-rgb|color.linear-rgb(red, green, blue, alpha)||A colour in linear RGB|color colour space|#rect(fill: color.linear-rgb(10%, 60%, 90%))
f|color.map|color.map.viridis|color.map.‸|Ready-made colour scales for gradients: turbo, cividis, rainbow, spectral, viridis, inferno, magma, plasma, rocket, mako, coolwarm, vlag, icefire, flare, crest|colormap palette heatmap scale|#rect(width: 100%, fill: gradient.linear(..color.map.viridis))
f|plugin.transition|plugin.transition(func, ..arguments)||Call a plugin function that changes the plugin's memory: gives the plugin as it then is|wasm state|#let p = plugin("counter.wasm")
f|direction.from|direction.from(side)||The direction that starts at a side: direction.from(left) is ltr|side start|#direction.from(top)
f|direction.to|direction.to(side)||The direction that ends at a side: direction.to(left) is rtl|side end|#direction.to(right)
f|calc.sinh|calc.sinh(value)||Hyperbolic sine|hyperbolic|#calc.sinh(1)
f|calc.cosh|calc.cosh(value)||Hyperbolic cosine|hyperbolic|#calc.cosh(1)
f|calc.tanh|calc.tanh(value)||Hyperbolic tangent|hyperbolic|#calc.tanh(1)
f|calc.asinh|calc.asinh(value)||Inverse hyperbolic sine|hyperbolic inverse|#calc.asinh(1)
f|calc.acosh|calc.acosh(value)||Inverse hyperbolic cosine|hyperbolic inverse|#calc.acosh(2)
f|calc.atanh|calc.atanh(value)||Inverse hyperbolic tangent|hyperbolic inverse|#calc.atanh(0.5)
f|calc.erf|calc.erf(value)||The error function, of statistics|gauss normal distribution|#calc.erf(0.5)
f|calc.inf|calc.inf|calc.inf|Infinity, as a float|infinite|#(1 < calc.inf)
f|calc.tau|calc.tau|calc.tau|The number τ: 2π, a full turn in radians|constant tau|#calc.tau
f|calc.e|calc.e|calc.e|Euler's number e|constant euler|#calc.e
m|underparen|underparen(body, annotation)||A parenthesis lying under, with an optional note|bracket annotation|underparen(1 + 2, "sum")
m|overparen|overparen(body, annotation)||A parenthesis lying over, with an optional note|bracket annotation|overparen(1 + 2, "sum")
m|undershell|undershell(body, annotation)||A tortoise-shell bracket under, with an optional note|bracket annotation|undershell(1 + 2, "sum")
m|overshell|overshell(body, annotation)||A tortoise-shell bracket over, with an optional note|bracket annotation|overshell(1 + 2, "sum")
H|Set rule|set element(parameter: value)|#set ‸|A set rule gives an element's parameters new defaults, from here to the end of the block or file|style default configure|#set text(size: 12pt)\n#set heading(numbering: "1.")\n#[#set text(fill: red); only in here]
H|Show rule|show selector: transformation|#show ‸: |A show rule changes every element a selector matches: with a set rule, with a function of the element, or with other content|transform restyle replace|#show heading: set text(navy)\n#show "typy": [*typy*]\n#show heading.where(level: 1): it => align(center, it)
H|Show everything|show: function|#show: ‸|show with no selector hands the rest of the document to a function. It is how templates are applied|template wrap document|#show: doc => columns(2, doc)\n#lorem(40)
H|Context|context expression|#context ‸|context lets an expression know where it is: its page, the counters and state there, the styles in effect|introspection location here counter|#context counter(page).get()\n#context text.size\n#context here().page()
H|Let binding|let name = value · let f(x) = …|#let ‸ = |Name a value, or define a function|variable define function binding|#let title = [My report]\n#let double(x) = 2 * x\n#double(4) #title
H|Destructuring|let (a, b) = array · let (key: a) = dictionary|#let (‸) = |Take an array or dictionary apart into names: .. takes the rest, _ passes one over|unpack pattern spread|#let (first, ..rest) = (1, 2, 3)\n#let (name: n, age: _) = (name: "Ann", age: 3)\n#for (k, v) in (a: 1) [#k is #v]
H|Closure|(x, y) => expression|(‸) => |A function without a name; it remembers the names around it|lambda arrow function anonymous|#let twice(f) = x => f(f(x))\n#twice(x => x + 3)(1)\n#(1, 2, 3).map(x => x + 1)
H|Code block|#{ … }|#{\n  ‸\n}|Several statements in braces; the values they give are joined. Markup inside code goes in [ ]|statements braces block|#{\n  let x = 2\n  [x squared is #(x * x)]\n}
H|Content block|#[ … ] · f[…]|#[‸]|Markup in square brackets is a value of type content: pass it to functions, keep it in a variable, scope rules in it|brackets body trailing argument|#let note = [Mind the *gap*.]\n#rect[#note]\n#[#set text(red); just this]
H|Conditional|if condition { … } else if … { … } else { … }|#if ‸ {}|Choose by a condition; as an expression it gives its branch's value|if else branch|#let n = 3\n#if n > 2 [big] else [small]\n#let size = if n > 2 { 12pt } else { 10pt }
H|For loop|for x in collection { … }|#for ‸ in  {}|Repeat for each item of an array, pair of a dictionary or character of a string; break and continue work|iterate loop each|#for i in range(3) [Item #i. ]\n#for (key, value) in (a: 1, b: 2) [#key is #value. ]
H|While loop|while condition { … }|#while ‸ {}|Repeat while a condition holds|loop until|#let i = 0\n#while i < 3 { i += 1; [#i ] }
H|Operators|+ - * / == != < > <= >= and or not in += -= *= /= ..||Arithmetic, comparison, logic, membership (in, not in), assignment, and .. to spread an array or arguments|math arithmetic comparison logic precedence|#(1 + 2 * 3) #(7 / 2) #(1 == 1.0)\n#("a" in "cat") #(3 not in (1, 2))\n#{ let x = 1; x += 2; x }
H|Fields and methods|value.field · value.method()||A dot reads a dictionary's value, an element's parameter or a module's definition, and calls a value's methods|dot member property access|#let d = (a: 1)\n#d.a #"abc".len()\n#show heading: it => emph(it.body)
H|Import|import "file.typ": a, b · import "@preview/name:1.0.0"|#import "‸": |Bring in names from a file or a package: all with *, some by name, renamed with as|module package library preview universe|#import calc: pi, sin\n#sin(pi / 2)
H|Include|include "file.typ"|#include "‸"|Put another file's content here: chapters in files of their own|chapter split file|#include "chapters/intro.typ"
H|Template|show: template.with(…)|#show: ‸.with()|A template is a function that takes the document and gives it back laid out; a show-everything rule applies it|layout document class style|#let article(title: none, doc) = {\n  align(center, text(17pt, title))\n  doc\n}\n#show: article.with(title: [On things])\nThe text.
H|Label and reference|= Heading <name> … @name|<‸>|Put <name> after anything to label it; @name refers to it, with the right word and number|cross-reference link figure equation section|#set heading(numbering: "1.")\n= Method <method>\nAs @method shows …
H|Cite sources|@key · #bibliography("refs.bib")|#bibliography("‸")|Cite with @key; the bibliography lists what was cited, in the style you name|references citations bibtex hayagriva sources|@knuth1984 says so.\n#bibliography("refs.bib", style: "apa")
H|Page setup|set page(paper: …, margin: …, numbering: …)|#set page(‸)|Paper, margins, page numbers, header and footer, columns|a4 letter margins landscape header footer|#set page(paper: "a5", margin: (x: 2cm, y: 2.5cm), numbering: "1 / 1")\n#set page(header: align(right)[Draft])\nText.
H|Table of contents|outline()|#outline()‸|A table of contents from the headings; depth limits the levels|toc contents index outline|#outline(title: [Contents], depth: 2)\n= One\n== Two
H|Figure with caption|figure(…, caption: […]) <label>|#figure(\n  ‸,\n  caption: [],\n)|A numbered figure with a caption; label it and refer to it with @label|image caption number float|#figure(rect(width: 3cm), caption: [A box]) <box>\nSee @box.
H|Build a table|table(columns: …, […], […])|#table(\n  columns: ‸,\n  [], [],\n)|Cells fill the table row by row; table.header repeats on each page; stroke, fill and align style it|grid rows columns cells header|#table(\n  columns: (auto, 1fr),\n  table.header[*Name*][*Role*],\n  [Ann], [Editor],\n)
H|Maths basics|$x^2$ inline · $ x^2 $ on its own line||Single letters are variables, longer words are functions and symbols, "text" in quotes is upright; _ and ^ attach, / makes a fraction|math equation formula|$a^2 + b^2 = c^2$\n$ sum_(i=1)^n i = (n(n+1))/2 $\n$ "area" = pi r^2 $
H|Maths over several lines|\\ breaks the line · & aligns||In an equation on its own, a backslash starts a new line and & marks where the lines align|align equations multiline|$ x &= 2 + 3 \\\n    &= 5 $
H|Maths shorthands|-> => != <= >= ... |-> <->||Arrows and relations typed in ASCII become their symbols|arrow shorthand symbols ascii|$ x -> y, a => b, a != b, a <= b, f: A |-> B $
H|Code inside maths|#name · #f(x)||A # in maths brings in a value from code; so do names of several letters you have defined|variable hash code in math|#let rate = 0.05\n$ r = #rate $
H|Numbering patterns|"1." · "1.1" · "(a)" · "I" · "一"||Counting symbols are 1 a A i I α and more; other characters are kept; the last part repeats for deeper levels|numbering format counter|#set heading(numbering: "1.a.")\n#set enum(numbering: "(i)")\n= One\n+ first
H|Counters and state|counter(heading) · state("key", initial)||Counters count elements, state holds any value; both are read inside context and changed with .step() or .update()|count numbering global variable|#let n = counter("example")\n#n.step()\nExample #context n.display()
H|Units|pt mm cm in em fr % deg rad||pt, mm, cm and in are lengths; em is the font size; fr shares what space is left; % is a ratio; deg and rad are angles|length measure size|#h(1em) #v(12pt) #rect(width: 50%, height: 1cm)\n#grid(columns: (1fr, 2fr))[a][b]
H|Code in markup|#expression|#‸|A # starts code inside markup: a name, a call, a block. It ends where the expression does, or at a ;|hash code embed scripting|#let x = 5\nThe value is #x; and twice that is #(2 * x).`

// the constants of the standard library: name, type, value
const tyConsts = `black color luma(0%)
gray color luma(66.67%)
silver color luma(86.67%)
white color luma(100%)
navy color rgb("#001f3f")
blue color rgb("#0074d9")
aqua color rgb("#7fdbff")
teal color rgb("#39cccc")
eastern color rgb("#239dad")
purple color rgb("#b10dc9")
fuchsia color rgb("#f012be")
maroon color rgb("#85144b")
red color rgb("#ff4136")
orange color rgb("#ff851b")
yellow color rgb("#ffdc00")
olive color rgb("#3d9970")
green color rgb("#2ecc40")
lime color rgb("#01ff70")
ltr direction ltr
rtl direction rtl
ttb direction ttb
btt direction btt
start alignment start
left alignment left
center alignment center
right alignment right
end alignment end
top alignment top
horizon alignment horizon
bottom alignment bottom`

// words maths sets upright as operators; a * says limits go under them
const tyMathOps = "arccos arcsin arctan arg cos cosh cot coth csc csch ctg deg det* dim exp gcd* lcm* hom id im inf* ker lg lim* liminf* limsup* ln log max* min* mod Pr* sec sech sin sinc sinh sup* tan tanh tg tr"

// what a symbol can also be typed as, in maths
var tyShorthand = map[string]string{"→": "->", "←": "<-", "⇒": "=>", "↔": "<->", "⇔": "<=>", "↦": "|->", "≠": "!=", "≤": "<=", "≥": ">=", "…": "...",
	"≪": "<<", "≫": ">>", "⟶": "-->", "⟹": "==>", "⟵": "<--", "⟸": "<==", "⟷": "<-->", "⟺": "<==>", "↠": "->>", "↣": ">->", "↞": "<<-", "↢": "<-<",
	"⇝": "~>", "⟿": "~~>", "⇜": "<~", "⬳": "<~~", "⋘": "<<<", "⋙": ">>>", "≔": ":=", "⩴": "::=", "≕": "=:", "⟦": "[|", "⟧": "|]", "‖": "||", "∗": "*", "−": "-", "′": "'"}

// moreDocs are the reference entries made from the tables here.
func moreDocs() []*tyDoc {
	var out []*tyDoc
	for _, ln := range strings.Split(tyConsts, "\n") {
		f := strings.Fields(ln)
		out = append(out, &tyDoc{kind: 'K', name: f[0], sig: f[0], ins: f[0], doc: map[string]string{"color": "the colour " + f[2],
			"alignment": "an alignment", "direction": "a direction"}[f[1]], also: f[1] + " constant"})
	}
	for _, w := range strings.Fields(tyMathOps) {
		doc := "the operator, set upright with the space an operator takes"
		if strings.HasSuffix(w, "*") {
			w, doc = w[:len(w)-1], doc+"; on its own line, limits go under it"
		}
		out = append(out, &tyDoc{kind: 'm', name: w, sig: w, ins: w, doc: w + ": " + doc, also: "operator function"})
	}
	for _, s := range [][2]string{{"thin", "a sixth of an em"}, {"med", "two ninths of an em"}, {"thick", "five eighteenths of an em"}, {"quad", "one em"}, {"wide", "two ems"}} {
		out = append(out, &tyDoc{kind: 'm', name: s[0], sig: s[0], ins: s[0], doc: "a space in maths: " + s[1], also: "space gap spacing"})
	}
	out = append(out, &tyDoc{kind: 'm', name: "dif", sig: "dif", ins: "dif", doc: "the d of a differential, upright with a thin space before it", also: "differential dx", ex: "integral f(x) dif x"},
		&tyDoc{kind: 'm', name: "Dif", sig: "Dif", ins: "Dif", doc: "the D of a differential operator", also: "differential", ex: "Dif f"})
	for kind, data := range map[byte]string{'s': symData, 'e': emojiData} {
		for _, ln := range strings.Split(data, "\n") {
			f := strings.Fields(ln)
			for i := 0; i+1 < len(f); i += 2 {
				name, g := f[0], f[i+1]
				if i > 0 {
					name += "." + f[i]
				}
				if strings.Contains(g, `\`) {
					g, _ = strconv.Unquote(`"` + g + `"`)
				}
				d := &tyDoc{kind: kind, name: name, sig: g, ins: name, doc: "symbol"}
				if kind == 'e' {
					d.name, d.ins, d.doc = "emoji."+name, "emoji."+name, "emoji"
				} else if sh := tyShorthand[g]; sh != "" {
					d.doc = "symbol; in maths also typed " + sh
				}
				out = append(out, d)
			}
		}
	}
	return out
}

// every symbol of sym, each with its variants: name glyph variant glyph …
const symData = `AA 𝔸
Alpha Α
BB 𝔹
Beta Β
CC ℂ
Chi Χ
DD 𝔻
Delta Δ
Digamma Ϝ
EE 𝔼
Epsilon Ε
Eta Η
FF 𝔽
GG 𝔾
Gamma Γ
HH ℍ
II 𝕀
Im ℑ
Iota Ι
JJ 𝕁
KK 𝕂
Kappa Κ
LL 𝕃
Lambda Λ
MM 𝕄
Mu Μ
NN ℕ
Nu Ν
OO 𝕆
Omega Ω inv ℧
Omicron Ο
PP ℙ
Phi Φ
Pi Π
Psi Ψ
QQ ℚ
RR ℝ
Re ℜ
Rho Ρ
SS 𝕊
Sha Ш
Sigma Σ
TT 𝕋
Tau Τ
Theta Θ alt ϴ
UU 𝕌
Upsilon Υ
VV 𝕍
WW 𝕎
XX 𝕏
Xi Ξ
YY 𝕐
ZZ ℤ
Zeta Ζ
acute ´ double ˝
afghani ؋
aleph א
alpha α
amp & inv ⅋
and ∧ big ⋀ curly ⋏ dot ⟑ double ⩓
angle ∠ acute ⦟ arc ∡ arc.rev ⦛ azimuth ⍼ obtuse ⦦ rev ⦣ right ∟ right.rev ⯾ right.arc ⊾ right.dot ⦝ right.square ⦜ s ⦞ spatial ⟀ spheric ∢ spheric.rev ⦠ spheric.t ⦡
angstrom Å
angzarr ⍼
approx ≈ eq ≊ not ≉ hat ⩯
arrow → r → r.long.bar ⟼ r.bar ↦ r.curve ⤷ r.turn ⮎ r.dashed ⇢ r.dotted ⤑ r.double ⇒ r.double.bar ⤇ r.double.long ⟹ r.double.long.bar ⟾ r.double.not ⇏ r.double.struck ⤃ r.filled ➡ r.hook ↪ r.long ⟶ r.long.squiggly ⟿ r.loop ↬ r.not ↛ r.quad ⭆ r.squiggly ⇝ r.stop ⇥ r.stroked ⇨ r.struck ⇸ r.dstruck ⇻ r.tail ↣ r.tail.struck ⤔ r.tail.dstruck ⤕ r.tilde ⥲ r.triple ⇛ r.twohead ↠ r.twohead.bar ⤅ r.twohead.struck ⤀ r.twohead.dstruck ⤁ r.twohead.tail ⤖ r.twohead.tail.struck ⤗ r.twohead.tail.dstruck ⤘ r.open ⇾ r.wave ↝ l ← l.bar ↤ l.curve ⤶ l.turn ⮌ l.dashed ⇠ l.dotted ⬸ l.double ⇐ l.double.bar ⤆ l.double.long ⟸ l.double.long.bar ⟽ l.double.not ⇍ l.double.struck ⤂ l.filled ⬅ l.hook ↩ l.long ⟵ l.long.bar ⟻ l.long.squiggly ⬳ l.loop ↫ l.not ↚ l.quad ⭅ l.squiggly ⇜ l.stop ⇤ l.stroked ⇦ l.struck ⇷ l.dstruck ⇺ l.tail ↢ l.tail.struck ⬹ l.tail.dstruck ⬺ l.tilde ⭉ l.triple ⇚ l.twohead ↞ l.twohead.bar ⬶ l.twohead.struck ⬴ l.twohead.dstruck ⬵ l.twohead.tail ⬻ l.twohead.tail.struck ⬼ l.twohead.tail.dstruck ⬽ l.open ⇽ l.wave ↜ t ↑ t.bar ↥ t.curve ⤴ t.turn ⮍ t.dashed ⇡ t.double ⇑ t.filled ⬆ t.quad ⟰ t.stop ⤒ t.stroked ⇧ t.struck ⤉ t.dstruck ⇞ t.triple ⤊ t.twohead ↟ b ↓ b.bar ↧ b.curve ⤵ b.turn ⮏ b.dashed ⇣ b.double ⇓ b.filled ⬇ b.quad ⟱ b.stop ⤓ b.stroked ⇩ b.struck ⤈ b.dstruck ⇟ b.triple ⤋ b.twohead ↡ l.r ↔ l.r.double ⇔ l.r.double.long ⟺ l.r.double.not ⇎ l.r.double.struck ⤄ l.r.filled ⬌ l.r.long ⟷ l.r.not ↮ l.r.stroked ⬄ l.r.struck ⇹ l.r.dstruck ⇼ l.r.open ⇿ l.r.wave ↭ t.b ↕ t.b.double ⇕ t.b.filled ⬍ t.b.stroked ⇳ tr ↗ tr.bar 🢹 tr.double ⇗ tr.filled ⬈ tr.hook ⤤ tr.stroked ⬀ br ↘ br.bar 🢺 br.double ⇘ br.filled ⬊ br.hook ⤥ br.stroked ⬂ tl ↖ tl.bar 🢸 tl.double ⇖ tl.filled ⬉ tl.hook ⤣ tl.stroked ⬁ bl ↙ bl.bar 🢻 bl.double ⇙ bl.filled ⬋ bl.hook ⤦ bl.stroked ⬃ tl.br ⤡ tr.bl ⤢ ccw ↺ ccw.half ↶ cw ↻ cw.half ↷ zigzag ↯
arrowhead ⌃ t ⌃ b ⌄
arrows ⇉ rr ⇉ ll ⇇ tt ⇈ bb ⇊ lr ⇆ lr.stop ↹ rl ⇄ rl.long \U0001f8d0 tb ⇅ bt ⇵ rrr ⇶ lll ⬱
ast ∗ op ∗ op.o ⊛ basic * low ⁎ double ⁑ triple ⁂ square ⧆
asymp ≍ not ≭
at @
backslash \u005c o ⦸ not ⧷
bag ⟅ l ⟅ r ⟆
baht ฿
ballot ☐ cross ☒ check ☑ check.heavy 🗹
bar | v | v.double ‖ v.triple ⦀ v.broken ¦ v.o ⦶ h ―
because ∵
beta β alt ϐ
beth ב
bitcoin ₿
bot ⊥
bowtie ⋈ stroked ⋈ stroked.big ⨝ stroked.big.l ⟕ stroked.big.r ⟖ stroked.big.l.r ⟗ filled ⧓ filled.l ⧑ filled.r ⧒
brace { l { l.stroked ⦃ r } r.stroked ⦄ t ⏞ b ⏟
bracket [ l [ l.tick.t ⦍ l.tick.b ⦏ l.stroked ⟦ r ] r.tick.t ⦐ r.tick.b ⦎ r.stroked ⟧ t ⎴ b ⎵
breve ˘
bullet • op ∙ o ⦿ stroked ◦ stroked.o ⦾ hole ◘ hyph ⁃ tri ‣ l ⁌ r ⁍
caret ‸
caron ˇ
cc 🅭 by 🅯 nc 🄏 nd ⊜ public 🅮 sa 🄎 zero 🄍
cedi ₵
ceil ⌈ l ⌈ r ⌉
cent ¢
checkmark ✓ light 🗸 heavy ✔
chevron ⟨ l ⟨ l.curly ⧼ l.dot ⦑ l.closed ⦉ l.double ⟪ r ⟩ r.curly ⧽ r.dot ⦒ r.closed ⦊ r.double ⟫
chi χ
circle ○ stroked ○ stroked.tiny ∘ stroked.small ⚬ stroked.big ◯ filled ● filled.tiny ⦁ filled.small ∙ filled.big ⬤ dotted ◌
co ℅
colon : currency ₡ double ∷ tri ⁝ tri.op ⫶ eq ≔ double.eq ⩴
comma , inv ⸲ rev ⹁
complement ∁
compose ∘ o ⊚
convolve ∗ o ⊛
copyleft 🄯
copyright © sound ℗
corner ⌜ l.t ⌜ l.b ⌞ r.t ⌝ r.b ⌟
crossmark ✗ heavy ✘
currency ¤
dagger † double ‡ triple ⹋ l ⸶ r ⸷ inv ⸸
daleth ד
dash – en – em — em.two ⸺ em.three ⸻ fig ‒ colon ∹ o ⊝ wave 〜 wave.double 〰
degree °
delta δ
diaer ¨
diameter ⌀
diamond ◇ stroked ◇ stroked.small ⋄ stroked.medium ⬦ stroked.dot ⟐ filled ◆ filled.medium ⬥ filled.small ⬩
die ⚅ six ⚅ five ⚄ four ⚃ three ⚂ two ⚁ one ⚀
digamma ϝ
div ÷ o ⨸ slanted.o ⦼
divides ∣ not ∤ not.rev ⫮ struck ⟊
dollar $
dong ₫
dorome ߾
dot ⋅ op ⋅ basic . c · o ⊙ o.big ⨀ square ⊡ double ¨ triple \u20db quad \u20dc
dotless ı i ı j ȷ
dots ⋯ h.c ⋯ h … v ⋮ down ⋱ up ⋰
dram ֏
earth 🜨 alt ♁
ell ℓ
ellipse ⬭ stroked.h ⬭ stroked.v ⬯ filled.h ⬬ filled.v ⬮
emptyset ∅ zero ∅\ufe00 arrow.r ⦳ arrow.l ⦴ bar ⦱ circle ⦲ rev ⦰
epsilon ε alt ϵ alt.rev ϶
eq = ast ⩮ star ≛ o ⊜ colon ≕ dot ≐ dots ≑ dots.down ≒ dots.up ≓ def ≝ delta ≜ equi ≚ est ≙ gt ⋝ lt ⋜ m ≞ not ≠ prec ⋞ quest ≟ succ ⋟ triple ≡ triple.not ≢ quad ≣
equiv ≡ not ≢
errorbar ⧮ square.stroked ⧮ square.filled ⧯ diamond.stroked ⧰ diamond.filled ⧱ circle.stroked ⧲ circle.filled ⧳
eta η
euro €
excl ! double ‼ inv ¡ quest ⁉
exists ∃ not ∄
fence ⧘ l ⧘ l.double ⧚ r ⧙ r.double ⧛ dotted ⦙
flat ♭ t 𝄬 b 𝄭 double 𝄫 quarter 𝄳
floor ⌊ l ⌊ r ⌋
floral ❦ l ☙ r ❧
forall ∀
forces ⊩ not ⊮
frown ⌢
gamma γ
gimel ג
gradient ∇
grave \u0060
gt > o ⧁ dot ⋗ quest ⩼ approx ⪆ arc ⪧ arc.eq ⪩ closed ⊳ closed.eq ⊵ closed.eq.not ⋭ closed.not ⋫ double ≫ double.nested ⪢ eq ≥ eq.slant ⩾ eq.lt ⋛ eq.not ≱ equiv ≧ lt ≷ lt.not ≹ neq ⪈ napprox ⪊ nequiv ≩ not ≯ ntilde ⋧ tilde ≳ tilde.not ≵ triple ⋙ triple.nested ⫸
guarani ₲
harpoon ⇀ rt ⇀ rt.bar ⥛ rt.stop ⥓ rb ⇁ rb.bar ⥟ rb.stop ⥗ lt ↼ lt.bar ⥚ lt.stop ⥒ lb ↽ lb.bar ⥞ lb.stop ⥖ tl ↿ tl.bar ⥠ tl.stop ⥘ tr ↾ tr.bar ⥜ tr.stop ⥔ bl ⇃ bl.bar ⥡ bl.stop ⥙ br ⇂ br.bar ⥝ br.stop ⥕ lt.rt ⥎ lb.rb ⥐ lb.rt ⥋ lt.rb ⥊ tl.bl ⥑ tr.br ⥏ tl.br ⥍ tr.bl ⥌
harpoons ⥤ rtrb ⥤ blbr ⥥ bltr ⥯ lbrb ⥧ ltlb ⥢ ltrb ⇋ ltrt ⥦ rblb ⥩ rtlb ⇌ rtlt ⥨ tlbr ⥮ tltr ⥣
hash #
hat ^
hexa ⬡ stroked ⬡ filled ⬢
hourglass ⧖ stroked ⧖ filled ⧗
hryvnia ₴
hyph ‐ minus - nobreak ‑ point ‧ soft \u00ad
image ⊷
in ∈ not ∉ rev ∋ rev.not ∌ rev.small ∍ small ∊
infinity ∞ bar ⧞ incomplete ⧜ tie ⧝
integral ∫ arrow.hook ⨗ ccw ⨑ cont ∮ cont.ccw ∳ cont.cw ∲ cw ∱ dash ⨍ dash.double ⨎ double ∬ quad ⨌ inter ⨙ slash ⨏ square ⨖ surf ∯ times ⨘ triple ∭ union ⨚ vol ∰
inter ∩ serif ∩\ufe00 and ⩄ big ⋂ dot ⩀ double ⋒ sq ⊓ sq.serif ⊓\ufe00 sq.big ⨅ sq.double ⩎
interleave ⫴ big ⫼ struck ⫵
interrobang ‽ inv ⸘
iota ι inv ℩
jupiter ♃
kappa κ alt ϰ
kip ₭
lambda λ
laplace ∆
lari ₾
lat ⪫ eq ⪭
lira ₺
lozenge ◊ stroked ◊ stroked.small ⬫ stroked.medium ⬨ filled ⧫ filled.small ⬪ filled.medium ⬧
lrm \u200e
lt < o ⧀ dot ⋖ quest ⩻ approx ⪅ arc ⪦ arc.eq ⪨ closed ⊲ closed.eq ⊴ closed.eq.not ⋬ closed.not ⋪ double ≪ double.nested ⪡ eq ≤ eq.slant ⩽ eq.gt ⋚ eq.not ≰ equiv ≦ gt ≶ gt.not ≸ neq ⪇ napprox ⪉ nequiv ≨ not ≮ ntilde ⋦ tilde ≲ tilde.not ≴ triple ⋘ triple.nested ⫷
macron ¯
maltese ✠
manat ₼
mapsfrom ↤ long ⟻
mapsto ↦ long ⟼
mars ♂
mercury ☿
minus − o ⊖ dot ∸ plus ∓ square ⊟ tilde ≂ triangle ⨺
miny ⧿
models ⊧
mu μ
multimap ⊸ double ⧟
mustache ⎰ l ⎰ r ⎱
nabla ∇
naira ₦
natural ♮ t 𝄮 b 𝄯
neptune ♆ alt ⯉
not ¬
note 🎜 up 🎜 down 🎝 whole 𝅝 half 𝅗𝅥 quarter 𝅘𝅥 quarter.alt ♩ eighth 𝅘𝅥𝅮 eighth.alt ♪ eighth.beamed ♫ sixteenth 𝅘𝅥𝅯 sixteenth.beamed ♬ grace 𝆕 grace.slash 𝆔
nothing ∅ zero ∅\ufe00 arrow.r ⦳ arrow.l ⦴ bar ⦱ circle ⦲ rev ⦰
nu ν
numero №
omega ω
omicron ο
oo ∞
or ∨ big ⋁ curly ⋎ dot ⟇ double ⩔
original ⊶
parallel ∥ struck ⫲ o ⦷ eq ⋕ equiv ⩨ not ∦ slanted.eq ⧣ slanted.eq.tilde ⧤ slanted.equiv ⧥ tilde ⫳
parallelogram ▱ stroked ▱ filled ▰
paren ( l ( l.flat ⟮ l.closed ⦇ l.stroked ⦅ r ) r.flat ⟯ r.closed ⦈ r.stroked ⦆ t ⏜ b ⏝
partial ∂
pataca $
pee ℘
penta ⬠ stroked ⬠ filled ⬟
percent %
permille ‰
permyriad ‱
perp ⟂ o ⦹
peso $ philippine ₱
phi φ alt ϕ
pi π alt ϖ
pilcrow ¶ rev ⁋
planck ħ
plus + o ⊕ o.l ⨭ o.r ⨮ o.arrow ⟴ o.big ⨁ dot ∔ double ⧺ minus ± square ⊞ triangle ⨹ triple ⧻ hat ⨣
pound £
power ⏻ standby ⏻ on ⏽ off ⭘ on.off ⏼ sleep ⏾
prec ≺ approx ⪷ curly.eq ≼ curly.eq.not ⋠ double ⪻ eq ⪯ equiv ⪳ napprox ⪹ neq ⪱ nequiv ⪵ not ⊀ ntilde ⋨ tilde ≾
prime ′ rev ‵ double ″ double.rev ‶ triple ‴ triple.rev ‷ quad ⁗
product ∏ co ∐
prop ∝
psi ψ
qed ∎
quest ? double ⁇ excl ⁈ inv ¿
quote \u0022 double \u0022 single ' l.double “ l.single ‘ r.double ” r.single ’ chevron.l.double « chevron.l.single ‹ chevron.r.double » chevron.r.single › high.double ‟ high.single ‛ low.double „ low.single ‚
ratio ∶
rect ▭ stroked.h ▭ stroked.v ▯ filled.h ▬ filled.v ▮
refmark ※
rest 𝄻 whole 𝄻 multiple 𝄺 multiple.measure 𝄩 half 𝄼 quarter 𝄽 eighth 𝄾 sixteenth 𝄿
rho ρ alt ϱ
riel ៛
riyal \u20c1
rlm \u200f
ruble ₽
rupee ₹ indian ₹ generic ₨ tamil ௹ wancho 𞋿
saturn ♄
section §
semi ; inv ⸵ rev ⁏
sha ш
sharp ♯ t 𝄰 b 𝄱 double 𝄪 quarter 𝄲
shekel ₪
shell ❲ l ❲ l.stroked ⟬ l.filled ⦗ r ❳ r.stroked ⟭ r.filled ⦘ t ⏠ b ⏡
sigma σ alt ς
slash / o ⊘ double ⫽ triple ⫻ big ⧸
smash ⨳
smile ⌣
smt ⪪ eq ⪬
som ⃀
space \u0020 nobreak \u00a0 nobreak.narrow \u202f en \u2002 quad \u2003 third \u2004 quarter \u2005 sixth \u2006 med \u205f fig \u2007 punct \u2008 thin \u2009 hair \u200a
spacebar ␣
square □ stroked □ stroked.tiny ▫ stroked.small ◽ stroked.medium ◻ stroked.big ⬜ stroked.dotted ⬚ stroked.rounded ▢ filled ■ filled.tiny ▪ filled.small ◾ filled.medium ◼ filled.big ⬛
star ⋆ op ⋆ stroked ☆ filled ★
subset ⊂ approx ⫉ closed ⫏ closed.eq ⫑ dot ⪽ double ⋐ eq ⊆ eq.dot ⫃ eq.not ⊈ eq.sq ⊑ eq.sq.not ⋢ equiv ⫅ neq ⊊ nequiv ⫋ not ⊄ plus ⪿ sq ⊏ sq.neq ⋤ tilde ⫇ times ⫁
succ ≻ approx ⪸ curly.eq ≽ curly.eq.not ⋡ double ⪼ eq ⪰ equiv ⪴ napprox ⪺ neq ⪲ nequiv ⪶ not ⊁ ntilde ⋩ tilde ≿
suit ♣ club.filled ♣ club.stroked ♧ diamond.filled ♦ diamond.stroked ♢ heart.filled ♥ heart.stroked ♡ spade.filled ♠ spade.stroked ♤
sum ∑ integral ⨋
sun ☉
supset ⊃ approx ⫊ closed ⫐ closed.eq ⫒ dot ⪾ double ⋑ eq ⊇ eq.dot ⫄ eq.not ⊉ eq.sq ⊒ eq.sq.not ⋣ equiv ⫆ neq ⊋ nequiv ⫌ not ⊅ plus ⫀ sq ⊐ sq.neq ⋥ tilde ⫈ times ⫂
tack ⊢ r ⊢ r.not ⊬ r.long ⟝ r.short ⊦ rr ⊨ rr.not ⊭ rrr ⫢ l ⊣ l.long ⟞ l.short ⫞ ll ⫤ t ⊥ t.big ⟘ tt ⫫ t.short ⫠ b ⊤ b.big ⟙ bb ⫪ b.short ⫟ l.r ⟛
taka ৳
taman ߿
tau τ
tenge ₸
therefore ∴
theta θ alt ϑ
tilde ∼ op ∼ basic ~ dot ⩪ eq ≃ eq.not ≄ eq.rev ⋍ equiv ≅ equiv.not ≇ nequiv ≆ not ≁ rev ∽ rev.equiv ≌ triple ≋
times × big ⨉ o ⊗ o.l ⨴ o.r ⨵ o.hat ⨶ o.big ⨂ div ⋇ three.l ⋋ three.r ⋌ l ⋉ r ⋊ square ⊠ triangle ⨻
tiny ⧾
togrog ₮
top ⊤
trademark ™ registered ® service ℠
triangle △ stroked.t △ stroked.b ▽ stroked.r ▷ stroked.l ◁ stroked.bl ◺ stroked.br ◿ stroked.tl ◸ stroked.tr ◹ stroked.small.t ▵ stroked.small.b ▿ stroked.small.r ▹ stroked.small.l ◃ stroked.rounded 🛆 stroked.nested ⟁ stroked.dot ◬ filled.t ▲ filled.b ▼ filled.r ▶ filled.l ◀ filled.bl ◣ filled.br ◢ filled.tl ◤ filled.tr ◥ filled.small.t ▴ filled.small.b ▾ filled.small.r ▸ filled.small.l ◂
underscore _
union ∪ serif ∪\ufe00 arrow ⊌ big ⋃ dot ⊍ dot.big ⨃ double ⋓ minus ⩁ or ⩅ plus ⊎ plus.big ⨄ sq ⊔ sq.serif ⊔\ufe00 sq.big ⨆ sq.double ⩏
upsilon υ
uranus ⛢ alt ♅
venus ♀
without ∖
wj \u2060
won ₩
wreath ≀
xi ξ
xor ⊕ big ⨁
yen ¥
yuan ¥
zero 0 slashed 0\ufe00
zeta ζ
zwj \u200d
zwnj \u200c
zws \u200b
control.ack ␆
control.bel ␇
control.bs ␈
control.can ␘
control.cr ␍
control.dc ␑ one ␑ two ␒ three ␓ four ␔
control.del ␡
control.dle ␐
control.em ␙
control.enq ␅
control.eot ␄
control.esc ␛
control.etb ␗
control.etx ␃
control.ff ␌
control.fs ␜
control.gs ␝
control.ht ␉
control.lf ␊
control.nak ␕
control.nl ␤
control.nul ␀
control.rs ␞
control.si ␏
control.so ␎
control.soh ␁
control.sp ␠
control.stx ␂
control.sub ␚
control.syn ␖
control.us ␟
control.vt ␋
gender.female ♀ double ⚢ male ⚤
gender.intersex ⚥
gender.male ♂ double ⚣ female ⚤ stroke ⚦ stroke.t ⚨ stroke.r ⚩
gender.neuter ⚲
gender.trans ⚧`

// every emoji of emoji, the same way
const emojiData = `ABCD 🔠
a 🅰\ufe0f
ab 🆎
abacus 🧮
abc 🔤
abcd 🔡
accordion 🪗
aesculapius ⚕\ufe0f
airplane ✈\ufe0f landing 🛬 small 🛩\ufe0f takeoff 🛫
alembic ⚗\ufe0f
alien 👽\ufe0f monster 👾
ambulance 🚑\ufe0f
amphora 🏺
anchor ⚓\ufe0f
anger 💢
ant 🐜
apple 🍏 green 🍏 red 🍎
arm 🦾 mech 🦾 muscle 💪 selfie 🤳
arrow ➡\ufe0f r.filled ➡\ufe0f r.hook ↪\ufe0f r.soon 🔜 l.filled ⬅\ufe0f l.hook ↩\ufe0f l.back 🔙 l.end 🔚 t.filled ⬆\ufe0f t.curve ⤴\ufe0f t.top 🔝 b.filled ⬇\ufe0f b.curve ⤵\ufe0f l.r ↔\ufe0f l.r.on 🔛 t.b ↕\ufe0f bl ↙\ufe0f br ↘\ufe0f tl ↖\ufe0f tr ↗\ufe0f
arrows 🔄 cycle 🔄
ast *\ufe0f box ✳\ufe0f
atm 🏧
atom ⚛\ufe0f
aubergine 🍆
avocado 🥑
axe 🪓
b 🅱\ufe0f
baby 👶 angel 👼 box 🚼\ufe0f
babybottle 🍼
backpack 🎒
bacon 🥓
badger 🦡
badminton 🏸
bagel 🥯
baggageclaim 🛄
baguette 🥖
balloon 🎈
ballot ☑\ufe0f check ☑\ufe0f
ballotbox 🗳\ufe0f
banana 🍌
banjo 🪕
bank 🏦
barberpole 💈
baseball ⚾\ufe0f
basecap 🧢
basket 🧺
basketball ⛹\ufe0f ball 🏀
bat 🦇
bathtub 🛀 foam 🛁
battery 🔋 low 🪫
beach 🏝\ufe0f palm 🏝\ufe0f umbrella 🏖\ufe0f
beads 📿
beans 🫘
bear 🐻
beaver 🦫
bed 🛏\ufe0f person 🛌
bee 🐝
beer 🍺 clink 🍻
beet 🫜
beetle 🪲 lady 🐞
bell 🔔 ding 🛎\ufe0f not 🔕
bento 🍱
bicyclist 🚴 mountain 🚵
bigfoot \U0001fac8
bike 🚲\ufe0f not 🚳
bikini 👙
billiards 🎱
bin 🗑\ufe0f
biohazard ☣\ufe0f
bird 🐦\ufe0f
bison 🦬
blood 🩸
blouse 👚
blowfish 🐡
blueberries 🫐
boar 🐗
boat ⛵\ufe0f sail ⛵\ufe0f row 🚣 motor 🛥\ufe0f speed 🚤 canoe 🛶
bolt 🔩
bomb 💣\ufe0f
bone 🦴
book 📕 red 📕 blue 📘 green 📗 orange 📙 spiral 📒 open 📖
bookmark 🔖
books 📚\ufe0f
boomerang 🪃
bordercontrol 🛂
bouquet 💐
bow 🏹
bowl 🥣 spoon 🥣 steam 🍜
bowling 🎳
boxing 🥊
boy 👦
brain 🧠
bread 🍞
brick 🧱
bride 👰
bridge 🌁 fog 🌁 night 🌉
briefcase 💼
briefs 🩲
brightness 🔆 high 🔆 low 🔅
broccoli 🥦
broom 🧹
brush 🖌\ufe0f
bubble 💬 speech.r 💬 speech.l 🗨\ufe0f thought 💭 anger.r 🗯\ufe0f
bubbles 🫧
bubbletea 🧋
bucket 🪣
buffalo 🐃 water 🐃
bug 🐛
builder 👷
burger 🍔
burrito 🌯
bus 🚌 front 🚍\ufe0f small 🚐 stop 🚏 trolley 🚎
butter 🧈
butterfly 🦋
button 🔲 alt 🔳 radio 🔘
cabinet 🗄\ufe0f file 🗄\ufe0f
cablecar 🚠 small 🚡
cactus 🌵
cake 🎂 fish 🍥 moon 🥮 slice 🍰
calendar 📅 spiral 🗓\ufe0f tearoff 📆
camel 🐫 dromedar 🐪
camera 📷\ufe0f flash 📸 movie 🎥 movie.box 🎦 video 📹\ufe0f
camping 🏕\ufe0f
can 🥫
candle 🕯\ufe0f
candy 🍬
cane 🦯
car 🚗 front 🚘\ufe0f pickup 🛻 police 🚓 police.front 🚔\ufe0f racing 🏎\ufe0f rickshaw 🛺 suv 🚙
card 💳\ufe0f credit 💳\ufe0f id 🪪
cardindex 📇
carrot 🥕
cart 🛒
cassette 📼
castle 🏰 eu 🏰 jp 🏯
cat 🐈\ufe0f face 🐱 face.angry 😾 face.cry 😿 face.heart 😻 face.joy 😹 face.kiss 😽 face.laugh 😸 face.shock 🙀 face.smile 😺 face.smirk 😼
chain 🔗
chains ⛓\ufe0f
chair 🪑
champagne 🍾
chart 📊 bar 📊 up 📈 down 📉 yen.up 💹
checkmark ✔\ufe0f heavy ✔\ufe0f box ✅\ufe0f
cheese 🧀
cherries 🍒
chess ♟\ufe0f
chestnut 🌰
chicken 🐔 baby 🐥 baby.egg 🐣 baby.head 🐤 leg 🍗 male 🐓
child 🧒
chipmunk 🐿\ufe0f
chocolate 🍫
chopsticks 🥢
church ⛪\ufe0f love 💒
cigarette 🚬 not 🚭\ufe0f
circle ⚫\ufe0f black ⚫\ufe0f blue 🔵 brown 🟤 green 🟢 orange 🟠 purple 🟣 white ⚪\ufe0f red 🔴 yellow 🟡 stroked ⭕\ufe0f
circus 🎪
city 🏙\ufe0f dusk 🌆 night 🌃 sunset 🌇
cl 🆑
clamp 🗜\ufe0f
clapperboard 🎬\ufe0f
climbing 🧗
clip 📎
clipboard 📋\ufe0f
clips 🖇\ufe0f
clock 🕐\ufe0f one 🕐\ufe0f one.thirty 🕜\ufe0f two 🕑\ufe0f two.thirty 🕝\ufe0f three 🕒\ufe0f three.thirty 🕞\ufe0f four 🕓\ufe0f four.thirty 🕟\ufe0f five 🕔\ufe0f five.thirty 🕠\ufe0f six 🕕\ufe0f six.thirty 🕡\ufe0f seven 🕖\ufe0f seven.thirty 🕢\ufe0f eight 🕗\ufe0f eight.thirty 🕣\ufe0f nine 🕘\ufe0f nine.thirty 🕤\ufe0f ten 🕙\ufe0f ten.thirty 🕥\ufe0f eleven 🕚\ufe0f eleven.thirty 🕦\ufe0f twelve 🕛\ufe0f twelve.thirty 🕧\ufe0f alarm ⏰\ufe0f old 🕰\ufe0f timer ⏲\ufe0f
cloud ☁\ufe0f dust 💨 rain 🌧\ufe0f snow 🌨\ufe0f storm ⛈\ufe0f sun ⛅\ufe0f sun.hidden 🌥\ufe0f sun.rain 🌦\ufe0f thunder 🌩\ufe0f
coat 🧥 lab 🥼
cockroach 🪳
cocktail 🍸\ufe0f martini 🍸\ufe0f tropical 🍹
coconut 🥥
coffee ☕\ufe0f
coffin ⚰\ufe0f
coin 🪙
comet ☄\ufe0f
compass 🧭
computer 🖥\ufe0f
computermouse 🖱\ufe0f
confetti 🎊
construction 🚧
controller 🎮\ufe0f
cookie 🍪 fortune 🥠
cooking 🍳
cool 🆒
copyright ©\ufe0f
coral 🪸
corn 🌽
couch 🛋\ufe0f
couple 💑
cow 🐄 face 🐮
crab 🦀
crane 🏗\ufe0f
crayon 🖍\ufe0f
cricket 🦗
cricketbat 🏏
crocodile 🐊
croissant 🥐
crossmark ❌\ufe0f box ❎\ufe0f
crown 👑
crutch 🩼
crystal 🔮
cucumber 🥒
cup 🥤 straw 🥤
cupcake 🧁
curling 🥌
curry 🍛
custard 🍮
customs 🛃
cutlery 🍴
cyclone 🌀
dancing 🧑\u200d🩰 ballet 🧑\u200d🩰 man 🕺 woman 💃 bunny 👯 bunny.men 👯\u200d♂ bunny.women 👯\u200d♀
darts 🎯
dash 〰\ufe0f wave.double 〰\ufe0f
deer 🦌
desert 🏜\ufe0f
detective 🕵\ufe0f
diamond 🔷 blue 🔷 blue.small 🔹 orange 🔶 orange.small 🔸 dot 💠
die 🎲
dino 🦕 pod 🦕 rex 🦖
disc 💿\ufe0f cd 💿\ufe0f dvd 📀 mini 💽
discoball 🪩
diving 🤿
dodo 🦤
dog 🐕\ufe0f face 🐶 guide 🦮 poodle 🐩
dollar 💲
dolphin 🐬
donkey 🫏
donut 🍩
door 🚪
dove 🕊\ufe0f peace 🕊\ufe0f
dragon 🐉 face 🐲
dress 👗 kimono 👘 sari 🥻
drop 💧
drops 💦
drum 🥁 big 🪘
duck 🦆
dumpling 🥟
eagle 🦅
ear 👂\ufe0f aid 🦻
egg 🥚
eighteen 🔞 not 🔞
elephant 🐘
elevator 🛗
elf 🧝
email 📧
excl ❗\ufe0f white ❕\ufe0f double ‼\ufe0f quest ⁉\ufe0f
explosion 💥
extinguisher 🧯
eye 👁\ufe0f
eyes 👀
face 😀 grin 😀 angry 😠 angry.red 😡 anguish 😧 astonish 😲 bandage 🤕 beam 😁 blank 😶 clown 🤡 cold 🥶 concern 😦 cool 😎 cover 🤭 cowboy 🤠 cry 😭 devil.smile 😈 devil.frown 👿 diagonal 🫤 disguise 🥸 distorted \U0001faea distress 😫 dizzy 😵 dotted 🫥 down 😞 down.sweat 😓 drool 🤤 explode 🤯 eyeroll 🙄 friendly ☺\ufe0f fear 😨 fear.sweat 😰 fever 🤒 flush 😳 frown ☹\ufe0f frown.slight 🙁 frust 😣 goofy 🤪 halo 😇 happy 😊 heart 😍 hearts 🥰 heat 🥵 hug 🤗 inv 🙃 joy 😂 kiss 😗 kiss.smile 😙 kiss.heart 😘 kiss.blush 😚 lick 😋 lie 🤥 mask 😷 meh 😒 melt 🫠 money 🤑 monocle 🧐 nausea 🤢 nerd 🤓 neutral 😐\ufe0f open 😃 party 🥳 peek 🫣 plead 🥺 relief 😌 rofl 🤣 sad 😔 salute 🫡 shaking 🫨 shock 😱 shush 🤫 skeptic 🤨 sleep 😴 sleepy 😪 smile 😄 smile.slight 🙂 smile.sweat 😅 smile.tear 🥲 smirk 😏 sneeze 🤧 speak.not 🫢 squint 😆 stars 🤩 straight 😑 suffer 😖 surprise 😯 symbols 🤬 tear 😢 tear.relief 😥 tear.withheld 🥹 teeth 😬 think 🤔 tired 🫩 tongue 😛 tongue.squint 😝 tongue.wink 😜 triumph 😤 unhappy 😕 vomit 🤮 weary 😩 wink 😉 woozy 🥴 worry 😟 wow 😮 yawn 🥱 zip 🤐
factory 🏭\ufe0f
fairy 🧚
faith ✝\ufe0f christ ✝\ufe0f dharma ☸\ufe0f khanda 🪯 islam ☪\ufe0f judaism ✡\ufe0f menorah 🕎 om 🕉\ufe0f orthodox ☦\ufe0f peace ☮\ufe0f star.dot 🔯 worship 🛐 yinyang ☯\ufe0f
falafel 🧆
family 👪\ufe0f
fax 📠
feather 🪶
feeding 🤱 breast 🤱
fencing 🤺
ferriswheel 🎡
fightcloud \U0001faef
filebox 🗃\ufe0f
filedividers 🗂\ufe0f
film 🎞\ufe0f
finger 👉\ufe0f r 👉\ufe0f l 👈\ufe0f t 👆\ufe0f t.alt ☝\ufe0f b 👇\ufe0f front 🫵 m 🖕
fingerprint 🫆
fingers 🤞 cross 🤞 pinch 🤌 snap 🫰
fire 🔥
firecracker 🧨
fireengine 🚒
fireworks 🎆
fish 🐟\ufe0f tropical 🐠
fishing 🎣
fist 👊 front 👊 r 🤜 l 🤛 raised ✊\ufe0f
flag 🏴 black 🏴 white 🏳\ufe0f goal 🏁 golf ⛳\ufe0f red 🚩
flags 🎌 jp.crossed 🎌
flamingo 🦩
flashlight 🔦
flatbread 🫓
fleur ⚜\ufe0f
floppy 💾
flower 🌺 hibiscus 🌺 hyacinth 🪻 lotus 🪷 pink 🌸 rose 🌹 sun 🌻 tulip 🌷 white 💮 wilted 🥀 yellow 🌼
flute 🪈
fly 🪰
fog 🌫\ufe0f
folder 📁 open 📂
fondue 🫕
foot 🦶
football ⚽\ufe0f am 🏈
forex 💱
fountain ⛲\ufe0f
fox 🦊
free 🆓
fries 🍟
frisbee 🥏
frog 🐸 face 🐸
fuelpump ⛽\ufe0f
gachi 🈷\ufe0f
garlic 🧄
gear ⚙\ufe0f
gem 💎
genie 🧞
ghost 👻
ginger 🫚
giraffe 🦒
girl 👧
glass 🥂 clink 🥂 milk 🥛 pour 🫗 tumbler 🥃
glasses 👓\ufe0f sun 🕶\ufe0f
globe 🌎\ufe0f am 🌎\ufe0f as.au 🌏\ufe0f eu.af 🌍\ufe0f meridian 🌐
gloves 🧤
go 🈴
goal 🥅
goat 🐐
goggles 🥽
golfing 🏌\ufe0f
goose 🪿
gorilla 🦍
grapes 🍇
guard 💂 man 💂
guitar 🎸
gymnastics 🤸
haircut 💇
hairpick 🪮
hammer 🔨 pick ⚒\ufe0f wrench 🛠\ufe0f
hamsa 🪬
hamster 🐹 face 🐹
hand ✋\ufe0f raised ✋\ufe0f raised.alt 🤚 r 🫱 l 🫲 t 🫴 b 🫳 ok 👌 call 🤙 love 🤟 part 🖖 peace ✌\ufe0f pinch 🤏 pushing.l 🫷 pushing.r 🫸 rock 🤘 splay 🖐\ufe0f wave 👋 write ✍\ufe0f
handbag 👜
handball 🤾
handfan 🪭
handholding 🧑\u200d🤝\u200d🧑 man.man 👬 woman.man 👫 woman.woman 👭
hands 🙏 folded 🙏 palms 🤲 clap 👏 heart 🫶 open 👐 raised 🙌 shake 🤝
harp 🪉
hash #\ufe0f
hat 👒 ribbon 👒 top 🎩
headphone 🎧\ufe0f
heart ❤\ufe0f arrow 💘 beat 💓 black 🖤 blue 💙 box 💟 broken 💔 brown 🤎 double 💕 excl ❣\ufe0f gray 🩶 green 💚 grow 💗 lightblue 🩵 orange 🧡 pink 🩷 purple 💜 real 🫀 revolve 💞 ribbon 💝 spark 💖 white 🤍 yellow 💛
hedgehog 🦔
helicopter 🚁
helix 🧬
helmet ⛑\ufe0f cross ⛑\ufe0f military 🪖
hi ㊙\ufe0f
hippo 🦛
hockey 🏑
hole 🕳\ufe0f
honey 🍯
hongbao 🧧
hook 🪝
horn 📯 postal 📯
horse 🐎 carousel 🎠 face 🐴 race 🏇
hospital 🏥
hotdog 🌭
hotel 🏨 love 🏩
hotspring ♨\ufe0f
hourglass ⌛\ufe0f flow ⏳\ufe0f
house 🏠\ufe0f derelict 🏚\ufe0f garden 🏡 multiple 🏘\ufe0f
hundred 💯
hut 🛖
ice 🧊
icecream 🍨 shaved 🍧 soft 🍦
icehockey 🏒
id 🆔
info ℹ\ufe0f
izakaya 🏮
jar 🫙
jeans 👖
jellyfish 🪼
jigsaw 🧩
joystick 🕹\ufe0f
juggling 🤹
juice 🧃
ka 🉑
kaaba 🕋
kachi 🈹
kadomatsu 🎍
kangaroo 🦘
kara 🈳
kebab 🥙
key 🔑 old 🗝\ufe0f
keyboard ⌨\ufe0f
kiss 💏
kissmark 💋
kite 🪁
kiwi 🥝
knife 🔪 dagger 🗡\ufe0f
knot 🪢
koala 🐨
koinobori 🎏
koko 🈁
kon 🈲
label 🏷\ufe0f
lacrosse 🥍
ladder 🪜
lamp 🪔 diya 🪔
landslide \U0001f6d8
laptop 💻\ufe0f
leaf ☘\ufe0f clover.three ☘\ufe0f clover.four 🍀 fall 🍂 herb 🌿 maple 🍁 wind 🍃
leftluggage 🛅
leg 🦵 mech 🦿
lemon 🍋
leopard 🐆
letter 💌 love 💌
liberty 🗽
lightbulb 💡
lightning ⚡\ufe0f
lion 🦁
lipstick 💄
litter 🚮 not 🚯
lizard 🦎
llama 🦙
lobster 🦞
lock 🔒\ufe0f key 🔐 open 🔓\ufe0f pen 🔏
lollipop 🍭
lotion 🧴
luggage 🧳
lungs 🫁
mage 🧙
magnet 🧲
magnify 🔎 r 🔎 l 🔍\ufe0f
mahjong 🀄\ufe0f dragon.red 🀄\ufe0f
mail ✉\ufe0f arrow 📩
mailbox 📪\ufe0f closed.empty 📪\ufe0f closed.full 📫\ufe0f open.empty 📭\ufe0f open.full 📬\ufe0f
mammoth 🦣
man 👨 box 🚹\ufe0f crown 🤴 guapimao 👲 levitate 🕴\ufe0f old 👴 pregnant 🫃 turban 👳 tuxedo 🤵
mango 🥭
map 🗺\ufe0f world 🗺\ufe0f jp 🗾
maracas 🪇
martialarts 🥋
masks 🎭\ufe0f
mate 🧉
matryoshka 🪆
meat 🥩 bone 🍖
medal 🥇 first 🥇 second 🥈 third 🥉 sports 🏅 military 🎖\ufe0f
megaphone 📢 simple 📣
melon 🍈
merperson 🧜
metro Ⓜ\ufe0f
microbe 🦠
microphone 🎤 studio 🎙\ufe0f
microscope 🔬
milkyway 🌌
mirror 🪞
mixer 🎛\ufe0f
money 💰\ufe0f bag 💰\ufe0f dollar 💵 euro 💶 pound 💷 yen 💴 wings 💸
monkey 🐒 face 🐵 hear.not 🙉 see.not 🙈 speak.not 🙊
moon 🌙 crescent 🌙 full 🌕\ufe0f full.face 🌝 new 🌑 new.face 🌚 wane.one 🌖 wane.two 🌗 wane.three.face 🌜\ufe0f wane.three 🌘 wax.one 🌒 wax.two 🌓 wax.two.face 🌛 wax.three 🌔
moose 🫎
mortarboard 🎓\ufe0f
mosque 🕌
mosquito 🦟
motorcycle 🏍\ufe0f
motorway 🛣\ufe0f
mountain ⛰\ufe0f fuji 🗻 snow 🏔\ufe0f sunrise 🌄
mouse 🐁 face 🐭
mousetrap 🪤
mouth 👄 bite 🫦
moyai 🗿
muryo 🈚\ufe0f
museum 🏛\ufe0f
mushroom 🍄
musicalscore 🎼
nails 💅 polish 💅
namebadge 📛
nazar 🧿
necktie 👔
needle 🪡
nest 🪹 empty 🪹 eggs 🪺
new 🆕
newspaper 📰 rolled 🗞\ufe0f
ng 🆖
ningyo 🎎
ninja 🥷
noentry ⛔\ufe0f
nose 👃
notebook 📓 deco 📔
notepad 🗒\ufe0f
notes 🎵 triple 🎶
numbers 🔢
o 🅾\ufe0f
octopus 🐙
office 🏢
oil 🛢\ufe0f
ok 🆗
olive 🫒
oni 👹
onion 🧅
orangutan 🦧
orca \U0001facd
otter 🦦
owl 🦉
ox 🐂
oyster 🦪
package 📦\ufe0f
paella 🥘
page 📄 curl 📃 pencil 📝
pager 📟\ufe0f
pages 📑 tabs 📑
painting 🖼\ufe0f
palette 🎨
pancakes 🥞
panda 🐼
parachute 🪂
park 🏞\ufe0f
parking 🅿\ufe0f
parrot 🦜
partalteration 〽\ufe0f
party 🎉
peach 🍑
peacock 🦚
peanuts 🥜
peapod 🫛
pear 🍐
pedestrian 🚶 not 🚷
pen 🖊\ufe0f ball 🖊\ufe0f fountain 🖋\ufe0f
pencil ✏\ufe0f
penguin 🐧
pepper 🫑 hot 🌶\ufe0f
person 🧑 angry 🙎 beard 🧔 blonde 👱 bow 🙇 crown 🫅 deaf 🧏 facepalm 🤦 frown 🙍 hijab 🧕 kneel 🧎 lotus 🧘 massage 💆 no 🙅 ok 🙆 old 🧓 pregnant 🫄 raise 🙋 sassy 💁 shrug 🤷 stand 🧍 steam 🧖
petri 🧫
phone 📱 arrow 📲 classic ☎\ufe0f not 📵 off 📴 receiver 📞 signal 📶 vibrate 📳
piano 🎹
pick ⛏\ufe0f
pie 🥧
pig 🐖 face 🐷 nose 🐽
pill 💊
pin 📌 round 📍
pinata 🪅
pineapple 🍍
pingpong 🏓
pistol 🔫
pizza 🍕
placard 🪧
planet 🪐
plant 🪴
plaster 🩹
plate 🍽\ufe0f cutlery 🍽\ufe0f
playback ⏬\ufe0f down ⏬\ufe0f eject ⏏\ufe0f forward ⏩\ufe0f pause ⏸\ufe0f record ⏺\ufe0f repeat 🔁 repeat.once 🔂 repeat.v 🔃 restart ⏮\ufe0f rewind ⏪\ufe0f shuffle 🔀 skip ⏭\ufe0f stop ⏹\ufe0f toggle ⏯\ufe0f up ⏫\ufe0f
playingcard 🎴 flower 🎴 joker 🃏
plunger 🪠
policeofficer 👮
poo 💩
popcorn 🍿
post 🏤 eu 🏤 jp 🏣
postbox 📮
potato 🥔 sweet 🍠
pouch 👝
powerplug 🔌
present 🎁
pretzel 🥨
printer 🖨\ufe0f
prints 👣 foot 👣 paw 🐾
prohibited 🚫
projector 📽\ufe0f
pumpkin 🎃 lantern 🎃
purse 👛
quest ❓\ufe0f white ❔\ufe0f
rabbit 🐇 face 🐰
raccoon 🦝
radio 📻\ufe0f
radioactive ☢\ufe0f
railway 🛤\ufe0f
rainbow 🌈
ram 🐏
rat 🐀
razor 🪒
receipt 🧾
recycling ♻\ufe0f
reg ®\ufe0f
restroom 🚻
rhino 🦏
ribbon 🎀 remind 🎗\ufe0f
rice 🍚 cracker 🍘 ear 🌾 onigiri 🍙
ring 💍
ringbuoy 🛟
robot 🤖
rock 🪨
rocket 🚀
rollercoaster 🎢
rosette 🏵\ufe0f
rugby 🏉
ruler 📏 triangle 📐
running 🏃
sa 🈂\ufe0f
safetypin 🧷
safetyvest 🦺
sake 🍶
salad 🥗
salt 🧂
sandwich 🥪
santa 🎅 man 🎅 woman 🤶
satdish 📡
satellite 🛰\ufe0f
saw 🪚
saxophone 🎷
scales ⚖\ufe0f
scarf 🧣
school 🏫
scissors ✂\ufe0f
scooter 🛴 motor 🛵
scorpion 🦂
screwdriver 🪛
scroll 📜
seal 🦭
seat 💺
seedling 🌱
shark 🦈
sheep 🐑
shell 🐚 spiral 🐚
shield 🛡\ufe0f
shin 🈸
ship 🚢 cruise 🛳\ufe0f ferry ⛴\ufe0f
shirt 🎽 sports 🎽 t 👕
shoe 👞 ballet 🩰 flat 🥿 heel 👠 hike 🥾 ice ⛸\ufe0f roller 🛼 sandal.heel 👡 ski 🎿 sneaker 👟 tall 👢 thong 🩴
shopping 🛍\ufe0f
shorts 🩳
shoshinsha 🔰
shovel 🪏
shower 🚿
shrimp 🦐 fried 🍤
shrine ⛩\ufe0f
shuku ㊗\ufe0f
sign 🚸 crossing 🚸 stop 🛑
silhouette 👤 double 👥 hug 🫂 speak 🗣\ufe0f
siren 🚨
skateboard 🛹
skewer 🍡 dango 🍡 oden 🍢
skiing ⛷\ufe0f
skull 💀 bones ☠\ufe0f
skunk 🦨
sled 🛷
slide 🛝
slider 🎚\ufe0f
sloth 🦥
slots 🎰
snail 🐌
snake 🐍
snowboarding 🏂\ufe0f
snowflake ❄\ufe0f
snowman ⛄\ufe0f snow ☃\ufe0f
soap 🧼
socks 🧦
softball 🥎
sos 🆘
soup 🍲
spaghetti 🍝
sparkle ❇\ufe0f box ❇\ufe0f
sparkler 🎇
sparkles ✨\ufe0f
speaker 🔈\ufe0f not 🔇 wave 🔉 waves 🔊
spider 🕷\ufe0f
spiderweb 🕸\ufe0f
spinach 🥬
splatter 🫟
sponge 🧽
spoon 🥄
square ⬛\ufe0f black ⬛\ufe0f black.tiny ▪\ufe0f black.small ◾\ufe0f black.medium ◼\ufe0f white ⬜\ufe0f white.tiny ▫\ufe0f white.small ◽\ufe0f white.medium ◻\ufe0f blue 🟦 brown 🟫 green 🟩 orange 🟧 purple 🟪 red 🟥 yellow 🟨
squid 🦑
stadium 🏟\ufe0f
star ⭐\ufe0f arc 💫 box ✴\ufe0f glow 🌟 shoot 🌠
stethoscope 🩺
store 🏬 big 🏬 small 🏪
strawberry 🍓
suit ♣\ufe0f club ♣\ufe0f diamond ♦\ufe0f heart ♥\ufe0f spade ♠\ufe0f
sun ☀\ufe0f cloud 🌤\ufe0f face 🌞
sunrise 🌅
superhero 🦸
supervillain 🦹
surfing 🏄\ufe0f
sushi 🍣
swan 🦢
swimming 🏊\ufe0f
swimsuit 🩱
swords ⚔\ufe0f
symbols 🔣
synagogue 🕍
syringe 💉
taco 🌮
takeout 🥡
tamale 🫔
tanabata 🎋
tangerine 🍊
tap 🚰 not 🚱
taxi 🚕 front 🚖
teacup 🍵
teapot 🫖
teddy 🧸
telescope 🔭
temple 🛕
ten 🔟
tengu 👺
tennis 🎾
tent ⛺\ufe0f
testtube 🧪
thermometer 🌡\ufe0f
thread 🧵
thumb 👍\ufe0f up 👍\ufe0f down 👎\ufe0f
ticket 🎟\ufe0f event 🎟\ufe0f travel 🎫
tiger 🐅 face 🐯
tm ™\ufe0f
toilet 🚽
toiletpaper 🧻
toku 🉐
tomato 🍅
tombstone 🪦
tongue 👅
toolbox 🧰
tooth 🦷
toothbrush 🪥
tornado 🌪\ufe0f
tower 🗼 tokyo 🗼
trackball 🖲\ufe0f
tractor 🚜
trafficlight 🚦 v 🚦 h 🚥
train 🚆 car 🚃 light 🚈 metro 🚇\ufe0f mono 🚝 mountain 🚞 speed 🚄 speed.bullet 🚅 steam 🚂 stop 🚉 suspend 🚟 tram 🚊 tram.car 🚋
transgender ⚧\ufe0f
tray 📥\ufe0f inbox 📥\ufe0f mail 📨 outbox 📤\ufe0f
treasure \U0001fa8e
tree 🌳 deciduous 🌳 evergreen 🌲 leafless 🪾 palm 🌴 xmas 🎄
triangle ▶\ufe0f r ▶\ufe0f l ◀\ufe0f t 🔼 b 🔽 t.red 🔺 b.red 🔻
trident 🔱
troll 🧌
trombone \U0001fa8a
trophy 🏆\ufe0f
truck 🚚 trailer 🚛
trumpet 🎺
tsukimi 🎑
turkey 🦃
turtle 🐢
tv 📺\ufe0f
ufo 🛸
umbrella ☂\ufe0f open ☂\ufe0f closed 🌂 rain ☔\ufe0f sun ⛱\ufe0f
unicorn 🦄
unknown 🦳
up 🆙
urn ⚱\ufe0f
vampire 🧛
violin 🎻
volcano 🌋
volleyball 🏐
vs 🆚
waffle 🧇
wand 🪄
warning ⚠\ufe0f
watch ⌚\ufe0f stop ⏱\ufe0f
watermelon 🍉
waterpolo 🤽
wave 🌊
wc 🚾
weightlifting 🏋\ufe0f
whale 🐋 spout 🐳
wheel 🛞
wheelchair 🦽 box ♿\ufe0f motor 🦼
wind 🌬\ufe0f
windchime 🎐
window 🪟
wine 🍷
wing 🪽
wireless 🛜
wolf 🐺
woman 👩 box 🚺\ufe0f crown 👸 old 👵 pregnant 🤰
wood 🪵
worm 🪱
wrench 🔧
wrestling 🤼
xray 🩻
yarn 🧶
yo 🈺
yoyo 🪀
yubi 🈯\ufe0f
yuryo 🈶
zebra 🦓
zodiac ♒\ufe0f aquarius ♒\ufe0f aries ♈\ufe0f cancer ♋\ufe0f capri ♑\ufe0f gemini ♊\ufe0f leo ♌\ufe0f libra ♎\ufe0f ophi ⛎\ufe0f pisces ♓\ufe0f sagit ♐\ufe0f scorpio ♏\ufe0f taurus ♉\ufe0f virgo ♍\ufe0f
zombie 🧟
zzz 💤`
