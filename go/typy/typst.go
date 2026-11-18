package main

import (
	"regexp"
	"slices"
	"strings"
	"unicode"
)

type tyDoc struct {
	kind byte // f function, c function taking content, k keyword, m math function, s math symbol, M markup
	name string
	sig  string
	ins  string // snippet; ‸ marks the cursor
	doc  string
	also string // more words people search for it by
	ex   string // an example, in Typst
	ext  mdExt  // Markdown: the extensions it needs
}

func (d *tyDoc) snippet() string {
	switch {
	case d.ins != "":
		return d.ins
	case d.kind == 'f' || d.kind == 'm':
		return d.name + "(‸)"
	case d.kind == 'c':
		return d.name + "[‸]"
	case d.kind == 'k':
		return d.name + " ‸"
	case d.kind == 'H' || d.kind == 'M':
		return d.ins
	}
	return d.name
}

// kind|name|signature|snippet|doc[|search words|example]; H is a how-to recipe
const tyTable = `k|let|let name = value · let f(x) = …||Bind a variable or define a function
k|set|set func(arg: value)||Style everything after it: set text(size: 12pt)
k|show|show selector: rule||Transform matching elements: show heading: set text(blue)
k|import|import "file.typ": a, b|import "‸": |Bring names in from another file or a package
k|include|include "file.typ"|include "‸"|Insert the content of another file
k|if|if cond { … } else { … }||Conditional
k|for|for x in collection { … }|for ‸ in  {}|Loop over an array, dictionary, string or range
k|while|while cond { … }||Loop while a condition holds
k|context|context expr||Evaluate with knowledge of the location: counters, state, page
k|return|return value||Leave a function early
c|text|text(font: "libertinus serif", fallback: true, style: "normal", weight: "regular", stretch: 100%, size: 11pt, fill: luma(0%), stroke: none, tracking: 0pt, spacing: 100%, cjk-latin-spacing: auto, baseline: 0pt, overhang: true, top-edge: "cap-height", bottom-edge: "baseline", lang: "en", region: none, script: auto, dir: auto, hyphenate: auto, costs: (…), kerning: true, alternates: 0, stylistic-set: (), ligatures: true, discretionary-ligatures: false, historical-ligatures: false, number-type: auto, number-width: auto, slashed-zero: false, fractions: false, features: (:))[body]||Style text: font, size, colour, weight and language. As a set rule it styles everything after it|font size color colour weight style typeface|#text(size: 14pt, fill: blue)[Big blue words]\n#set text(font: "New Computer Modern", size: 11pt)  // the rest of the document
c|strong|strong(delta: 300)[body]||Bold text; the same as *text* in markup. Use the function in the middle of a word|bold heavy|#strong[Important] is the same as *Important*\nun#strong[believ]able
c|emph|emph[body]||Italic text; the same as _text_ in markup. Use the function in the middle of a word|italic emphasis oblique slanted|#emph[Note] is the same as _Note_
c|underline|underline(stroke: auto, offset: auto, extent: 0pt, evade: true, background: false)[body]||Underline text. There is no markup for it|underlined line under|#underline[underlined]\n#underline(stroke: 1.5pt + red, offset: 2pt)[custom line]
c|overline|overline(stroke: auto, offset: auto, extent: 0pt, evade: true, background: false)[body]||Draw a line over text|line above|#overline[over]
c|strike|strike(stroke: auto, offset: auto, extent: 0pt, background: false)[body]||Strike through text|strikethrough crossed deleted line through|#strike[old price] new price
c|highlight|highlight(fill: rgb("#fffd11a1"), stroke: (:), top-edge: "ascender", bottom-edge: "descender", extent: 0pt, radius: (:))[body]||Highlight text with a background colour|marker mark background highlighter|#highlight[the key idea]\n#highlight(fill: aqua)[another colour]
c|smallcaps|smallcaps(all: false)[body]||Small capitals; needs a font that has them. all: true also turns capitals small|small caps capitals|#smallcaps[Typst] in small caps
c|sub|sub(typographic: true, baseline: auto, size: auto)[body]||Subscript text; in maths write x_i instead|subscript lower index below|H#sub[2]O
c|super|super(typographic: true, baseline: auto, size: auto)[body]||Superscript text; in maths write x^2 instead|superscript exponent raised above|1#super[st] place
f|upper|upper(text)||Convert a string or content to upper case|uppercase caps capitals shout|#upper[shout] gives SHOUT
f|lower|lower(text)||Convert a string or content to lower case|lowercase|#lower[QUIET] gives quiet
f|lorem|lorem(words)|lorem(‸50)|Blind text with the given number of words|placeholder dummy filler lipsum|#lorem(30)
f|raw|raw(text, block: false, lang: none, align: start, syntaxes: (), theme: auto, tab-size: 2)||Verbatim text, highlighted when lang is set; markup: ` + "`code`" + `|code verbatim monospace listing syntax highlight|#raw("let x = 1", lang: "rust")\n#raw("fn main() {}", block: true, lang: "rust")
f|linebreak|linebreak(justify: false)|linebreak()|Line break; markup: \|newline new line break|one#linebreak()two
f|parbreak|parbreak()|parbreak()|Paragraph break; markup: a blank line|paragraph|one#parbreak()two
c|heading|heading(level: auto, depth: 1, offset: 0, numbering: none, supplement: auto, outlined: true, bookmarked: auto, hanging-indent: auto)[body]||Section heading; the same as = Title in markup|header title section chapter subsection level|#heading(level: 2)[Methods]\n#heading(outlined: false)[Left out of the outline]
c|par|par(leading: 0.65em, spacing: 1.2em, justify: false, justification-limits: (…), linebreaks: auto, first-line-indent: 0pt, hanging-indent: 0pt)[body]||Paragraph layout: line spacing, gaps, justification and indent|paragraph leading spacing justify indent|#set par(justify: true, leading: 0.8em)\n#lorem(20)
f|list|list(tight: true, marker: ([•], [‣], [–]), indent: 0pt, body-indent: 0.5em, spacing: auto, ..children)||Bullet list; markup: - item|bullet unordered points|#list(marker: [→])[one][two]\n#set list(indent: 1em)
c|list.item|list.item[body]||One bullet of a list; show list.item: … styles each one|bullet entry|#list(list.item[one], list.item[two])
f|enum|enum(tight: true, numbering: "1.", start: auto, full: false, reversed: false, indent: 0pt, body-indent: 0.5em, spacing: auto, number-align: end, ..children)||Numbered list; markup: + item|numbered ordered enumerate|#enum(numbering: "a)", start: 3)[three][four]\n#set enum(full: true, numbering: "1.a.")
c|enum.item|enum.item(number)[body]||One entry of a numbered list, with its own number if given|numbered entry|#enum(enum.item(5)[five], [six])
f|terms|terms(tight: true, separator: h(0.6em), indent: 0pt, hanging-indent: 2em, spacing: auto, ..children)||Term list; markup: / Term: description|definition glossary description list|#terms(terms.item[Term][What it means])\n#set terms(separator: [: ])
f|terms.item|terms.item(term, description)||One term and its description in a term list|definition entry|#terms(terms.item[Ligature][Two letters as one])
c|link|link(dest)[body]|link("‸")[]|Link to a URL, label, location or page position|url hyperlink web href|#link("https://typst.app")[Typst]\n#link("mailto:me@example.com")
c|footnote|footnote(numbering: "1")[body]||Footnote at the bottom of the page|note endnote|Claim.#footnote[Source: somewhere.]
c|quote|quote(block: false, quotes: auto, attribution: none)[body]||Quotation, inline or as an indented block with attribution|quotation blockquote citation|#quote(block: true, attribution: [Plato])[Know thyself.]
f|cite|cite(key, supplement: none, form: "normal", style: auto)|cite(<‸>)|Cite a bibliography entry; markup: @key. form: "prose", "author", "year", "full"|citation reference bibliography source|#cite(<knuth>, form: "prose")\n#bibliography("refs.bib")
f|bibliography|bibliography(sources, title: auto, full: false, style: "ieee")|bibliography("‸")|Bibliography from a .bib (BibLaTeX) or Hayagriva .yml file|references sources works cited bib citations|@knuth\n#bibliography("refs.bib", style: "apa")
f|ref|ref(target, supplement: auto, form: "normal")|ref(<‸>)|Reference a label; markup: @label. form: "page" gives its page number|reference cross-reference label|#set heading(numbering: "1.")\n#set page(numbering: "1")\n= Intro <intro>\nSee #ref(<intro>) on page #ref(<intro>, form: "page").
f|outline|outline(title: auto, target: heading, depth: none, indent: auto)|outline()|Table of contents, or a list of figures with target: figure.where(kind: image)|table of contents toc index list of figures|#outline(depth: 2)\n#outline(title: [Figures], target: figure.where(kind: image))
f|outline.entry|outline.entry(level, element, fill: repeat[.])||One line of an outline; set or show it to style the entries|toc entry leader dots|#set outline.entry(fill: line(length: 100%))\n#outline()
f|figure|figure(body, placement: none, scope: "column", caption: none, kind: auto, supplement: auto, numbering: "1", gap: 0.65em, outlined: true, alt: none)|figure(‸, caption: [])|Numbered figure with a caption; images, tables and code get their own counters|caption float image table listing|#figure(rect(), caption: [A box]) <box>\nSee @box.
f|figure.caption|figure.caption(position: bottom, separator: auto)[body]|figure.caption()|A figure's caption; style it with show figure.caption: set text(9pt)|caption label|#show figure.caption: set text(size: 9pt)\n#set figure.caption(position: top)
f|table|table(columns: (), rows: (), gutter: (), column-gutter: (), row-gutter: (), inset: 0% + 5pt, align: auto, fill: none, stroke: 1pt + black, ..children)|table(columns: ‸, )|Table of cells; [a], [b], … fill it row by row|tabular rows columns cells spreadsheet|#table(columns: 2, [*Name*], [*Age*], [Ann], [31])\n#table(columns: (1fr, auto), stroke: none, fill: (x, y) => if y == 0 { luma(220) }, [a], [b])
f|table.header|table.header(repeat: true, level: 1, ..children)|table.header(‸)|Header row(s) of a table, repeated on every page|heading row repeat|#table(columns: 2, table.header[*A*][*B*], [1], [2])
f|table.footer|table.footer(repeat: true, ..children)|table.footer(‸)|Footer row(s) of a table, repeated on every page|totals last row|#table(columns: 2, [1], [2], table.footer[Sum][3])
f|table.cell|table.cell(x: auto, y: auto, colspan: 1, rowspan: 1, inset: auto, align: auto, fill: auto, stroke: (:), breakable: auto)[body]|table.cell(colspan: ‸)[]|One table cell with its own position, span or style|merge span colspan rowspan|#table(columns: 3, table.cell(colspan: 2)[wide], [c], [d], [e], [f])
f|table.hline|table.hline(y: auto, start: 0, end: none, stroke: 1pt + black, position: top)|table.hline()|A horizontal rule in a table|rule line border separator|#table(columns: 2, stroke: none, [a], [b], table.hline(), [c], [d])
f|table.vline|table.vline(x: auto, start: 0, end: none, stroke: 1pt + black, position: start)|table.vline()|A vertical rule in a table|rule line border separator|#table(columns: 3, stroke: none, [a], table.vline(), [b], [c])
f|grid|grid(columns: (), rows: (), gutter: (), column-gutter: (), row-gutter: (), inset: (:), align: auto, fill: none, stroke: (:), ..children)|grid(columns: ‸, )|Layout grid without table styling|layout columns side by side|#grid(columns: (1fr, 1fr), gutter: 1em, [left], [right])
f|grid.cell|grid.cell(x: auto, y: auto, colspan: 1, rowspan: 1, inset: auto, align: auto, fill: auto, stroke: (:), breakable: auto)[body]|grid.cell(colspan: ‸)[]|One grid cell with its own position, span or style|merge span colspan rowspan|#grid(columns: 2, grid.cell(colspan: 2)[across], [a], [b])
f|grid.header|grid.header(repeat: true, level: 1, ..children)|grid.header(‸)|Header row(s) of a grid, repeated on every page|heading row repeat|#grid(columns: 2, grid.header[*A*][*B*], [1], [2])
f|grid.footer|grid.footer(repeat: true, ..children)|grid.footer(‸)|Footer row(s) of a grid, repeated on every page|last row|#grid(columns: 2, [1], [2], grid.footer[x][y])
f|grid.hline|grid.hline(y: auto, start: 0, end: none, stroke: 1pt + black, position: top)|grid.hline()|A horizontal rule in a grid|rule line separator|#grid(columns: 2, [a], [b], grid.hline(), [c], [d])
f|grid.vline|grid.vline(x: auto, start: 0, end: none, stroke: 1pt + black, position: start)|grid.vline()|A vertical rule in a grid|rule line separator|#grid(columns: 2, [a], grid.vline(), [b])
f|math.equation|math.equation(block: false, numbering: none, number-align: end + horizon, supplement: auto, alt: none)[body]|math.equation()|Equations; set math.equation(numbering: "(1)") numbers them|equation formula number maths|#set math.equation(numbering: "(1)")\n$ E = m c^2 $ <einstein>\nBy @einstein …
c|title|title[body]|title[‸]|The document's title, shown as a heading; with no body it shows document.title|document title name|#set document(title: [My Report])\n#title()
f|smartquote|smartquote(double: true, enabled: true, alternative: false, quotes: auto)|smartquote()|Typographic quotes; set smartquote(enabled: false) keeps them straight|quotes curly typographic apostrophe|#set smartquote(quotes: "«»")\n"Bonjour"
f|image|image(source, format: auto, width: auto, height: auto, alt: none, page: 1, fit: "cover", scaling: auto, icc: auto)|image("‸")|Include a PNG, JPG, GIF, SVG, PDF or WebP image|picture photo graphic figure svg png jpg|#image("logo.svg", width: 50%)\n#figure(image("logo.svg", height: 2cm), caption: [Logo])
f|document|set document(title: none, author: (), description: none, keywords: (), date: auto)||Document metadata (PDF title, author …); use it as a set rule|metadata title author pdf properties|#set document(title: [Notes], author: "Ann", keywords: ("typst",))
f|numbering|numbering(numbering, ..numbers)||Format numbers with a pattern like "1.a)", "i", "A" or "*"|number format roman letters|#numbering("1.a)", 2, 3)\n#numbering("I", 14)
f|page|set page(paper: "a4", width: 595.28pt, height: 841.89pt, flipped: false, margin: auto, binding: auto, columns: 1, fill: auto, numbering: none, supplement: auto, number-align: center + bottom, header: auto, header-ascent: 30%, footer: auto, footer-descent: 30%, background: none, foreground: none)||Page size, margins, columns, header and footer; mostly a set rule|paper size margin landscape header footer page numbers a4 letter|#set page(paper: "us-letter", margin: 2cm, numbering: "1")\n#set page(flipped: true, header: [Draft])
f|pagebreak|pagebreak(weak: false, to: none)|pagebreak()|Start a new page; to: "odd" or "even" skips to that side|new page break|one\n#pagebreak()\ntwo
f|colbreak|colbreak(weak: false)|colbreak()|Start a new column|column break|#columns(2)[left #colbreak() right]
c|columns|columns(count, gutter: 4%)[body]|columns(2)[‸]|Lay content out in columns; set page(columns:) for the whole page|multi column two columns|#columns(2, gutter: 1em)[#lorem(40)]
c|align|align(alignment)[body]|align(center)[‸]|Align content: left, center, right, top, horizon, bottom, or a sum|alignment centre center right justify|#align(center)[Centred]\n#align(right + bottom)[corner]
c|block|block(width: auto, height: auto, breakable: true, fill: none, stroke: (:), radius: (:), inset: (:), outset: (:), spacing: 1.2em, above: auto, below: auto, clip: false, sticky: false)[body]||Block-level container: a box of its own on the page|container frame background border panel|#block(fill: luma(230), inset: 8pt, radius: 4pt)[Note]\n#block(sticky: true)[stays with the next block]
c|box|box(width: auto, height: auto, baseline: (…), fill: none, stroke: (:), radius: (:), inset: (:), outset: (:), clip: false)[body]||Inline container within a line of text|inline container frame border|Some #box(fill: yellow, inset: 2pt)[boxed] text
f|h|h(amount, weak: false)||Horizontal space: h(1em), or h(1fr) to push things apart|horizontal space gap spacing hfill|left #h(1fr) right
f|v|v(amount, weak: false)||Vertical space between blocks|vertical space gap spacing vfill|one\n#v(2em)\ntwo
c|pad|pad(left: 0pt, top: 0pt, right: 0pt, bottom: 0pt, x: 0pt, y: 0pt, rest: 0pt)[body]||Space around content|padding margin inset spacing|#pad(x: 2em)[indented on both sides]
f|stack|stack(dir: ttb, spacing: none, ..children)||Stack items in one direction: ttb, btt, ltr, rtl|stack vertical horizontal row column|#stack(dir: ltr, spacing: 1em, [a], [b], [c])
c|place|place(alignment, scope: "column", float: false, clearance: 1.5em, dx: 0pt, dy: 0pt)[body]|place(top + right)[‸]|Place content out of the flow, or float it to the top or bottom|position absolute float overlay|#place(top + right)[corner]\n#place(bottom, float: true, scope: "parent")[wide footer]
f|place.flush|place.flush()|place.flush()|Put all pending floats here before going on|floats flush barrier|#place(top, float: true)[floated]\n#place.flush()
c|move|move(dx: 0pt, dy: 0pt)[body]||Shift content without affecting layout|offset shift nudge translate|a #move(dy: -2pt)[b] c
c|rotate|rotate(angle, origin: center + horizon, reflow: false)[body]|rotate(90deg)[‸]|Rotate content; reflow: true makes the layout take the new size|turn angle|#rotate(-45deg)[tilted]\n#rotate(90deg, reflow: true)[sideways]
c|scale|scale(factor, x: 100%, y: 100%, origin: center + horizon, reflow: false)[body]|scale(50%)[‸]|Scale content; a negative factor mirrors it|resize zoom mirror flip|#scale(x: -100%)[mirrored]\n#scale(50%, reflow: true)[small]
c|skew|skew(ax: 0deg, ay: 0deg, origin: center + horizon, reflow: false)[body]|skew(ax: ‸)[]|Skew content horizontally or vertically|shear slant italic|#skew(ax: -12deg)[slanted]
c|hide|hide[body]||Hide content but keep its space|invisible blank placeholder|a #hide[secret] b
c|repeat|repeat(gap: 0pt, justify: true)[body]||Repeat content to fill space, as in dot leaders|dots leader fill|#box(width: 1fr, repeat[.])
f|measure|measure(content, width: auto, height: auto)||Width and height content would take (needs context)|size dimensions width height|#context measure[Hello].width
f|layout|layout(func)|layout(size => ‸)|Content that depends on the size of the surrounding container|available space width container size|#layout(size => [This area is #size.width wide])
f|rect|rect(width: auto, height: auto, fill: none, stroke: auto, radius: (:), inset: 0% + 5pt, outset: (:))[body]||Rectangle, optionally with content inside|rectangle box shape frame|#rect(width: 3cm, fill: aqua, radius: 4pt)[inside]
f|square|square(size: auto, width: auto, height: auto, fill: none, stroke: auto, radius: (:), inset: 0% + 5pt, outset: (:))[body]||Square, optionally with content inside|shape box|#square(size: 1cm, fill: red)
f|circle|circle(radius: 0pt, width: auto, height: auto, fill: none, stroke: auto, inset: 0% + 5pt, outset: (:))[body]||Circle, optionally with content inside|round dot shape disc|#circle(radius: 0.5cm, fill: green)
f|ellipse|ellipse(width: auto, height: auto, fill: none, stroke: auto, inset: 0% + 5pt, outset: (:))[body]||Ellipse, optionally with content inside|oval shape|#ellipse(width: 3cm, height: 1cm, stroke: blue)
f|line|line(start: (0% + 0pt, 0% + 0pt), end: none, length: 0% + 30pt, angle: 0deg, stroke: 1pt + black)|line(length: 100%)|Straight line from start, by length and angle or to end|rule hr horizontal rule stroke|#line(length: 100%)\n#line(end: (2cm, 1cm), stroke: 2pt + red)
f|polygon|polygon(fill: none, fill-rule: "non-zero", stroke: auto, ..vertices)||Closed polygon through the given points|shape triangle vertices|#polygon(fill: blue, (0pt, 0pt), (1cm, 0pt), (0.5cm, 1cm))
f|polygon.regular|polygon.regular(fill: none, stroke: auto, size: 1em, vertices: 3)||Regular polygon: triangle, square, hexagon …|triangle hexagon pentagon star shape|#polygon.regular(vertices: 6, size: 1cm, fill: orange)
f|curve|curve(fill: none, fill-rule: "non-zero", stroke: auto, ..components)||Free-form shape from curve.move, curve.line, curve.cubic … pieces|path bezier shape drawing|#curve(stroke: blue, curve.move((0pt, 0pt)), curve.line((1cm, 1cm)), curve.cubic(none, (2cm, 0pt), (3cm, 1cm)))
f|curve.move|curve.move(start, relative: false)||Start a new piece of a curve at a point|path moveto|#curve(curve.move((0pt, 5pt)), curve.line((1cm, 5pt)))
f|curve.line|curve.line(end, relative: false)||Straight segment of a curve|path lineto|#curve(curve.line((1cm, 0pt)), curve.line((1cm, 1cm)))
f|curve.quad|curve.quad(control, end, relative: false)||Quadratic Bézier segment of a curve|path bezier|#curve(curve.quad((1cm, 1cm), (2cm, 0pt)))
f|curve.cubic|curve.cubic(control-start, control-end, end, relative: false)||Cubic Bézier segment of a curve|path bezier|#curve(curve.cubic((0pt, 1cm), (2cm, 1cm), (2cm, 0pt)))
f|curve.close|curve.close(mode: "smooth")||Close the current piece of a curve, "smooth" or "straight"|path closepath|#curve(fill: red, curve.line((1cm, 0pt)), curve.line((0pt, 1cm)), curve.close(mode: "straight"))
f|counter|counter(key)|counter(‸)|Counter: counter(page), counter(heading), counter(figure) or your own|count numbering page number|#counter("x").step()\n#context counter("x").display()\nPage #context counter(page).display("1 of 1", both: true)
f|state|state(key, init)|state("‸", )|Value that changes through the document; read it with context|variable global mutable|#let s = state("n", 0)\n#s.update(n => n + 1)\n#context s.get()
f|query|query(target)||Find elements in the document (needs context)|search find elements headings|#context query(heading).len() headings
f|here|here()|here()|Current location (needs context)|location position current|#context here().page()
f|locate|locate(selector)||Location of a label or element (needs context)|location position where|= Intro <intro>\n#context locate(<intro>).page()
f|metadata|metadata(value)||Invisible value that query can find|hidden data invisible|#metadata("draft") <status>\n#context query(<status>).first().value
f|selector|selector(target)||Selector for show rules and queries; combine with .or, .and, .before, .after|filter match where|#show selector(heading).or(strong): set text(blue)\n= Blue
f|assert|assert(condition, message: none)||Fail compilation unless condition is true|check test require|#assert(1 + 1 == 2, message: "maths broke")
f|assert.eq|assert.eq(left, right, message: none)||Fail compilation unless the two values are equal|check test equal|#assert.eq(1 + 1, 2)
f|assert.ne|assert.ne(left, right, message: none)||Fail compilation if the two values are equal|check test not equal|#assert.ne(1, 2)
f|panic|panic(..values)||Fail compilation with the given values as the message|error abort fail|#if false { panic("unreachable") }
f|repr|repr(value)||Debug representation of a value, as a string|debug inspect print show value|#repr((a: 1, b: [x]))
f|type|type(value)||The type of a value; compare with str, int, content …|typeof kind|#type(1.5)\n#(type("a") == str)
f|eval|eval(source, mode: "code", scope: (:))||Evaluate a string as code, markup or maths|evaluate run string code|#eval("1 + 2")\n#eval("*bold*", mode: "markup")
f|read|read(path, encoding: "utf8")|read("‸")|Read a file as a string, or as bytes with encoding: none|file load open text|#read("data.json").len() bytes
f|json|json(source)|json("‸")|Load JSON data from a file path or bytes|data load parse|#let d = json("data.json")\n#d.name
f|yaml|yaml(source)|yaml("‸")|Load YAML data from a file path or bytes|data load parse yml|#yaml("data.yaml").name
f|toml|toml(source)|toml("‸")|Load TOML data from a file path or bytes|data load parse config|#toml("data.toml").name
f|csv|csv(source, delimiter: ",", row-type: array)|csv("‸")|Load CSV data as an array of rows, or dictionaries with row-type: dictionary|data load spreadsheet comma table|#let rows = csv("data.csv")\n#table(columns: rows.first().len(), ..rows.flatten())
f|xml|xml(source)|xml("‸")|Load XML data as a tree of dictionaries|data load parse html|#xml("data.xml").first().tag
f|cbor|cbor(source)|cbor(‸)|Load CBOR binary data from a file path or bytes|data load binary|#cbor(cbor.encode((a: 1))).a
f|plugin|plugin(source)|plugin("‸")|Load a WebAssembly plugin; call its functions with bytes|wasm webassembly extension|#let p = plugin("hello.wasm")
f|range|range(end) · range(start, end, step: 1)||Array of integers from start (default 0) up to but not including end|numbers sequence loop count|#range(5)\n#range(2, 10, step: 2)
f|datetime|datetime(year:, month:, day:, hour:, minute:, second:)||A date, a time, or both; datetime.today() for the current date|date time calendar|#datetime(year: 2025, month: 3, day: 14).display("[day] [month repr:long] [year]")
f|datetime.today|datetime.today(offset: auto)|datetime.today()|Today's date, set by the compiler|now current date today|#datetime.today().display()
f|duration|duration(seconds: 0, minutes: 0, hours: 0, days: 0, weeks: 0)||A span of time; subtract two datetimes to get one|time span interval difference|#duration(days: 3, hours: 2).hours()
f|rgb|rgb(hex) · rgb(red, green, blue, alpha)|rgb("#‸")|Colour from hex or RGB(A) values (0–255 or percent)|color colour hex rgba|#text(fill: rgb("#3366cc"))[blue]\n#rect(fill: rgb(255, 100, 0, 50%))
f|luma|luma(lightness, alpha)||Grey shade, from 0% black to 100% white|gray grey greyscale grayscale color|#rect(fill: luma(80%))
f|cmyk|cmyk(cyan, magenta, yellow, key)||Print colour from CMYK percentages|print color colour|#rect(fill: cmyk(0%, 50%, 100%, 0%))
f|oklab|oklab(lightness, a, b, alpha)||Colour in the perceptual Oklab space|color colour perceptual|#rect(fill: oklab(60%, 0.1, -0.1))
f|oklch|oklch(lightness, chroma, hue, alpha)||Colour by lightness, chroma and hue in Oklch|color colour perceptual hue|#rect(fill: oklch(70%, 0.15, 120deg))
f|color.hsl|color.hsl(hue, saturation, lightness, alpha)||Colour by hue, saturation and lightness|color colour hue hsl|#rect(fill: color.hsl(200deg, 80%, 50%))
f|color.hsv|color.hsv(hue, saturation, value, alpha)||Colour by hue, saturation and value|color colour hue hsv|#rect(fill: color.hsv(30deg, 90%, 90%))
f|color.mix|color.mix(..colors, space: oklab)||Mix colours, optionally weighted: (red, 30%)|blend color colour average|#rect(fill: color.mix(red, (blue, 30%)))
f|gradient.linear|gradient.linear(..stops, space: oklab, relative: auto, dir: ltr, angle: none)||Linear colour gradient, usable as a fill or stroke|gradient color fade ramp|#rect(width: 100%, fill: gradient.linear(red, blue, angle: 45deg))
f|gradient.radial|gradient.radial(..stops, space: oklab, relative: auto, center: (50%, 50%), radius: 50%, focal-center: auto, focal-radius: 0%)||Radial colour gradient from a centre outwards|gradient circle color|#circle(radius: 1cm, fill: gradient.radial(white, navy))
f|gradient.conic|gradient.conic(..stops, angle: 0deg, space: oklab, relative: auto, center: (50%, 50%))||Conic colour gradient around a centre|gradient angle wheel color|#circle(radius: 1cm, fill: gradient.conic(..color.map.rainbow))
f|tiling|tiling(size: auto, spacing: (0pt, 0pt), relative: auto)[body]|tiling(size: ‸)[]|Repeating pattern, usable as a fill or stroke|pattern texture hatch fill|#rect(width: 2cm, height: 1cm, fill: tiling(size: (5pt, 5pt))[#line(end: (5pt, 5pt))])
f|stroke|stroke(paint: auto, thickness: auto, cap: auto, join: auto, dash: auto, miter-limit: auto)||How lines are drawn: paint, thickness, dash pattern and ends|line border outline dash dotted width|#line(length: 2cm, stroke: stroke(paint: red, thickness: 2pt, dash: "dashed"))\n#rect(stroke: (paint: blue, dash: "dotted"))
f|label|label(name)||Label from a string; markup: <name>|anchor name tag id|#set heading(numbering: "1.")\n#heading[Intro] #label("intro")\nSee @intro.
f|regex|regex(regex)|regex("‸")|Regular expression for show rules and string methods|pattern regexp match|#show regex("\d+"): set text(red)\nRoom 42
f|str|str(value, base: 10)||Convert a number, label or bytes to a string|string text convert|#str(42) and #str(255, base: 16)
f|int|int(value)||Convert to an integer|integer number convert whole|#(int("42") + 1)
f|float|float(value)||Convert to a floating-point number|number decimal convert real|#(float("3.14") * 2)
f|decimal|decimal(value)||Exact decimal number, for money and such; build it from a string|money exact fixed point|#(decimal("0.1") + decimal("0.2"))
f|bytes|bytes(value)||Bytes from a string or an array of integers|binary data buffer|#bytes("hi").len()
f|version|version(..components)||Version number that compares part by part|semver release|#(version(0, 15) > version(0, 9))
f|symbol|symbol(..variants)||Symbol with named variants, like sym.arrow.r|glyph character unicode variant|#let s = symbol("x", ("bold", "𝐱"))\n#s.bold
f|sys.version|sys.version|sys.version|The Typst version compiling the document|compiler release|Typst #sys.version
f|sys.inputs|sys.inputs|sys.inputs|Values given with typst compile --input key=value|cli input arguments flags|#sys.inputs.at("mode", default: "draft")
f|calc.abs|calc.abs(value)||Absolute value of a number|absolute magnitude|#calc.abs(-5)
f|calc.pow|calc.pow(base, exponent)||Power: base to the exponent|exponent power|#calc.pow(2, 10)
f|calc.exp|calc.exp(exponent)||e to the given power|exponential e|#calc.exp(1)
f|calc.sqrt|calc.sqrt(value)||Square root|root|#calc.sqrt(16)
f|calc.root|calc.root(radicand, index)||n-th root of a number|cube root nth|#calc.root(27.0, 3)
f|calc.sin|calc.sin(angle)||Sine of an angle or a number of radians|trigonometry sine|#calc.sin(90deg)
f|calc.cos|calc.cos(angle)||Cosine of an angle or a number of radians|trigonometry cosine|#calc.cos(0deg)
f|calc.tan|calc.tan(angle)||Tangent of an angle or a number of radians|trigonometry tangent|#calc.tan(45deg)
f|calc.asin|calc.asin(value)||Arcsine, as an angle|trigonometry inverse|#calc.asin(1)
f|calc.acos|calc.acos(value)||Arccosine, as an angle|trigonometry inverse|#calc.acos(0)
f|calc.atan|calc.atan(value)||Arctangent, as an angle|trigonometry inverse|#calc.atan(1)
f|calc.atan2|calc.atan2(x, y)||Angle of the point (x, y) from the x axis|trigonometry angle|#calc.atan2(1, 1)
f|calc.log|calc.log(value, base: 10)||Logarithm, base 10 unless given|logarithm|#calc.log(100)\n#calc.log(8, base: 2)
f|calc.ln|calc.ln(value)||Natural logarithm|logarithm natural|#calc.ln(calc.e)
f|calc.fact|calc.fact(number)||Factorial|factorial|#calc.fact(5)
f|calc.perm|calc.perm(base, numbers)||Number of ordered arrangements of numbers items from base|permutations combinatorics|#calc.perm(5, 2)
f|calc.binom|calc.binom(n, k)||Binomial coefficient: ways to pick k of n|combinations choose combinatorics|#calc.binom(5, 2)
f|calc.gcd|calc.gcd(a, b)||Greatest common divisor|gcd divisor|#calc.gcd(12, 18)
f|calc.lcm|calc.lcm(a, b)||Least common multiple|lcm multiple|#calc.lcm(4, 6)
f|calc.round|calc.round(value, digits: 0)||Round to the nearest integer, or to digits decimals|round nearest|#calc.round(3.14159, digits: 2)
f|calc.floor|calc.floor(value)||Round down|floor down|#calc.floor(2.7)
f|calc.ceil|calc.ceil(value)||Round up|ceiling up|#calc.ceil(2.1)
f|calc.trunc|calc.trunc(value)||Integer part, dropping the fraction|truncate integer|#calc.trunc(-2.7)
f|calc.fract|calc.fract(value)||Fractional part|fraction decimals|#calc.fract(2.75)
f|calc.clamp|calc.clamp(value, min, max)||Keep a number between min and max|limit bound|#calc.clamp(12, 0, 10)
f|calc.min|calc.min(..values)||Smallest value|minimum least|#calc.min(3, 1, 2)
f|calc.max|calc.max(..values)||Largest value|maximum greatest|#calc.max(3, 1, 2)
f|calc.even|calc.even(value)||Whether an integer is even|parity|#calc.even(4)
f|calc.odd|calc.odd(value)||Whether an integer is odd|parity|#calc.odd(3)
f|calc.rem|calc.rem(dividend, divisor)||Remainder of a division, with the sign of the dividend|remainder modulo mod|#calc.rem(7, 3)
f|calc.rem-euclid|calc.rem-euclid(dividend, divisor)||Remainder that is never negative|modulo mod euclidean|#calc.rem-euclid(-7, 3)
f|calc.div-euclid|calc.div-euclid(dividend, divisor)||Euclidean division|integer division|#calc.div-euclid(-7, 3)
f|calc.quo|calc.quo(dividend, divisor)||Whole-number quotient of a division|integer division quotient|#calc.quo(7, 2)
f|calc.norm|calc.norm(p: 2.0, ..values)||Length of a vector, the p-norm|vector length magnitude euclidean|#calc.norm(3, 4)
f|calc.pi|calc.pi|calc.pi|The number π|pi constant|#calc.pi
m|frac|frac(num, denom, style: "vertical")||Fraction; also a/b. style: "skewed" or "horizontal"|fraction divide over|frac(1, 2) = 1/2\nfrac(a, b, style: "skewed")
m|sqrt|sqrt(radicand)||Square root|root radical|sqrt(x^2 + y^2)
m|root|root(index, radicand)||n-th root|cube root radical|root(3, x)
m|vec|vec(delim: ("(", ")"), align: center, gap: 0% + 0.2em, ..children)||Column vector|vector column|vec(1, 2, 3)\nvec(x, y, delim: "[")
m|mat|mat(delim: ("(", ")"), align: center, augment: none, gap: 0% + 0pt, row-gap: 0% + 0.2em, column-gap: 0% + 0.5em, ..rows)|mat(‸; )|Matrix; separate cells with , and rows with ;|matrix array grid|mat(1, 2; 3, 4)\nmat(1, 0; 0, 1, delim: "[", augment: #1)
m|cases|cases(delim: ("{", "}"), reverse: false, gap: 0% + 0.2em, ..children)||Case distinction with a brace; & aligns the conditions|piecewise brace conditions|f(x) = cases(1 &"if" x > 0, 0 &"otherwise")
m|binom|binom(upper, ..lower)||Binomial coefficient|choose combinations|binom(n, k)
m|abs|abs(body, size: 100% + 0pt)||Absolute value bars around an expression|absolute modulus bars|abs(x - 1)
m|norm|norm(body, size: 100% + 0pt)||Norm bars around an expression|double bars magnitude|norm(v)
m|floor|floor(body, size: 100% + 0pt)||Floor brackets|round down|floor(x / 2)
m|ceil|ceil(body, size: 100% + 0pt)||Ceiling brackets|round up|ceil(x / 2)
m|round|round(body, size: 100% + 0pt)||Rounding brackets|nearest|round(x)
m|lr|lr(body, size: 100% + 0pt)||Scale delimiters to their content|left right brackets delimiters size|lr([ sum_i x_i ], size: #150%)
m|mid|mid(body)||A delimiter in the middle that grows with the surrounding lr|middle bar delimiter|lr({ x mid(bar) x > 0 })
m|cancel|cancel(body, length: 100% + 0.3em, inverted: false, cross: false, angle: auto, stroke: 0.05em)||Strike out part of a formula|cancel strike cross out|(a cancel(b)) / cancel(b)\ncancel(x, cross: #true)
m|attach|attach(base, t: none, b: none, tl: none, bl: none, tr: none, br: none)||Attachments in every corner; also x_i and x^2|subscript superscript index limits|attach(Pi, t: alpha, b: beta, tl: 1, br: 2)
m|scripts|scripts(body)||Put attachments to the side, as sub/superscripts|attachments side|scripts(sum)_1^2
m|limits|limits(body, inline: true)||Put attachments above and below, as limits|attachments over under|limits(A)_1^2
m|op|op(text, limits: false)|op("‸")|Custom operator like lim or max, upright with proper spacing|operator function name upright|op("argmax", limits: #true)_x f(x)
m|accent|accent(base, accent, size: 100% + 0pt, dotless: true)||Put an accent on a letter: accent(a, ->)|diacritic mark hat bar|accent(a, ->)\naccent(x, macron)
m|class|class(class, body)||Space something as a given class: "normal", "binary", "relation" …|spacing kind operator relation|a class("relation", "~") b
m|stretch|stretch(body, size: 100% + 0pt)||Stretch a glyph, such as an arrow, to its attachments|arrow long extend|stretch(->)^"long label"
m|primes|primes(count)||Prime marks; also x'|prime apostrophe derivative|f^primes(#3)(x)
m|bold|bold(body)||Bold maths letters|boldface vector|bold(v) dot bold(w)
m|upright|upright(body)||Upright (roman) letters|roman non-italic|upright(d) x
m|italic|italic(body)||Italic letters|slanted|italic(2)
m|serif|serif(body)||Serif letters|roman font|serif(A)
m|sans|sans(body)||Sans-serif letters|sans serif font|sans(A)
m|mono|mono(body)||Monospaced letters|typewriter monospace|mono(x)
m|cal|cal(body)||Calligraphic letters|script calligraphy|cal(A)
m|scr|scr(body)||Roundhand script letters|script fancy|scr(L)
m|bb|bb(body)||Blackboard bold: bb(R)|double struck sets reals naturals|bb(R) "and" bb(N)
m|frak|frak(body)||Fraktur letters|gothic blackletter|frak(g)
m|display|display(body, cramped: false)||Display-size maths inside inline maths|size large|display(sum_i x_i)
m|inline|inline(body, cramped: false)||Inline-size maths inside display maths|size small text|inline(sum_i x_i)
m|script|script(body, cramped: true)||Script size, as in subscripts|size small|script(x)
m|sscript|sscript(body, cramped: true)||Second-level script size|size smaller|sscript(x)
m|overline|overline(body)||Line over an expression|bar conjugate mean|overline(z)
m|underline|underline(body)||Line under an expression|bar|underline(x)
m|overbrace|overbrace(body, annotation)||Brace over, with an optional note|brace annotation|overbrace(1 + 2 + 3, "sum")
m|underbrace|underbrace(body, annotation)||Brace under, with an optional note|brace annotation|underbrace(1 + 2 + 3, n)
m|overbracket|overbracket(body, annotation)||Square bracket over, with an optional note|bracket annotation|overbracket(a + b, x)
m|underbracket|underbracket(body, annotation)||Square bracket under, with an optional note|bracket annotation|underbracket(a + b, y)
m|hat|hat(base)||Hat accent|circumflex|hat(x)
m|tilde|tilde(base)||Tilde accent|wave|tilde(x)
m|dot|dot(base)||Dot accent, as for a time derivative|derivative|dot(x)
m|arrow|arrow(base)||Arrow accent over a vector|vector|arrow(v)
s|alpha|α||Greek alpha
s|beta|β||Greek beta
s|gamma|γ||Greek gamma
s|delta|δ||Greek delta
s|epsilon|ε||Greek epsilon
s|theta|θ||Greek theta
s|lambda|λ||Greek lambda
s|mu|μ||Greek mu
s|pi|π||Greek pi
s|sigma|σ||Greek sigma
s|phi|φ||Greek phi
s|omega|ω||Greek omega
s|Delta|Δ||Greek capital delta
s|Sigma|Σ||Greek capital sigma
s|Omega|Ω||Greek capital omega
s|infinity|∞||Infinity
s|sum|∑||Sum; sum_(i=1)^n
s|product|∏||Product
s|integral|∫||Integral; integral_a^b
s|partial|∂||Partial derivative
s|nabla|∇||Nabla
s|in|∈||Element of
s|subset|⊂||Subset
s|union|∪||Union
s|inter|∩||Intersection|sect cap
s|forall|∀||For all
s|exists|∃||There exists
s|approx|≈||Approximately equal
s|arrow.r|→||Right arrow; also ->
s|arrow.l|←||Left arrow; also <-
s|arrow.r.double|⇒||Implies; also =>
s|dots.h|…||Horizontal dots
s|dots.c|⋯||Centred dots
s|times|×||Times
s|plus.minus|±||Plus or minus
M|*strong*|*text*|*‸*|Bold text: wrap words in stars. In the middle of a word use #strong[…]|bold strong heavy|This is *bold* text.\nun#strong[believ]able
M|_emphasis_|_text_|_‸_|Italic text: wrap words in underscores. In the middle of a word use #emph[…]|italic emph emphasis slanted|This is _italic_ text.
M|= Heading|= Title, == Section, === …|= ‸|Heading: one = per level, a space, then the title, at the start of a line|header title section subsection chapter level h1 h2|= Chapter\n== Section\n=== Subsection
M|- item|- item|- ‸|Bullet list: a dash and a space; indent to nest|bullet list unordered points|- apples\n  - green ones\n- pears
M|+ item|+ item|+ ‸|Numbered list: numbers count themselves; indent to nest|numbered ordered list enumerate|+ first\n+ second\n  + second, part a
M|/ Term: description|/ Term: description|/ ‸: |Term list: a term in bold, then its description|definition glossary term|/ Ligature: two letters drawn as one\n/ Kerning: space between pairs
M|$x$|$x^2$|$‸$|Inline maths
M|$ x $|$ x^2 $|$ ‸ $|Display maths, on its own line: spaces inside the dollars
M|` + "`raw`" + `|` + "`code`" + `|` + "`‸`" + `|Verbatim text
M|` + "```lang" + `|` + "```lang … ```" + `|` + "```‸\n```" + `|Code block, highlighted for lang
M|*_bold italic_*|*_text_*|*_‸_*|Bold and italic together: stars outside, underscores inside|bold italic both strong emphasis|*_Both at once_*
M|https://…|https://example.com||Web addresses become links by themselves; #link gives them other words|url link hyperlink web address|Visit https://typst.app\nor #link("https://typst.app")[the Typst site].
M|"quotes"|"text" and 'text'||Straight quotes turn into curly ones for the document's language|smart quotes typographic apostrophe|"Hello," she said. It's done.
M|blank line|(an empty line)||A blank line starts a new paragraph|paragraph break new paragraph|First paragraph.\n\nSecond paragraph.
H|Number headings|set heading(numbering: "1.")|#set heading(numbering: "1.1")‸|Number every heading: 1, 1.1, 1.1.1 … Patterns: "1.", "1.a", "I.", "A."|numbering numbered sections header chapter|#set heading(numbering: "1.a.")\n= Introduction\n== Detail
H|Style headings|show heading: set text(…)|#show heading: set text(fill: ‸)|Change how every heading looks, or just one level with heading.where(level: 1)|header colour color font size style level|#show heading: set text(fill: navy)\n#show heading.where(level: 1): set text(size: 20pt)
H|Font|set text(font: "…")|#set text(font: "‸")|Typeface for the whole document. typst fonts lists the installed ones|typeface family serif sans font|#set text(font: "New Computer Modern")
H|Font size|set text(size: …)|#set text(size: ‸pt)|Base size for the document; #text(size:)[…] for one passage|size bigger smaller larger pt points|#set text(size: 11pt)\n#text(size: 18pt)[Large words]
H|Text colour|text(fill: …)[…]|#text(fill: ‸)[]|Colour words: named colours (red, blue, navy, maroon…), rgb("#…") or luma(…)|color colour red blue fill paint|#text(fill: red)[Warning]\n#text(fill: rgb("#3366cc"))[Custom colour]
H|Font weight|text(weight: …)[…]|#text(weight: "‸")[]|From "thin" to "black": "light", "regular", "medium", "semibold", "bold", or 100 to 900|weight bold light semibold thickness|#text(weight: "semibold")[Semibold]\n#text(weight: 300)[Light]
H|Style bold or italic|show strong: set text(…)|#show strong: set text(fill: ‸)|Change how all *bold* (strong) or _italic_ (emph) text looks|bold italic colour style emphasis|#show strong: set text(fill: maroon)\n#show emph: set text(fill: gray)
H|Center text|align(center)[…]|#align(center)[‸]|Centre a block of content; also left, right, top, bottom|center centre align middle alignment|#align(center)[A centred title]\n#align(right)[signed, me]
H|Justify paragraphs|set par(justify: true)|#set par(justify: true)‸|Straight right edges for every paragraph|justify justified alignment edges|#set par(justify: true)
H|Line spacing|set par(leading: …)|#set par(leading: ‸em)|Space between the lines of a paragraph (0.65em by default)|line spacing leading height double|#set par(leading: 0.9em)
H|Paragraph spacing|set par(spacing: …)|#set par(spacing: ‸em)|Space between paragraphs|paragraph gap space between|#set par(spacing: 1.2em)
H|Paragraph indent|set par(first-line-indent: …)|#set par(first-line-indent: ‸em)|Indent the first line of each paragraph, book style|indent indentation first line|#set par(first-line-indent: 1.5em)
H|Language|set text(lang: "…")|#set text(lang: "‸")|Hyphenation, quotes and words like "Figure" follow the language: "en", "fr", "de"…|language hyphenation locale french english german|#set text(lang: "fr")
M|<label>|<name>|<‸>|Label the element before it, for @references
M|@ref|@label|@‸|Reference to a label, or citation of a bibliography key
M|\|\ at the end of a line||Line break without a new paragraph|line break newline|First line \\\nsecond line, same paragraph
M|~|a~b||Non-breaking space: the two sides stay on one line|nbsp non breaking space|10~km and Dr.~Smith
M|--|-- and ---||En dash (ranges) and em dash (breaks in a sentence)|dash endash emdash hyphen|pages 3--5\nwait---what?
M|...|...||Ellipsis|dots|And then...
M|// comment|// comment, /* block */|// ‸|Comment, left out of the output|comment note hide|// a note to self\n/* a longer\n   comment */
M|#|#expr|#‸|Embed code in markup: #name, #f(x), #{ … }, #[ … ]
M|\#|\# \* \$ \_|\‸|Escape a character so it is just text|escape literal backslash|Costs \$5 and uses a \#hashtag
M|[[link]]|[[Note]] · [[Note#Heading]]|[[‸]]|Wiki link to a note in content/; a bar inside gives other link text; dashed when the note doesn't exist
M|+++|+++ title = "…" +++||TOML front matter: title, date, draft, description, taxonomies…`

