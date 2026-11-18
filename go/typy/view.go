package main

import (
	"bytes"
	"encoding/base64"
	"fmt"
	"html"
	"image"
	"image/draw"
	_ "image/gif"
	"image/jpeg"
	"image/png"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
)

const (
	vEdit  = iota // the source, centred
	vSplit        // source and rendering side by side
	vRead         // the rendering, centred
)

var viewNames = []string{"edit", "split", "read"}

// viewMode is the view in effect: only Markdown has one, and a split needs room.
func (e *Editor) viewMode() int {
	if e.lang != 'm' || e.view == vSplit && e.W < 80 {
		return vEdit
	}
	return e.view
}

func (e *Editor) setView(v int) {
	if e.lang != 'm' {
		e.setMsg("the rendered view is for Markdown")
		return
	}
	if v == vRead && e.view != vRead { // start reading where the source is
		e.pvL, e.pvK, e.pvCur = e.topL, 0, e.cur
	}
	if e.view == vRead && v != vRead && !e.pvShows(e.cur.L) {
		e.cur, e.hasSel = Pos{e.pvL, 0}, false // and go on writing where the reading stopped
	}
	e.view, e.prev = v, nil
	if e.helpBack < 0 {
		e.saveConfig()
	}
	switch {
	case v == vSplit && e.W < 80:
		e.setMsg("the window is too narrow to split: reading is M-p again")
	case v == vRead:
		e.setMsg("reading · ↑↓ space scroll · click a link to follow it · Esc writes again")
	default:
		e.setMsg("view: %s", viewNames[v])
	}
}

// pvShows reports whether the reading view has line L on screen.
func (e *Editor) pvShows(L int) bool {
	return slices.ContainsFunc(e.pvScreen, func(r pvRow) bool { return r.ok && r.L == L })
}

type pvBuf struct {
	r  []rune
	st []uint8
	fl []uint8
	lk []uint16
}

func (b *pvBuf) add(r rune, st, fl uint8, lk uint16) {
	b.r, b.st, b.fl, b.lk = append(b.r, r), append(b.st, st), append(b.fl, fl), append(b.lk, lk)
}

func (b *pvBuf) str(s string, st, fl uint8) {
	for _, r := range s {
		b.add(r, st, fl, 0)
	}
}

func (b *pvBuf) cat(o *pvBuf, a, z int) {
	b.r, b.st, b.fl, b.lk = append(b.r, o.r[a:z]...), append(b.st, o.st[a:z]...), append(b.fl, o.fl[a:z]...), append(b.lk, o.lk[a:z]...)
}

func (b *pvBuf) width() int {
	w := 0
	for _, r := range b.r {
		w += runeWidth(r)
	}
	return w
}

// pvRow is one row of the rendered view.
type pvRow struct {
	pvBuf
	L    int   // the source line it shows
	ok   bool  // there is something on this row
	bg   uint8 // 1: tinted from edge to edge, as code is
	box  int   // 1 + the cell of a task's checkbox
	img  *pvImage
	imgK int // which row of the image this is,
	imgN int // of how many,
	imgW int // and how many cells wide the image is
}

func pvWrap(b *pvBuf, w int, first, hang *pvBuf, at func(int) int) []pvRow {
	var rows []pvRow
	start := 0
	for i := 0; i <= len(b.r); i++ {
		if i < len(b.r) && b.r[i] != '\n' {
			continue
		}
		pre, seg := first, start
		for _, a := range append(wrapLine(b.r[start:i], max(w-first.width(), 8)), -1)[1:] {
			z := i
			if a >= 0 {
				z = seg + a
			}
			row := pvRow{L: at(start), ok: true}
			row.cat(pre, 0, len(pre.r))
			row.cat(b, start, z)
			rows = append(rows, row)
			start, pre = z, hang
		}
		start = i + 1
	}
	return rows
}

var (
	mdImageRe  = regexp.MustCompile(`^\[?!\[([^\]]*)\]\(\s*<?([^)\s>]+)>?[^)]*\)(?:\]\([^)]*\))?\s*$`)
	mdEmbedRe  = regexp.MustCompile(`^!\[\[([^\]|]+\.\w+)(?:\|(\d+)[^\]]*)?\]\]\s*$`)
	mdHTMLImg  = regexp.MustCompile(`(?i)<img[^>]*?\ssrc=["']?([^"' >]+)`)
	mdHTMLAttr = regexp.MustCompile(`(?i)\s(width|alt)=["']?([^"' >]+)`)
)

