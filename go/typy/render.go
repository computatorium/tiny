package main

import (
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

func (e *Editor) paragraph() (int, int) {
	a, z := e.cur.L, e.cur.L
	blank := func(l int) bool {
		return !slices.ContainsFunc(e.lines[l].r, func(r rune) bool { return !unicode.IsSpace(r) })
	}
	for i := 0; a > 0 && i < 400 && !blank(a-1); i++ {
		a--
	}
	for i := 0; z+1 < len(e.lines) && i < 400 && !blank(z+1); i++ {
		z++
	}
	return a, z
}

func findAll(hay []rune, q []rune, ci bool) [][2]int { return findIn(hay, q, ci, 0, len(hay), nil) }

// findIn appends the matches of q that start in hay[lo:hi] to out.
func findIn(hay []rune, q []rune, ci bool, lo, hi int, out [][2]int) [][2]int {
	if len(q) == 0 {
		return out
	}
	hi = min(hi, len(hay)-len(q)+1)
	for i := max(lo, 0); i < hi; {
		if eqAt(hay, i, q, ci) {
			out = append(out, [2]int{i, i + len(q)})
			i += len(q)
		} else {
			i++
		}
	}
	return out
}

func countIn(hay []rune, q []rune, ci bool) int {
	n := 0
	for i := 0; i+len(q) <= len(hay); {
		if eqAt(hay, i, q, ci) {
			n++
			i += len(q)
		} else {
			i++
		}
	}
	return n
}

func eqAt(h []rune, i int, q []rune, ci bool) bool {
	for j, c := range q {
		d := h[i+j]
		if d == c {
			continue
		}
		if !ci {
			return false
		}
		if d < utf8.RuneSelf { // ASCII fast path: no table lookup
			if d >= 'A' && d <= 'Z' && d+32 == c {
				continue
			}
			return false
		}
		if unicode.ToLower(d) != c {
			return false
		}
	}
	return true
}

func (e *Editor) render() {
	if e.pick != nil {
		e.renderPicker()
		return
	}
	view := e.viewMode()
	if view == vRead {
		e.renderRead()
		return
	}
	e.fixScroll()
	th := e.th
	h := e.textRows()
	// find last visible line, lex up to it
	L, R := e.topL, e.topR
	last := L
	for i := 0; i < h; i++ {
		last = L
		var ok bool
		if L, R, ok = e.nextRow(L, R); !ok {
			break
		}
	}
	e.lexTo(max(last, e.cur.L))
	e.restyle(e.topL, last)
	frame := make([]string, e.H)
	e.rows = e.rows[:0]

	var sb strings.Builder
	bgSeq := th.plain(th.p.fg, false)
	blankRow := bgSeq + strings.Repeat(" ", e.edW)
	frame[0] = e.topBar(bgSeq)

	selA, selZ, hasSel := e.selRange()
	qr := []rune(e.search)
	ci := e.search == strings.ToLower(e.search)
	if ci {
		for i, c := range qr {
			qr[i] = unicode.ToLower(c)
		}
	}
	pa, pz := 0, len(e.lines)
	if e.focus {
		pa, pz = e.paragraph()
	}

	L, R = e.topL, e.topR
	curX, curY := -1, -1        // 0-based screen cell; frame[y] is screen row y
	pvL, pvY := e.topL, -e.topR // the rendered view shows this line on this row: the cursor's when it is on screen
	for y := 0; y < h; y++ {
		if L >= len(e.lines) {
			frame[y+1] = blankRow
			continue
		}
		l := e.lines[L]
		br := e.rowsOf(L)
		c0, c1 := br[R], len(l.r)
		if R+1 < len(br) {
			c1 = br[R+1]
		}
		e.rows = append(e.rows, rowInfo{L, R, e.left})
		if L == e.cur.L && R == 0 {
			pvL, pvY = L, y
		}
		sb.Reset()
		sb.WriteString(bgSeq)
		sb.WriteString(strings.Repeat(" ", e.left))
		if e.gutter > 0 {
			if L == e.cur.L {
				sb.WriteString(th.plain(th.ui, false))
			} else {
				sb.WriteString(th.plain(th.dim, false))
			}
			if R == 0 {
				sb.WriteString(fmt.Sprintf("%*d  ", e.gutter-2, L+1))
			} else {
				sb.WriteString(strings.Repeat(" ", e.gutter))
			}
		}
		var matches [][2]int
		if len(qr) > 0 { // only where this row can show them: a 1MB line has many rows
			matches = findIn(l.r, qr, ci, c0-len(qr)+1, c1, nil)
		}
		var dg []diag
		for _, d := range e.diags {
			if d.L == L {
				dg = append(dg, d)
			}
		}
		for _, d := range e.prose {
			if d.L == L {
				dg = append(dg, d)
			}
		}
		dim := e.focus && (L < pa || L > pz)
		refs := e.refRuns(L)
		lastKey := -1
		x := 0
		for c := c0; c < c1; c++ {
			r := l.r[c]
			w := cellW(r, x)
			if x+w > e.colW {
				break
			}
			mod := 0
			if hasSel && !(L < selA.L || (L == selA.L && c < selA.C)) && (L < selZ.L || (L == selZ.L && c < selZ.C)) {
				mod |= mSel
			}
			for _, m := range matches {
				if c >= m[0] && c < m[1] {
					mod |= mMatch
					break
				}
			}
			for _, d := range dg {
				if c >= d.C0 && c < max(d.C1, d.C0+1) {
					switch {
					case d.kind == 's':
						mod |= mSpell
					case d.kind == 'g':
						mod |= mGram
					case d.warn:
						mod |= mWarn
					default:
						mod |= mErr
					}
					break
				}
			}
			if dim {
				mod |= mDim
			}
			s := l.sty[c]
			for _, rr := range refs {
				if c >= rr[0] && c < rr[1] {
					s = uint8(rr[2])
				}
			}
			if k := int(s)*nMods + mod; k != lastKey {
				sb.WriteString(th.sgr(s, mod))
				lastKey = k
			}
			switch {
			case r == '\t':
				sb.WriteString(strings.Repeat(" ", w))
			case isCtl(r):
				sb.WriteRune('·')
			default:
				sb.WriteRune(r)
			}
			x += w
		}
		// cursor position; it may rest just past a full row, in the right margin
		if L == e.cur.L && e.rowIndex(e.cur) == R {
			curX, curY = min(e.left+e.gutter+e.colOf(e.cur), e.edW-1), y+1
		}
		// selected newline marker
		if hasSel && R == len(br)-1 && (L >= selA.L && L < selZ.L) && x < e.colW {
			sb.WriteString(th.sgr(sText, mSel) + " ")
			x++
		}
		sb.WriteString(bgSeq)
		if rest := e.edW - e.left - e.gutter - x; rest > 0 {
			sb.WriteString(strings.Repeat(" ", rest))
		}
		frame[y+1] = sb.String()
		var ok bool
		if L, R, ok = e.nextRow(L, R); !ok {
			L = len(e.lines)
		}
	}
	if view == vSplit {
		for y, s := range e.pvFrame(e.edW, e.W-e.edW, h, pvL, pvY) {
			frame[y+1] += s
		}
	}

	// footer
	var footCurX = -1
	frame[e.H-1], footCurX = e.footer(bgSeq)
	if footCurX >= 0 {
		curX, curY = footCurX, e.H-1
	}
	if e.comp != nil && curX >= 0 && e.prompt == nil {
		e.ov = e.compPopup(curX, curY)
	}
	if e.fix != nil && curX >= 0 && e.prompt == nil {
		e.ov = e.fixPopup(curX, curY)
	}
	e.flush(frame, curX, curY)
}

// topBar is the first row: the name of the file, and whether it has changes.
func (e *Editor) topBar(bgSeq string) string {
	name := "untitled"
	if e.path != "" {
		name = clean(filepath.Base(e.path))
	}
	if e.ro {
		name += " [read-only]"
	}
	if e.dirty {
		name += " ●"
	}
	name = fitHead(name, e.W)
	w := strWidth(name)
	pad := max((e.W-w)/2, 0)
	return bgSeq + strings.Repeat(" ", pad) + e.th.plain(e.th.dim, false) + name + bgSeq + strings.Repeat(" ", max(e.W-pad-w, 0))
}

// A negative cursor column hides the terminal cursor.
func (e *Editor) flush(frame []string, curX, curY int) {
	var out strings.Builder
	out.WriteString("\x1b[?2026h\x1b[?25l")
	if len(e.prev) != e.H { // everything is drawn afresh, the images too
		e.prev, e.imgPrev = make([]string, e.H), nil
		if caps.img == 'k' {
			out.WriteString("\x1b_Ga=d,d=a,q=2\x1b\\")
		}
	}
	for _, o := range e.ovLast { // rows a popup covered last time need repainting
		if o.y < len(e.prev) {
			e.prev[o.y] = ""
		}
	}
	for i, p := range e.imgPrev { // and so do those under an image that moved or went (iTerm2 keeps it in the cells)
		for y := p.y; caps.img == 'i' && !(i < len(e.imgNow) && e.imgNow[i] == p) && y < p.y+p.vis && y < e.H; y++ {
			e.prev[y] = ""
		}
	}
	repainted := make([]bool, e.H)
	for y, f := range frame {
		if e.prev[y] != f {
			fmt.Fprintf(&out, "\x1b[%d;1H%s", y+1, f)
			e.prev[y], repainted[y] = f, true
		}
	}
	e.drawImages(&out, repainted)
	for _, o := range e.ov {
		fmt.Fprintf(&out, "\x1b[%d;%dH%s", o.y+1, o.x+1, o.s)
	}
	e.ovLast, e.ov = e.ov, nil
	if s := e.cursorShape(); s != e.shape {
		out.WriteString(s)
		e.shape = s
	}
	if curX >= 0 {
		fmt.Fprintf(&out, "\x1b[%d;%dH\x1b[?25h", curY+1, curX+1)
	}
	out.WriteString("\x1b[?2026l")
	os.Stdout.WriteString(out.String())
}

// diagKind names a problem's kind and its colour, as its squiggle shows it.
func (e *Editor) diagKind(d *diag) (string, rgb) {
	p := e.th.p
	switch {
	case d.kind == 's':
		return "spelling", p.org
	case d.kind == 'g':
		return "grammar", p.blu
	case d.warn:
		return "warning", p.yel
	}
	return "error", p.red
}

// problemIndex is d's place (1-based) among all problems, and their number.
func (e *Editor) problemIndex(d *diag) (int, int) {
	i := 1
	for _, ds := range [][]diag{e.diags, e.prose} {
		for _, g := range ds {
			if g.L < d.L || g.L == d.L && g.C0 < d.C0 {
				i++
			}
		}
	}
	return i, len(e.diags) + len(e.prose)
}

func (e *Editor) diagText(d *diag) string {
	if d.kind == 0 {
		return d.msg
	}
	e.askFixes(d)
	var sug []string
	for _, f := range d.fixes {
		if f.cmd == "" && len(sug) < 3 {
			if f.text == "" {
				sug = append(sug, "(remove)")
			} else {
				sug = append(sug, "“"+f.text+"”")
			}
		}
	}
	msg := d.msg
	if r := e.lines[min(d.L, len(e.lines)-1)].r; d.kind == 's' && d.C0 < d.C1 && d.C1 <= len(r) {
		msg = "“" + string(r[d.C0:d.C1]) + "”" // harper's message only says it is misspelt
		if len(sug) == 0 {
			msg += " is not in the dictionary"
		}
	}
	if len(sug) > 0 {
		msg += " → " + strings.Join(sug, " · ")
	}
	return msg
}

// cursorDiag is the problem under the cursor, or else the first on its line.
func (e *Editor) cursorDiag() *diag {
	var line *diag
	for _, ds := range [][]diag{e.diags, e.prose} {
		for i := range ds {
			d := &ds[i]
			if d.L != e.cur.L {
				continue
			}
			if e.cur.C >= d.C0 && e.cur.C <= max(d.C1, d.C0+1) {
				return d
			}
			if line == nil {
				line = d
			}
		}
	}
	return line
}

func (e *Editor) footer(bgSeq string) (string, int) {
	th := e.th
	wc, sel := 0, 0
	a, z, hasSel := e.selRange()
	for L, l := range e.lines {
		if l.wc < 0 {
			l.wc = wordCount(l.r)
		}
		wc += l.wc
		if hasSel && L > a.L && L < z.L {
			sel += l.wc
		}
	}
	status := ""
	switch {
	case !e.diagOK && e.typst != "" && e.checking && e.lang == 't':
		status = "… "
	case len(e.diags) > 0:
		status = fmt.Sprintf("✗ %d  ", len(e.diags))
	case e.diagOK && (e.typst != "" || e.lang == 'm'):
		status = "✓ "
	}
	if n := len(e.prose); n > 0 {
		status += fmt.Sprintf("✎ %d  ", n)
	}
	words := fmt.Sprintf("%dw", wc)
	if hasSel { // whole lines counted above; here the ends
		if r := e.lines[a.L].r; a.L == z.L {
			sel = wordCount(r[a.C:z.C])
		} else {
			sel += wordCount(r[a.C:]) + wordCount(e.lines[z.L].r[:z.C])
		}
		words = fmt.Sprintf("%d/%dw", sel, wc)
	}
	right := fmt.Sprintf("%s%d:%d  %s", status, e.cur.L+1, e.cur.C+1, words)
	if m := e.vimName(); m != "" {
		right = m + "   " + right
	}
	if e.prompt != nil && e.prompt.info != "" {
		right = e.prompt.info + "   " + right
	}
	rw := strWidth(right)
	maxL := max(e.W-rw-3, 0)

	var left string
	lw, cx := 0, -1
	plain := func(col rgb, s string) {
		s = fitHead(clean(s), maxL)
		left, lw = th.plain(col, false)+s, strWidth(s)
	}
	if p := e.prompt; p != nil {
		label := fitHead(clean(p.label)+": ", maxL)
		if p.label == ":" || p.label == "/" || p.label == "?" { // vim's own prompts
			label = p.label
		}
		text, full := "", clean(string(p.text))
		if p.keys == "" {
			text = fitTail(full, maxL-strWidth(label)-1)
		}
		lw = strWidth(label) + strWidth(text)
		left = th.plain(th.dim, false) + label + th.plain(th.p.fg, false) + text
		cx = lw + 1
		if at := p.cursor(); at < len(p.text) && text == full {
			cx = strWidth(label) + strWidth(clean(string(p.text[:at]))) + 1
		}
	} else if e.msg != "" && time.Since(e.msgAt) < 4*time.Second {
		plain(th.p.fg, e.msg)
	} else if d := e.cursorDiag(); d != nil {
		sev, col := e.diagKind(d)
		i, n := e.problemIndex(d)
		head := sev + " "
		count := ""
		if n > 1 {
			count = fmt.Sprintf("%d/%d  ", i, n)
		}
		var hints []string
		if d.kind != 0 {
			hints = append(hints, "F7 fix")
		}
		if n > 1 {
			hints = append(hints, "F8 next")
		}
		msg, hint := e.diagText(d), ""
		if len(hints) > 0 {
			hint = "   " + strings.Join(hints, " · ")
		}
		if strWidth(head)+strWidth(count)+strWidth(msg)+strWidth(hint) > maxL {
			hint = ""
		}
		head = fitHead(head, maxL)
		count = fitHead(count, maxL-strWidth(head))
		m := fitHead(clean(msg), maxL-strWidth(head)-strWidth(count))
		lw = strWidth(head) + strWidth(count) + strWidth(m) + strWidth(hint)
		left = th.plain(col, true) + head + th.plain(th.dim, false) + count + th.plain(th.p.fg, false) + m + th.plain(th.dim, false) + hint
	} else if name := e.danglingRef(); name != "" {
		plain(th.dim, "no label <"+name+"> in this document  ·  ^Space lists the labels")
	} else if m, s := e.wpInfo(); e.help && m != "" {
		col := map[byte]rgb{wpUnknown: th.dim, wpOK: th.p.blu, wpRedirect: th.p.blu, wpDisambig: th.p.yel, wpMissing: th.p.com}[s]
		plain(col, m)
	} else if d := e.contextDoc(); e.help && d != nil {
		sig := fitHead(clean(d.sig), maxL)
		doc := fitHead("  "+d.doc+"  · M-k more", maxL-strWidth(sig))
		lw = strWidth(sig) + strWidth(doc)
		left = th.plain(th.p.blu, false) + sig + th.plain(th.dim, false) + doc
	} else if e.help {
		items := [][2]string{{"^P", "files"}, {"^O", "browse"}, {"^S", "save"}, {"^Q", "quit"}, {"^F", "find"}, {"^R", "replace"},
			{"^G", "go to"}, {"^Z", "undo"}, {"F2", "typst"}, {"^T", "theme"}, {"^L", "focus"}, {"^P >", "commands"}}
		if e.lang == 'm' {
			items = [][2]string{{"F1", "help"}, {"^P", "files"}, {"^O", "follow"}, {"M-p", "preview"}, {"^G", "go to"}, {"^F", "find"}, {"F2", "markdown"},
				{"^B", "bold"}, {"M-i", "italic"}, {"M-x", "task"}, {"M-m", "flavour"}, {"^T", "theme"}, {"^P >", "commands"}}
		}
		var st strings.Builder
		for _, it := range items {
			w := strWidth(it[0]) + 1 + strWidth(it[1])
			if lw+w+2 > maxL {
				break
			}
			if lw > 0 {
				st.WriteString("  ")
				lw += 2
			}
			st.WriteString(th.plain(th.ui, true) + it[0] + th.plain(th.dim, false) + " " + it[1])
			lw += w
		}
		left = st.String()
	}
	pad := max(e.W-lw-rw-2, 0)
	return bgSeq + " " + left + bgSeq + strings.Repeat(" ", pad) + th.plain(th.dim, false) + right + bgSeq + " ", cx
}