var tyDocs = func() []*tyDoc {
	var out []*tyDoc
	for _, ln := range strings.Split(tyTable+"\n"+tyMore, "\n") {
		f := strings.SplitN(ln, "|", 7)
		if len(f) < 5 || len(f[0]) != 1 {
			continue
		}
		f = append(f, "", "")
		nl := func(s string) string { return strings.ReplaceAll(s, `\n`, "\n") }
		out = append(out, &tyDoc{kind: f[0][0], name: f[1], sig: f[2], ins: nl(f[3]), doc: f[4], also: f[5], ex: nl(f[6])})
	}
	seen := map[string]bool{}
	for _, d := range out {
		seen[string(d.kind)+d.name] = true
	}
	for _, d := range moreDocs() { // what is written out by hand above comes first
		if !seen[string(d.kind)+d.name] {
			out = append(out, d)
		}
	}
	return out
}()

var tyIndex = func() map[string][]*tyDoc {
	m := map[string][]*tyDoc{}
	for _, d := range tyDocs {
		if d.kind != 'M' && d.kind != 'H' {
			m[d.name] = append(m[d.name], d)
		}
	}
	return m
}()

func lookupDoc(name string, math bool) *tyDoc {
	var hit *tyDoc
	for _, d := range tyIndex[name] {
		if (d.kind == 'm' || d.kind == 's') == math {
			return d
		}
		hit = d
	}
	return hit
}