func (e *Editor) pvBlock(L, w int) (rows []pvRow, a, z int) {
	e.lexTo(L)
	a, z = L, L
	for a > 0 && L-a < 400 && e.lines[a].md.cont && e.lines[a].md.kind == mkPara {
		a--
	}
	for z+1 < len(e.lines) && z-L < 400 {
		e.lexTo(z + 1)
		if n := e.lines[z+1]; !n.md.cont || n.md.kind != mkPara {
			break
		}
		z++
	}
	l := e.lines[a]
	if l.md.kind != mkPara {
		z = a
	}
	one := func(b *pvBuf) pvRow {
		row := pvRow{L: a, ok: true}
		row.cat(b, 0, len(b.r))
		return row
	}
	line := func(int) int { return a }
	pfx := min(int(l.md.pfx), len(l.r))
	first, hang, box := e.pvPrefix(l)
	wrap := func(b *pvBuf) []pvRow {
		rs := pvWrap(b, w, first, hang, line)
		if len(rs) > 0 && box > 0 {
			rs[0].box = box
		}
		return rs
	}
	rule := func(c string) pvRow {
		var b pvBuf
		b.cat(first, 0, len(first.r))
		b.str(strings.Repeat(c, max(w-first.width(), 0)), sRule, 0)
		return one(&b)
	}
	switch l.md.kind {
	case mkHidden:
	case mkBlank:
		if a == 0 || e.lines[a-1].md.kind != mkBlank {
			rows = []pvRow{one(first)}
		}
	case mkFrontD, mkRule:
		rows = []pvRow{rule("─")}
	case mkFront, mkHTML:
		if m := mdHTMLImg.FindStringSubmatch(string(l.r)); m != nil && l.md.kind == mkHTML {
			alt, hint := "", 0
			for _, at := range mdHTMLAttr.FindAllStringSubmatch(string(l.r), -1) {
				if strings.EqualFold(at[1], "alt") {
					alt = at[2]
				} else {
					fmt.Sscanf(at[2], "%d", &hint)
				}
			}
			return e.pvImageRows(m[1], alt, hint, w, a, first), a, z
		}
		var b pvBuf
		for i, r := range l.r {
			b.add(r, l.sty[i], 0, 0)
		}
		rows = wrap(&b)
	case mkFence:
		var b pvBuf
		if mdStateOf(l.out).kind == 'F' { // the opening fence names the language
			b.str(" "+strings.TrimSpace(strings.TrimLeft(string(l.r[pfx:]), "`~")), sRawLang, 0)
		}
		rows = wrap(&b)
		for i := range rows {
			rows[i].bg = 1
		}
	case mkCode:
		var b pvBuf
		b.add(' ', sText, 0, 0)
		for i := pfx; i < len(l.r); i++ {
			if l.r[i] == '\t' {
				b.str("    ", sText, 0)
			} else {
				b.add(l.r[i], l.sty[i], 0, 0)
			}
		}
		hang2 := *hang
		hang2.add(' ', sText, 0, 0)
		rows = pvWrap(&b, w-1, first, &hang2, line)
		for i := range rows {
			rows[i].bg = 1
		}
	case mkMath:
		var b pvBuf
		b.str("  ", sText, 0)
		e.pvInline(&b, a, pfx, len(l.r))
		if len(b.r) > 2 {
			rows = wrap(&b)
		}
	case mkTHead, mkTDelim, mkTRow:
		rows = e.pvTableRow(a, w, first)
	case mkHead:
		var b pvBuf
		e.pvInline(&b, a, pfx, len(l.r))
		for i := range b.fl {
			b.fl[i] |= fBold
		}
		rows = wrap(&b)
		if l.md.lvl == 1 {
			rows = append(rows, rule("━"))
		} else if l.md.lvl == 2 {
			rows = append(rows, rule("─"))
		}
	default:
		text := strings.TrimSpace(string(l.r[pfx:]))
		if m := mdImageRe.FindStringSubmatch(text); m != nil && a == z {
			return e.pvImageRows(m[2], m[1], 0, w, a, first), a, z
		}
		if m := mdEmbedRe.FindStringSubmatch(text); m != nil && a == z && e.mdX&xWiki != 0 && slices.Contains(imageExts, strings.ToLower(filepath.Ext(m[1]))) {
			hint := 0
			fmt.Sscanf(m[2], "%d", &hint)
			return e.pvImageRows(m[1], "", hint, w, a, first), a, z
		}
		var b pvBuf
		var starts []int // where each line's text begins in b
		if l.md.lvl == 1 && l.md.call > 0 {
			c := mdCallouts[l.md.call-1]
			b.str(c.glyph+" ", calloutStyle(l.md.call), fBold)
			if strings.TrimSpace(mdVisible(l, pfx)) == "" {
				b.str(strings.ToUpper(c.name[:1])+c.name[1:], calloutStyle(l.md.call), fBold)
			}
		}
		for k := a; k <= z; k++ {
			lk := e.lines[k]
			if k > a {
				if hard := len(lk.r) > 0 && e.mdX&xBreaks != 0 || mdHardBreak(e.lines[k-1].r); hard {
					b.add('\n', sText, 0, 0)
				} else if n := len(b.r); n > 0 && b.r[n-1] != ' ' {
					b.add(' ', sText, 0, 0)
				}
			}
			starts = append(starts, len(b.r))
			e.pvInline(&b, k, min(int(lk.md.pfx), len(lk.r)), len(lk.r))
		}
		line = func(i int) int {
			k := 0
			for k+1 < len(starts) && starts[k+1] <= i {
				k++
			}
			return a + k
		}
		rows = wrap(&b)
	}
	return rows, a, z
}

// mdHardBreak: the line ends with two spaces or a backslash, a line break.
func mdHardBreak(r []rune) bool {
	n := len(r)
	return n > 2 && (r[n-1] == ' ' && r[n-2] == ' ' || r[n-1] == '\\')
}

// calloutStyle is a style of the colour of a callout.
func calloutStyle(call uint8) uint8 {
	if call == 0 {
		return sQuoteBar
	}
	return map[string]uint8{"r": sDel, "o": sTask, "y": sFoot, "g": sTaskDone, "c": sHead2, "b": sLinkText, "p": sTag, "m": sQuoteBar}[mdCallouts[call-1].col]
}