// findDoc is lookupDoc that also knows the functions this file defines or imports.
func (e *Editor) findDoc(name string, math bool) *tyDoc {
	if d := lookupDoc(name, math); d != nil {
		return d
	}
	for _, d := range e.localDocs() {
		if d.name == name {
			return d
		}
	}
	return nil
}

func markupDoc(name string) *tyDoc {
	for _, d := range tyDocs {
		if d.kind == 'M' && d.name == name {
			return d
		}
	}
	return nil
}

func isCodeStyle(s uint8) bool {
	switch s {
	case sKeyword, sFunc, sIdent, sParam, sString, sNumber, sConst, sType, sOp, sPunct, sDef, sField, sHash, sCBrk,
		sUserFn, sCtl, sModule, sUnit, sParDef, sPath:
		return true
	}
	return false
}

func isMathStyle(s uint8) bool { return s >= sMath && s <= sMathVar }

func (e *Editor) styleAt(p Pos) (uint8, rune, bool) {
	e.lexTo(p.L)
	l := e.lines[p.L]
	c := p.C
	if c >= len(l.r) || (c > 0 && unicode.IsSpace(l.r[c])) {
		c--
	}
	if c < 0 || c >= len(l.sty) {
		return 0, 0, false
	}
	return l.sty[c], l.r[c], true
}

func (e *Editor) modeAt(p Pos) byte {
	e.lexTo(p.L)
	r := e.lines[p.L].r[:p.C]
	in := e.states[p.L]
	if in == "^" {
		if strings.TrimSpace(string(e.lines[p.L].r)) == "+++" {
			return 'x'
		}
		in = ""
	}
	x := &lexer{r: r, sty: make([]uint8, len(r)), n: len(r), wiki: e.wiki, st: []byte(in)}
	if t := x.top(); t == 0 || t == '[' {
		x.lineStart()
	}
	for x.i < x.n {
		x.step()
	}
	if n := len(x.sty); n > 0 && x.sty[n-1] == sComment || n >= 2 && r[n-1] == '/' && r[n-2] == '/' {
		return 'x' // in a comment, whatever surrounds it
	}
	switch t := x.top(); {
	case t == '"' || t == 'c' || t >= 0x80 || t == 't' || t == 'A':
		return 'x'
	case x.codeTop():
		return 'c'
	case t == '$':
		return 'm'
	}
	if n := len(r); n >= 2 && r[n-1] == '/' && r[n-2] == '/' || slices.Contains(x.sty, sComment) && x.sty[len(x.sty)-1] == sComment {
		return 'x'
	}
	return 'k'
}

func (e *Editor) inCode(p Pos) bool { return e.modeAt(p) == 'c' }