func (e *Editor) pvPrefix(l *Line) (first, hang *pvBuf, box int) {
	first, hang = &pvBuf{}, &pvBuf{}
	bullets := []rune("•◦▪")
	end := min(int(l.md.pfx), len(l.r))
	depth := len(mdStateOf(l.out).lists) // of the first marker on the line: each one opens a list
	for i := 0; i < end; i++ {
		if l.sty[i] == sMarker && (i == 0 || l.sty[i-1] != sMarker) {
			depth--
		}
	}
	for i := 0; i < end; i++ {
		c, s := l.r[i], l.sty[i]
		if l.fl[i]&fHide != 0 {
			continue
		}
		n := len(first.r)
		switch {
		case s == sQuoteBar:
			first.add('▎', calloutStyle(l.md.call), 0, 0)
			hang.add('▎', calloutStyle(l.md.call), 0, 0)
			continue
		case s == sMarker && strings.ContainsRune("-*+", c):
			depth++
			if i+2 < end && (l.sty[i+2] == sTask || l.sty[i+2] == sTaskDone) {
				i++ // a task's box is its bullet
				continue
			}
			first.add(bullets[max(depth-1, 0)%3], sMarker, 0, 0)
		case s == sTask || s == sTaskDone:
			box = n + 1
			first.add(map[bool]rune{true: '☐', false: '☑'}[s == sTask], s, 0, 0)
			i += 2
		case c == '\t':
			first.str("    ", sText, 0)
		case s == sFoot && c == '^':
		default:
			first.add(c, s, 0, 0)
		}
		for range first.width() - hang.width() {
			hang.add(' ', sText, 0, 0)
		}
	}
	return first, hang, box
}

// LaTeX the view shows as the symbol it stands for
var texSyms = func() map[string]string {
	m := map[string]string{}
	f := strings.Fields(`alpha α beta β gamma γ delta δ epsilon ε varepsilon ε zeta ζ eta η theta θ iota ι kappa κ lambda λ mu μ nu ν xi ξ pi π rho ρ
sigma σ tau τ upsilon υ phi φ varphi φ chi χ psi ψ omega ω Gamma Γ Delta Δ Theta Θ Lambda Λ Xi Ξ Pi Π Sigma Σ Phi Φ Psi Ψ Omega Ω
times × cdot · div ÷ pm ± mp ∓ leq ≤ le ≤ geq ≥ ge ≥ neq ≠ ne ≠ approx ≈ equiv ≡ sim ∼ propto ∝ infty ∞ sum ∑ prod ∏ int ∫ oint ∮
partial ∂ nabla ∇ in ∈ notin ∉ subset ⊂ subseteq ⊆ supset ⊃ supseteq ⊇ cup ∪ cap ∩ emptyset ∅ forall ∀ exists ∃ neg ¬ land ∧ lor ∨
to → rightarrow → leftarrow ← leftrightarrow ↔ Rightarrow ⇒ Leftarrow ⇐ Leftrightarrow ⇔ mapsto ↦ implies ⟹ iff ⟺ uparrow ↑ downarrow ↓
ldots … cdots ⋯ dots … sqrt √ angle ∠ perp ⊥ parallel ∥ circ ∘ bullet • star ⋆ oplus ⊕ otimes ⊗ langle ⟨ rangle ⟩ ell ℓ hbar ℏ Re ℜ Im ℑ
aleph ℵ degree ° prime ′ quad \u2003 qquad \u2003\u2003 left . right . , \u2009 ; \u2009 ! . mid ∣ setminus ∖ therefore ∴ because ∵ cong ≅ ll ≪ gg ≫`)
	for i := 0; i+1 < len(f); i += 2 {
		m[f[i]] = strings.Trim(f[i+1], ".")
	}
	return m
}()

var (
	texSup = map[rune]rune{'0': '⁰', '1': '¹', '2': '²', '3': '³', '4': '⁴', '5': '⁵', '6': '⁶', '7': '⁷', '8': '⁸', '9': '⁹', '+': '⁺', '-': '⁻', '=': '⁼', '(': '⁽', ')': '⁾', 'n': 'ⁿ', 'i': 'ⁱ'}
	texSub = map[rune]rune{'0': '₀', '1': '₁', '2': '₂', '3': '₃', '4': '₄', '5': '₅', '6': '₆', '7': '₇', '8': '₈', '9': '₉', '+': '₊', '-': '₋', '=': '₌', '(': '₍', ')': '₎',
		'a': 'ₐ', 'e': 'ₑ', 'o': 'ₒ', 'x': 'ₓ', 'i': 'ᵢ', 'j': 'ⱼ', 'n': 'ₙ', 'k': 'ₖ', 'm': 'ₘ', 't': 'ₜ'}
)