func identBack(line []rune, i int) int {
	for i > 0 && (isIdCont(line[i-1]) || line[i-1] == '.' || line[i-1] == '-') {
		i--
	}
	return i
}

var paramRe = regexp.MustCompile(`^\s*([a-z][\w-]*)\s*:`)

func argScan(s string) (map[string]bool, int) {
	used, pos := map[string]bool{}, 0
	depth, from, inStr, esc := 0, 0, false, false
	arg := func(a string, done bool) {
		if m := paramRe.FindStringSubmatch(a); m != nil {
			used[m[1]] = true
		} else if done && strings.TrimSpace(a) != "" {
			pos++
		}
	}
	for i, c := range s {
		switch {
		case inStr:
			inStr = esc || c != '"'
			esc = !esc && c == '\\'
		case c == '"':
			inStr = true
		case c == '(' || c == '[' || c == '{':
			depth++
		case c == ')' || c == ']' || c == '}':
			depth--
		case c == ',' && depth == 0:
			arg(s[from:i], true)
			from = i + 1
		}
	}
	arg(s[from:], false)
	return used, pos
}

type callCtx struct {
	name  string          // the function, as written: text, table.cell, my-fn
	open  Pos             // its "("
	key   bool            // at the start of an argument: a parameter name fits here
	param string          // in the value of this named argument
	used  map[string]bool // named arguments already given
	pos   int             // positional arguments before this one
}

func (e *Editor) callAt(p Pos) (callCtx, bool) {
	e.lexTo(p.L)
	var c callCtx
	depth := 0
	last := rune(0) // the nearest significant code character before p
	var lastPos Pos
	for L, n := p.L, 0; L >= 0 && n < 60; L, n = L-1, n+1 {
		r, sty := e.lines[L].r, e.lines[L].sty
		i := len(r)
		if L == p.L {
			i = min(p.C, len(r))
		}
		for i--; i >= 0; i-- {
			ch := r[i]
			st := sText
			if i < len(sty) {
				st = sty[i]
			}
			if st == sComment || st == sString || st == sPath || st == sRaw || st == sRawDelim || st == sRawLang || st == sText || st == sCText || st == sEsc ||
				st == sWiki || st == sWikiBad { // the last two: a #wikipedia("title") once it is known
				continue
			}
			if ch == ' ' || ch == '\t' {
				continue
			}
			if last == 0 && depth == 0 {
				last, lastPos = ch, Pos{L, i}
			}
			if st != sPunct && st != sCBrk {
				continue
			}
			switch ch {
			case ')', ']', '}':
				depth++
			case '(', '[', '{':
				if depth > 0 {
					depth--
					continue
				}
				if ch != '(' {
					return c, false // in a content or code block, not an argument list
				}
				a := identBack(r, i)
				c.name, c.open = strings.Trim(string(r[a:i]), "#."), Pos{L, i}
				if c.name == "" {
					return c, false // a plain parenthesised expression or array
				}
				c.key = last == '(' || last == ',' || last == 0
				if last == ':' { // the name before this colon is the parameter being given
					lr := e.lines[lastPos.L].r
					z := lastPos.C
					for z > 0 && lr[z-1] == ' ' {
						z--
					}
					c.param = string(lr[identBack(lr, z):z])
				}
				c.used, c.pos = argScan(e.text(Pos{L, i + 1}, p))
				return c, true
			}
		}
	}
	return c, false
}