func (e *Editor) pvInline(b *pvBuf, L, a, z int) {
	l := e.lines[L]
	r, sty, fl := l.r, l.sty, l.fl
	z = min(z, len(r))
	linkEnd, link := -1, uint16(0)
	for i := a; i < z; i++ {
		s, f := sty[i], fl[i]
		if f&fHide != 0 {
			if r[i] == '<' && i+2 < z && (r[i+1] == 'b' || r[i+1] == 'B') && (r[i+2] == 'r' || r[i+2] == 'R') {
				b.add('\n', sText, 0, 0)
			}
			continue
		}
		if f&fLink == 0 {
			link = 0
		} else if i >= linkEnd {
			var t string
			t, linkEnd = e.pvTarget(l, i)
			link = 0
			if t != "" {
				e.pvLinks = append(e.pvLinks, t)
				link = uint16(min(len(e.pvLinks), 60000))
			}
		}
		switch {
		case s == sEsc && r[i] == '&':
			k := i
			for k < z && sty[k] == sEsc && r[k] != ';' {
				k++
			}
			b.str(html.UnescapeString(string(r[i:min(k+1, z)])), sText, f)
			i = k
		case s == sEsc && r[i] == ':':
			k := i + 1
			for k < z && r[k] != ':' {
				k++
			}
			b.str(mdEmoji[string(r[i+1:k])], sText, 0)
			i = k
		case s == sFoot && r[i] == '^':
		case s == sMathFn && r[i] == '\\':
			k := i + 1
			for k < z && sty[k] == sMathFn && r[k] != '\\' {
				k++
			}
			if g, ok := texSyms[string(r[i+1:k])]; ok {
				b.str(g, sMath, 0)
				if g == "" && k < z && r[k] == ' ' {
					k++
				}
			} else {
				b.str(string(r[i:k]), sMathFn, 0)
			}
			i = k - 1
		case s == sMathOp && (r[i] == '^' || r[i] == '_') && i+1 < z:
			tab := texSup
			if r[i] == '_' {
				tab = texSub
			}
			k, end, next := i+1, i+2, i+2 // the group written small, and where the line goes on
			if r[k] == '{' {
				if c := runeIndex(r[k:z], '}'); c > 1 {
					k, end, next = k+1, k+c, k+c+1
				}
			}
			var out []rune
			for _, c := range r[k:end] {
				if tab[c] == 0 {
					out = nil
					break
				}
				out = append(out, tab[c])
			}
			if out == nil {
				b.add(r[i], s, f, link)
				break
			}
			b.str(string(out), sMath, 0)
			i = next - 1
		case r[i] == '\t':
			b.str("    ", s, f)
		default:
			b.add(r[i], s, f, link)
		}
	}
}

// pvTarget is what the link around l.r[i] points at, and where its text ends.
func (e *Editor) pvTarget(l *Line, i int) (string, int) {
	r, sty, fl := l.r, l.sty, l.fl
	end := i
	for end < len(r) && fl[end]&fLink != 0 {
		end++
	}
	switch sty[i] {
	case sWiki, sWikiBad, sWikiText:
		a := i
		for a > 1 && !(r[a-1] == '[' && r[a-2] == '[') {
			a--
		}
		z := findRunes(r, a, "]]")
		if z < 0 {
			return "", end
		}
		t, _, _ := strings.Cut(string(r[a:z]), "|")
		return "wiki:" + t, z
	case sLink:
		z := i
		for z < len(r) && sty[z] == sLink {
			z++
		}
		return string(r[i:z]), z
	}
	j := i // the ] that ends the text
	for j < len(r) && !(r[j] == ']' && fl[j]&fHide != 0 && sty[j] == sPunct) {
		j++
	}
	label := ""
	switch {
	case j+1 < len(r) && r[j+1] == '(':
		k := j + 2
		for k < len(r) && sty[k] != sLink && r[k] != ')' {
			k++
		}
		a := k
		for k < len(r) && sty[k] == sLink {
			k++
		}
		return strings.Trim(string(r[a:k]), "<>"), j
	case j+1 < len(r) && r[j+1] == '[':
		if k := findRunes(r, j+2, "]"); k > j+2 {
			label = string(r[j+2 : k])
		}
	}
	if label == "" { // [text][] and [text]: the text is the label
		a := i
		for a > 0 && !(r[a-1] == '[' && fl[a-1]&fHide != 0) {
			a--
		}
		label = string(r[a:min(j, len(r))])
	}
	return e.mdContext().refs[mdLabel(label)], j
}

// pvTable is how the columns of a table are laid out.
type pvTable struct {
	a, z int
	w    []int
	al   []byte
	bare bool // the header row is empty
}

// pvCells renders the cells of table row L.
func (e *Editor) pvCells(L int) []*pvBuf {
	l := e.lines[L]
	var out []*pvBuf
	for _, c := range mdCells(l.r, int(l.md.pfx)) {
		a, z := c[0], c[1]
		for a < z && l.r[a] == ' ' {
			a++
		}
		for z > a && l.r[z-1] == ' ' {
			z--
		}
		b := &pvBuf{}
		e.pvInline(b, L, a, z)
		out = append(out, b)
	}
	return out
}

func (e *Editor) pvTableAt(L, w int) *pvTable {
	if t := e.pvTabs[L]; t != nil {
		return t
	}
	a, z, _ := e.mdTable(L)
	t := &pvTable{a: a, z: z, bare: true}
	for k := a; k <= z && k < a+300; k++ {
		l := e.lines[k]
		if l.md.kind == mkTDelim {
			for i, c := range mdCells(l.r, int(l.md.pfx)) {
				for len(t.al) <= i {
					t.al = append(t.al, 0)
				}
				t.al[i] = mdAlign(string(l.r[c[0]:c[1]]))
			}
			continue
		}
		for i, c := range e.pvCells(k) {
			for len(t.w) <= i {
				t.w = append(t.w, 3)
			}
			t.w[i] = max(t.w[i], c.width())
			t.bare = t.bare && (l.md.kind != mkTHead || c.width() == 0)
		}
	}
	total := func() int {
		n := 3 * (len(t.w) - 1)
		for _, c := range t.w {
			n += c
		}
		return n
	}
	for total() > w {
		big := 0
		for i, c := range t.w {
			if c > t.w[big] {
				big = i
			}
		}
		if t.w[big] <= 3 {
			break
		}
		t.w[big]--
	}
	for len(t.al) < len(t.w) {
		t.al = append(t.al, 0)
	}
	if e.pvTabs == nil {
		e.pvTabs = map[int]*pvTable{}
	}
	for k := a; k <= z; k++ {
		e.pvTabs[k] = t
	}
	return t
}

func (e *Editor) pvTableRow(L, w int, first *pvBuf) []pvRow {
	l := e.lines[L]
	t := e.pvTableAt(L, w-first.width())
	if t.bare && l.md.kind != mkTRow {
		return nil // a header with nothing in it: just the rows
	}
	if l.md.kind == mkTDelim {
		row := pvRow{L: L, ok: true}
		row.cat(first, 0, len(first.r))
		for i, c := range t.w {
			if i > 0 {
				row.str("─┼─", sRule, 0)
			}
			row.str(strings.Repeat("─", c), sRule, 0)
		}
		return []pvRow{row}
	}
	cells := e.pvCells(L)
	wrapped := make([][]pvRow, len(t.w))
	height := 1
	none := &pvBuf{}
	for i := range t.w {
		if i < len(cells) {
			wrapped[i] = pvWrap(cells[i], t.w[i], none, none, func(int) int { return L })
			height = max(height, len(wrapped[i]))
		}
	}
	var rows []pvRow
	for k := range height {
		row := pvRow{L: L, ok: true}
		row.cat(first, 0, len(first.r))
		for i, cw := range t.w {
			if i > 0 {
				row.str(" │ ", sRule, 0)
			}
			var c pvBuf
			if k < len(wrapped[i]) {
				c = wrapped[i][k].pvBuf
				for len(c.r) > 0 && c.r[len(c.r)-1] == ' ' {
					c.r = c.r[:len(c.r)-1]
				}
			}
			pad := max(cw-c.width(), 0)
			lp := 0
			switch t.al[i] {
			case 'r':
				lp = pad
			case 'c':
				lp = pad / 2
			}
			row.str(strings.Repeat(" ", lp), sText, 0)
			row.cat(&c, 0, len(c.r))
			if i < len(t.w)-1 {
				row.str(strings.Repeat(" ", pad-lp), sText, 0)
			}
		}
		rows = append(rows, row)
	}
	return rows
}

type pvImage struct {
	path  string
	w, h  int    // pixels, as sent
	data  string // base64, in a format the terminal takes
	state byte   // 0 being read, 1 ready, 2 cannot be shown
	id    int    // kitty: its number, once sent
}

// imgPlace is an image on screen.
type imgPlace struct {
	im         *pvImage
	x, y       int // the cell of the top left of what shows
	cols, rows int // the size of the whole image
	top, vis   int // the rows of it that show
}

var cellPx = [2]int{8, 17} // the size of a cell in pixels, from the terminal

func (e *Editor) image(path string) *pvImage {
	if im := e.imgs[path]; im != nil {
		return im
	}
	if e.imgs == nil {
		e.imgs = map[string]*pvImage{}
	}
	im := &pvImage{path: path}
	e.imgs[path] = im
	go func() { e.imgRes <- loadImage(path, caps.img) }()
	return im
}

func loadImage(path string, proto byte) *pvImage {
	im := &pvImage{path: path, state: 2}
	st, err := os.Stat(path)
	if err != nil || st.Size() > 64<<20 {
		return im
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return im
	}
	cfg, format, err := image.DecodeConfig(bytes.NewReader(raw))
	if err != nil || cfg.Width == 0 || cfg.Height == 0 {
		return im
	}
	const side = 1600
	im.w, im.h = cfg.Width, cfg.Height
	if len(raw) <= 1<<20 && cfg.Width <= side && cfg.Height <= side && (format == "png" || proto == 'i') {
		im.data, im.state = base64.StdEncoding.EncodeToString(raw), 1
		return im
	}
	src, _, err := image.Decode(bytes.NewReader(raw))
	if err != nil {
		return im
	}
	dst := shrink(src, side)
	var buf bytes.Buffer
	if proto == 'i' && format == "jpeg" {
		err = jpeg.Encode(&buf, dst, &jpeg.Options{Quality: 85})
	} else {
		err = (&png.Encoder{CompressionLevel: png.BestSpeed}).Encode(&buf, dst)
	}
	if err != nil {
		return im
	}
	im.w, im.h = dst.Bounds().Dx(), dst.Bounds().Dy()
	im.data, im.state = base64.StdEncoding.EncodeToString(buf.Bytes()), 1
	return im
}

func shrink(src image.Image, side int) *image.RGBA {
	b := src.Bounds()
	full := image.NewRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
	draw.Draw(full, full.Bounds(), src, b.Min, draw.Src)
	n := (max(b.Dx(), b.Dy()) + side - 1) / side // every n×n pixels become one
	if n <= 1 {
		return full
	}
	w, h := b.Dx()/n, b.Dy()/n
	dst := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := range h {
		for x := range w {
			var sum [4]int
			for dy := range n {
				p := full.Pix[(y*n+dy)*full.Stride+x*n*4:]
				for dx := range n {
					for c := range 4 {
						sum[c] += int(p[dx*4+c])
					}
				}
			}
			o := dst.Pix[y*dst.Stride+x*4:]
			for c := range 4 {
				o[c] = uint8(sum[c] / (n * n))
			}
		}
	}
	return dst
}