func (e *Editor) contextDoc() *tyDoc {
	if e.lang == 'm' {
		return e.mdContextDoc()
	}
	if e.hasSel || e.lang != 't' {
		return nil
	}
	st, r, ok := e.styleAt(e.cur)
	if !ok {
		return nil
	}
	line := e.lines[e.cur.L].r
	has := func(s string) bool { return strings.Contains(string(line), s) }
	name := ""
	switch st {
	case sStrong:
		name = "*strong*"
	case sStrongEmph:
		name = "*_bold italic_*"
	case sEmph:
		name = "_emphasis_"
	case sHead1, sHead2, sHead3:
		name = "= Heading"
	case sMarker:
		name = map[rune]string{'=': "= Heading", '-': "- item", '+': "+ item", '/': "/ Term: description", '*': "*strong*", '_': "_emphasis_", '#': "[[link]]", ':': "/ Term: description", '\\': "\\"}[r]
		if name == "" && (unicode.IsDigit(r) || r == '.') {
			name = "+ item"
		}
	case sDef:
		if !e.inCode(e.cur) {
			name = "/ Term: description"
		}
	case sRaw, sRawDelim, sRawLang:
		name = "`raw`"
		if has("```") {
			name = "```lang"
		}
	case sMathD:
		name = "$x$"
	case sLabel:
		name = "<label>"
	case sRef:
		name = "@ref"
	case sEsc:
		name = "\\#"
	case sComment:
		name = "// comment"
	case sWiki, sWikiBad, sWikiText:
		if m, _ := e.wpInfo(); m == "" {
			name = "[[link]]"
		}
	case sTKey, sTKeyU, sTDelim, sTStr, sTNum, sTDate, sTBool:
		name = "+++"
	case sOp:
		switch {
		case r == '~':
			name = "~"
		case r == '-' && has("--"):
			name = "--"
		case r == '.' && has("..."):
			name = "..."
		case r == '\\':
			name = "\\"
		}
	case sPunct:
		if r == '[' || r == ']' || r == '|' {
			if has("[[") && has("]]") {
				name = "[[link]]"
			}
		}
	}
	if name != "" {
		return markupDoc(name)
	}
	if !isCodeStyle(st) && !isMathStyle(st) {
		return nil
	}
	math := isMathStyle(st)
	if st == sFunc || st == sIdent || st == sKeyword || st == sConst || st == sType || st == sUserFn || st == sCtl || st == sModule || math {
		z := e.cur.C
		for z < len(line) && (isIdCont(line[z]) || line[z] == '.' || line[z] == '-') {
			z++
		}
		if d := e.findDoc(strings.Trim(string(line[identBack(line, e.cur.C):z]), ".-"), math); d != nil {
			return d
		}
	}
	if c, ok := e.callAt(e.cur); ok { // inside a call, maybe opened lines above: what does it take?
		return e.findDoc(c.name, math)
	}
	return nil
}