func (e *Editor) pvImageRows(src, alt string, hint, w, L int, first *pvBuf) []pvRow {
	label := pvRow{L: L, ok: true}
	label.cat(first, 0, len(first.r))
	e.pvLinks = append(e.pvLinks, src)
	lk := uint16(min(len(e.pvLinks), 60000))
	if alt == "" {
		alt = filepath.Base(src)
	}
	for _, r := range "▨ " + alt {
		label.add(r, sImage, 0, lk)
	}
	if caps.img == 0 || strings.Contains(src, "://") {
		return []pvRow{label}
	}
	p := e.mdPath(src)
	if q := e.wiki.file(src); !exists(p) && q != "" {
		p = q
	}
	im := e.image(p)
	if im.state != 1 {
		if im.state == 2 && !exists(p) {
			label.str("  (no such file)", sComment, 0)
		}
		return []pvRow{label}
	}
	avail := max(w-first.width(), 4)
	cols := min(avail, (im.w+cellPx[0]-1)/cellPx[0])
	if hint > 0 {
		cols = min(avail, max(hint/cellPx[0], 1))
	}
	n := max((cols*cellPx[0]*im.h/im.w+cellPx[1]/2)/cellPx[1], 1)
	if most := max(e.textRows()*3/5, 3); n > most {
		n = most
		cols = max(n*cellPx[1]*im.w/im.h/cellPx[0], 1)
	}
	rows := make([]pvRow, n)
	for k := range rows {
		rows[k] = pvRow{L: L, ok: true, img: im, imgK: k, imgN: n, imgW: cols}
		rows[k].cat(first, 0, len(first.r))
	}
	rows[0].cat(&label.pvBuf, len(first.r), len(label.r)) // shows until the image is drawn over it
	return rows
}

// file finds an attachment by its name anywhere in the vault, as ![[embeds]] do.
func (w *wikiIndex) file(name string) string {
	if w == nil {
		return ""
	}
	return w.keys["file:"+strings.ToLower(filepath.Base(name))]
}

func (e *Editor) drawImages(out *strings.Builder, repainted []bool) {
	now := e.imgNow
	for i, p := range e.imgPrev {
		if i < len(now) && now[i].im == p.im || caps.img != 'k' {
			continue
		}
		fmt.Fprintf(out, "\x1b_Ga=d,d=i,i=%d,p=%d,q=2\x1b\\", p.im.id, i+1)
	}
	for i, p := range now {
		same := i < len(e.imgPrev) && e.imgPrev[i] == p
		switch caps.img {
		case 'k':
			if same {
				continue
			}
			if p.im.id == 0 { // send it once; after that it is placed by number
				e.imgSeq++
				p.im.id = e.imgSeq
				for d, first := p.im.data, true; len(d) > 0; first = false {
					n := min(len(d), 4096)
					more := b2i(len(d) > n)
					if first {
						fmt.Fprintf(out, "\x1b_Gf=100,a=t,t=d,i=%d,q=2,m=%d;%s\x1b\\", p.im.id, more, d[:n])
					} else {
						fmt.Fprintf(out, "\x1b_Gm=%d;%s\x1b\\", more, d[:n])
					}
					d = d[n:]
				}
			}
			fmt.Fprintf(out, "\x1b[%d;%dH\x1b_Ga=p,i=%d,p=%d,c=%d,r=%d,C=1,q=2", p.y+1, p.x+1, p.im.id, i+1, p.cols, p.vis)
			if p.vis < p.rows { // part of it is off screen: show the part that is not
				fmt.Fprintf(out, ",y=%d,h=%d", p.top*p.im.h/p.rows, max(p.vis*p.im.h/p.rows, 1))
			}
			out.WriteString("\x1b\\")
		case 'i':
			if p.vis < p.rows || same && !slices.Contains(repainted[p.y:min(p.y+p.vis, len(repainted))], true) {
				continue // iTerm2 cannot show part of an image: its label stays until it all fits
			}
			fmt.Fprintf(out, "\x1b[%d;%dH\x1b]1337;File=inline=1;width=%d;height=%d;preserveAspectRatio=0:%s\x07", p.y+1, p.x+1, p.cols, p.rows, p.im.data)
		}
	}
	e.imgPrev, e.imgNow = now, nil
}

func b2i(b bool) int {
	if b {
		return 1
	}
	return 0
}

// pvWidth is how wide the text of the view is, in a pane w cells wide.
func (e *Editor) pvWidth(w int) int { return max(min(e.width, w-6), 10) }

func (e *Editor) pvFill(w, h, L0, y0 int) []pvRow {
	e.pvTabs, e.pvLinks = nil, e.pvLinks[:0]
	out := make([]pvRow, h)
	L0 = max(min(L0, len(e.lines)-1), 0)
	blk, a, z := e.pvBlock(L0, w)
	idx := 0
	for idx < len(blk)-1 && blk[idx].L < L0 {
		idx++
	}
	top := y0 - idx
	var above [][]pvRow
	for k := a - 1; k >= 0 && top > 0; {
		b, ba, _ := e.pvBlock(k, w)
		above = append(above, b)
		top -= len(b)
		k = ba - 1
		if k < 0 && top > 0 {
			top = 0 // the document starts here: no gap above it
		}
	}
	if a == 0 && top > 0 {
		top = 0
	}
	y := top
	put := func(b []pvRow) {
		for i := range b {
			if y >= 0 && y < h {
				out[y] = b[i]
			}
			y++
		}
	}
	for i := len(above) - 1; i >= 0; i-- {
		put(above[i])
	}
	put(blk)
	for k := z + 1; k < len(e.lines) && y < h; {
		b, _, bz := e.pvBlock(k, w)
		put(b)
		k = bz + 1
	}
	return out
}

// pv is the colours and attributes of a cell of the view.
func (t *theme) pv(st, fl, bg uint8) string {
	key := int(st) | int(fl)<<8 | int(bg)<<16
	if s, ok := t.pvc[key]; ok {
		return s
	}
	a := t.sty[st]
	flags, fg, back := a.flags, a.fg, t.p.bg
	code := mix(t.p.bg, t.p.fg, .07)
	switch {
	case a.hasBg || fl&fMark != 0:
		back = t.sty[sMark].bg
	case bg == 1 || fl&fCode != 0:
		back = code
	}
	if fl&fBold != 0 {
		flags |= aBold
	}
	if fl&fItal != 0 {
		flags |= aItal
	}
	if fl&fStrike != 0 {
		flags |= aStrike
	}
	if fl&(fUnder|fLink) != 0 {
		flags |= aUl
	}
	s := "\x1b[0"
	for i, c := range []string{";1", ";3", ";4", ";9"} {
		if flags&(1<<i) != 0 {
			s += c
		}
	}
	s += colors(fg, back) + "m"
	if t.pvc == nil {
		t.pvc = map[int]string{}
	}
	t.pvc[key] = s
	return s
}

// pvURL is the address a terminal can open for a link's target, or "".
func (e *Editor) pvURL(t string) string {
	switch {
	case strings.HasPrefix(t, "wiki:"):
		name, _, _ := strings.Cut(t[5:], "#")
		if p := e.wiki.path(name); p != "" {
			return (&url.URL{Scheme: "file", Path: p}).String()
		}
	case strings.Contains(t, "://") || strings.HasPrefix(t, "mailto:"):
		return t
	case strings.HasPrefix(t, "www."):
		return "https://" + t
	case t != "" && !strings.HasPrefix(t, "#") && e.path != "":
		p, _, _ := strings.Cut(t, "#")
		return (&url.URL{Scheme: "file", Path: e.mdPath(p)}).String()
	}
	return ""
}

// pvPaint writes a row of the view, w cells wide.
func (e *Editor) pvPaint(sb *strings.Builder, row *pvRow, w int) {
	th := e.th
	x, last, link := 0, "", uint16(0)
	for i, r := range row.r {
		cw := runeWidth(r)
		if x+cw > w {
			break
		}
		if lk := row.lk[i]; lk != link && caps.link {
			if link != 0 {
				sb.WriteString("\x1b]8;;\x1b\\")
			}
			if link = lk; lk != 0 {
				if u := e.pvURL(e.pvLinks[lk-1]); u != "" {
					sb.WriteString("\x1b]8;;" + u + "\x1b\\")
				} else {
					link = 0
				}
			}
		}
		if seq := th.pv(row.st[i], row.fl[i], row.bg); seq != last {
			sb.WriteString(seq)
			last = seq
		}
		if isCtl(r) {
			r = '·'
		}
		sb.WriteRune(r)
		x += cw
	}
	if link != 0 {
		sb.WriteString("\x1b]8;;\x1b\\")
	}
	sb.WriteString(th.pv(sText, 0, row.bg) + strings.Repeat(" ", max(w-x, 0)))
}

func (e *Editor) pvFrame(x0, w, h, L0, y0 int) []string {
	th := e.th
	tw := e.pvWidth(w)
	lp := (w - tw) / 2
	rows := e.pvFill(tw, h, L0, y0)
	e.pvScreen, e.pvX = rows, x0+lp
	bg := th.plain(th.p.fg, false)
	out := make([]string, h)
	var sb strings.Builder
	for y := range rows {
		row := &rows[y]
		sb.Reset()
		sb.WriteString(bg)
		pad := lp
		if x0 > 0 { // a rule between the panes, brighter beside the line being written
			col := mix(th.p.fg, th.p.bg, .82)
			if row.ok && row.L == e.cur.L {
				col = th.p.blu
			}
			sb.WriteString(th.plain(col, false) + "│" + bg)
			pad--
		}
		sb.WriteString(strings.Repeat(" ", pad))
		e.pvPaint(&sb, row, tw)
		sb.WriteString(bg + strings.Repeat(" ", max(w-lp-tw, 0)))
		out[y] = sb.String()
		if row.img != nil && (y == 0 || rows[y-1].img != row.img || rows[y-1].imgK != row.imgK-1) {
			n := 1
			for y+n < h && rows[y+n].img == row.img && rows[y+n].imgK == row.imgK+n {
				n++
			}
			pre := 0 // the image starts after the quote bars and such
			for i := range row.r {
				if row.lk[i] != 0 {
					break
				}
				pre += runeWidth(row.r[i])
			}
			if row.imgK > 0 {
				pre = row.width()
			}
			e.imgNow = append(e.imgNow, imgPlace{row.img, x0 + lp + pre, y + 1, row.imgW, row.imgN, row.imgK, n})
		}
	}
	return out
}

// renderRead draws the reading view: the rendering alone, centred.
func (e *Editor) renderRead() {
	th := e.th
	h := e.textRows()
	if e.cur != e.pvCur { // a search or a jump moved the cursor: show where it went
		e.pvL, e.pvK, e.pvCur = e.cur.L, 0, e.cur
		e.pvScroll(-min(3, h/4))
	}
	bg := th.plain(th.p.fg, false)
	frame := make([]string, e.H)
	frame[0] = e.topBar(bg)
	_, a, _ := e.pvBlock(min(e.pvL, len(e.lines)-1), e.pvWidth(e.W))
	e.pvL = a
	for y, s := range e.pvFrame(0, e.W, h, e.pvL, -e.pvK) {
		frame[y+1] = s
	}
	for y := h + 1; y < e.H-1; y++ {
		frame[y] = bg + strings.Repeat(" ", e.W)
	}
	var cx int
	frame[e.H-1], cx = e.footer(bg)
	e.rows = e.rows[:0]
	e.flush(frame, cx, e.H-1)
}

// pvScroll moves the reading view d rows down (or, negative, up).
func (e *Editor) pvScroll(d int) {
	w := e.pvWidth(e.W)
	for ; d != 0 && e.pvL < len(e.lines); e.pvCur = e.cur {
		rows, a, z := e.pvBlock(e.pvL, w)
		e.pvL = a
		switch {
		case d > 0 && e.pvK+1 < len(rows):
			e.pvK++
			d--
		case d > 0 && z+1 < len(e.lines):
			e.pvL, e.pvK = z+1, 0
			if nr, _, _ := e.pvBlock(z+1, w); len(nr) > 0 {
				d--
			}
		case d > 0:
			return
		case e.pvK > 0:
			e.pvK--
			d++
		case a > 0:
			pr, pa, _ := e.pvBlock(a-1, w)
			e.pvL, e.pvK = pa, max(len(pr)-1, 0)
			if len(pr) > 0 {
				d++
			}
		default:
			return
		}
	}
}

func (e *Editor) readKey(ev event) bool {
	page := max(e.textRows()-2, 1)
	plain := ev.name == "rune" && !ev.ctl && !ev.alt
	switch {
	case ev.name == "up", plain && ev.r == 'k':
		e.pvScroll(-1)
	case ev.name == "down", plain && ev.r == 'j', ev.name == "enter":
		e.pvScroll(1)
	case ev.name == "pgup", plain && ev.r == 'b', ev.ctl && ev.r == 'b':
		e.pvScroll(-page)
	case ev.name == "pgdn", plain && (ev.r == ' ' || ev.r == 'f'):
		e.pvScroll(page)
	case plain && ev.r == 'd':
		e.pvScroll(page / 2)
	case plain && ev.r == 'u':
		e.pvScroll(-page / 2)
	case ev.name == "home", plain && ev.r == 'g':
		e.pvL, e.pvK = 0, 0
	case ev.name == "end", plain && ev.r == 'G':
		e.pvL, e.pvK = len(e.lines)-1, 0
		e.pvScroll(-page / 2)
	case plain && ev.r == 'q' && e.helpBack >= 0 && len(e.history) > 0:
		e.goBack() // out of the manual
	case ev.name == "esc", plain && (ev.r == 'q' || ev.r == 'i' || ev.r == 'e'):
		e.setView(vEdit)
	case plain && ev.r == '/':
		e.askFind()
	case plain && ev.r == 'n':
		e.findAgain(true)
	case plain && ev.r == 'N':
		e.findAgain(false)
	case ev.name == "rune" && ev.ctl && strings.ContainsRune("sqpogftl", ev.r), ev.name == "rune" && ev.alt && strings.ContainsRune("pmthn-=_+oeuwsk", ev.r),
		strings.HasPrefix(ev.name, "f") && len(ev.name) > 1:
		return false
	}
	return true
}

func (e *Editor) pvMouse(ev event) {
	read := e.viewMode() == vRead
	if ev.b&64 != 0 {
		d := 3
		if ev.b&3 == 0 {
			d = -3
		}
		if read {
			e.pvScroll(d)
		} else {
			e.scrollBy(d)
		}
		return
	}
	if ev.b&3 != 0 || ev.b&32 != 0 || ev.rel || ev.y < 1 || ev.y-1 >= len(e.pvScreen) {
		return
	}
	row := e.pvScreen[ev.y-1]
	if !row.ok {
		return
	}
	x, cell := e.pvX, -1
	for i, r := range row.r {
		if w := runeWidth(r); ev.x >= x && ev.x < x+w {
			cell = i
		} else if x += w; x > ev.x {
			break
		}
	}
	switch {
	case cell >= 0 && row.lk[cell] != 0 && int(row.lk[cell]) <= len(e.pvLinks):
		t := e.pvLinks[row.lk[cell]-1]
		if strings.HasPrefix(t, "wiki:") {
			e.moveTo(Pos{row.L, 0}, false)
			name, head, _ := strings.Cut(t[5:], "#")
			if p := e.wiki.path(name); name == "" {
				e.goHeading(head)
			} else if p != "" {
				e.mdOpen(p, head)
			} else {
				e.setMsg("no note called %q", name)
			}
		} else {
			e.mdGo(t)
		}
	case cell >= 0 && row.box == cell+1:
		cur := e.cur
		e.cur, e.hasSel = Pos{row.L, 0}, false
		e.mdTask()
		if read {
			e.cur = e.clampPos(cur)
			e.pvCur = e.cur
		}
	case !read:
		e.moveTo(Pos{row.L, 0}, false)
		e.want, e.follow = -1, true
	}
}

func (e *Editor) imageTick() {
	if len(e.imgs) < 24 {
		return
	}
	for p, im := range e.imgs {
		if !slices.ContainsFunc(e.imgPrev, func(q imgPlace) bool { return q.im == im }) && im.state != 0 {
			if caps.img == 'k' && im.id != 0 {
				fmt.Fprintf(os.Stdout, "\x1b_Ga=d,d=I,i=%d,q=2\x1b\\", im.id)
			}
			delete(e.imgs, p)
		}
	}
}
