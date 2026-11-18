package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"unicode"
)

func (e *Editor) moveTo(p Pos, extend bool) {
	if extend {
		if !e.hasSel {
			e.anchor, e.hasSel = e.cur, true
		}
	} else {
		e.hasSel = false
	}
	e.cur = p
	e.brk = true
}

func (e *Editor) left1(p Pos) Pos {
	if p.C > 0 {
		return Pos{p.L, p.C - 1}
	}
	if p.L > 0 {
		return Pos{p.L - 1, e.lineLen(p.L - 1)}
	}
	return p
}
func (e *Editor) right1(p Pos) Pos {
	if p.C < e.lineLen(p.L) {
		return Pos{p.L, p.C + 1}
	}
	if p.L+1 < len(e.lines) {
		return Pos{p.L + 1, 0}
	}
	return p
}

func (e *Editor) wordLeft(p Pos) Pos {
	for {
		if p.C == 0 {
			if p.L == 0 {
				return p
			}
			return Pos{p.L - 1, e.lineLen(p.L - 1)}
		}
		r := e.lines[p.L].r
		for p.C > 0 && !isWordRune(r[p.C-1]) {
			p.C--
		}
		if p.C == 0 {
			continue
		}
		for p.C > 0 && isWordRune(r[p.C-1]) {
			p.C--
		}
		return p
	}
}

func (e *Editor) wordRight(p Pos) Pos {
	for {
		r := e.lines[p.L].r
		if p.C >= len(r) {
			if p.L+1 >= len(e.lines) {
				return p
			}
			return Pos{p.L + 1, 0}
		}
		for p.C < len(r) && !isWordRune(r[p.C]) {
			p.C++
		}
		if p.C >= len(r) {
			continue
		}
		for p.C < len(r) && isWordRune(r[p.C]) {
			p.C++
		}
		return p
	}
}

func (e *Editor) rowMove(d int, extend bool) {
	L, k := e.cur.L, e.rowIndex(e.cur)
	if e.want < 0 {
		e.want = e.colOf(e.cur)
	}
	want := e.want
	for ; d > 0; d-- {
		var ok bool
		if L, k, ok = e.nextRow(L, k); !ok {
			e.moveTo(Pos{L, e.lineLen(L)}, extend)
			e.want = -1
			return
		}
	}
	for ; d < 0; d++ {
		var ok bool
		if L, k, ok = e.prevRow(L, k); !ok {
			e.moveTo(Pos{0, 0}, extend)
			e.want = -1
			return
		}
	}
	e.moveTo(Pos{L, e.indexAtCol(L, k, want)}, extend)
	e.want = want
}

func (e *Editor) rowHome() Pos {
	br := e.rowsOf(e.cur.L)
	return Pos{e.cur.L, br[e.rowIndex(e.cur)]}
}
func (e *Editor) rowEnd() Pos {
	br := e.rowsOf(e.cur.L)
	k := e.rowIndex(e.cur)
	if k+1 < len(br) {
		return Pos{e.cur.L, br[k+1] - 1}
	}
	return Pos{e.cur.L, e.lineLen(e.cur.L)}
}

func (e *Editor) clipSet(s string) {
	e.clip = s
	var cmd *exec.Cmd
	switch {
	case runtime.GOOS == "darwin":
		cmd = exec.Command("pbcopy")
	case os.Getenv("WAYLAND_DISPLAY") != "" && have("wl-copy"):
		cmd = exec.Command("wl-copy")
	case have("xclip"):
		cmd = exec.Command("xclip", "-selection", "clipboard")
	case have("xsel"):
		cmd = exec.Command("xsel", "-ib")
	}
	if cmd != nil {
		cmd.Stdin = strings.NewReader(s)
		if cmd.Run() == nil {
			return
		}
	}
	// OSC 52 fallback
	os.Stdout.WriteString("\x1b]52;c;" + b64(s) + "\x07")
}

func (e *Editor) clipGet() string {
	var cmd *exec.Cmd
	switch {
	case runtime.GOOS == "darwin":
		cmd = exec.Command("pbpaste")
	case os.Getenv("WAYLAND_DISPLAY") != "" && have("wl-paste"):
		cmd = exec.Command("wl-paste", "-n")
	case have("xclip"):
		cmd = exec.Command("xclip", "-selection", "clipboard", "-o")
	case have("xsel"):
		cmd = exec.Command("xsel", "-ob")
	}
	if cmd != nil {
		if out, err := cmd.Output(); err == nil {
			return strings.ReplaceAll(string(out), "\r\n", "\n")
		}
	}
	return e.clip
}

func have(c string) bool { _, err := exec.LookPath(c); return err == nil }

func b64(s string) string {
	const t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
	b := []byte(s)
	var o strings.Builder
	for i := 0; i < len(b); i += 3 {
		var v uint32
		n := min(3, len(b)-i)
		for j := 0; j < 3; j++ {
			v <<= 8
			if j < n {
				v |= uint32(b[i+j])
			}
		}
		for j := 0; j < 4; j++ {
			if j <= n {
				o.WriteByte(t[(v>>(18-6*j))&63])
			} else {
				o.WriteByte('=')
			}
		}
	}
	return o.String()
}

var pairs = map[rune]rune{'(': ')', '[': ']', '{': '}', '"': '"', '$': '$'}

func (e *Editor) wraps(r rune) bool {
	switch e.lang {
	case 't':
		return r == '*' || r == '_'
	case 'm':
		return strings.ContainsRune("*_`~", r) || r == '=' && e.mdX&xMark != 0 || r == '$' && e.mdX&xMath != 0
	}
	return r == '\'' || r == '`'
}

func (e *Editor) typeRune(r rune) {
	if a, z, ok := e.selRange(); ok {
		cl, isPair := pairs[r]
		if r == '$' && e.lang != 't' {
			isPair = false
		}
		if e.wraps(r) {
			cl, isPair = r, true
		}
		if !isPair {
			e.insert(string(r), 't')
			return
		}
		end := e.edit(a, z, string(r)+e.text(a, z)+string(cl), 'x')
		e.anchor, e.cur = Pos{a.L, a.C + 1}, Pos{end.L, end.C - 1}
		e.hasSel, e.want = true, -1
		return
	}
	e.hasSel = false
	line := e.lines[e.cur.L].r
	next, prev := rune(0), rune(0)
	if e.cur.C < len(line) {
		next = line[e.cur.C]
	}
	if e.cur.C > 0 {
		prev = line[e.cur.C-1]
	}
	closers := ")]}"
	if (strings.ContainsRune(closers, r) || r == '"' || r == '$' && e.lang == 't' || r == '`' && e.lang == 'm') && next == r {
		e.cur.C++
		e.want = -1
		return
	}
	if r == '`' && e.lang == 'm' && prev != '`' && !isIdCont(prev) && (next == 0 || next == ' ' || strings.ContainsRune(")]}", next)) {
		e.cur = e.edit(e.cur, e.cur, "``", 'x') // a pair; a third backtick then starts a fence
		e.cur.C--
		e.want = -1
		return
	}
	if cl, ok := pairs[r]; ok && !(r == '$' && e.lang != 't') {
		okNext := next == 0 || next == ' ' || next == '\t' || strings.ContainsRune(")]}$\"", next)
		okPrev := true
		if r == '"' {
			okPrev = !isIdCont(prev) && prev != '\\'
		}
		if r == '$' {
			okPrev = !isIdCont(prev) && prev != '\\'
		}
		if okNext && okPrev {
			e.cur = e.edit(e.cur, e.cur, string(r)+string(cl), 'x')
			e.cur.C--
			e.want = -1
			return
		}
	}
	e.insert(string(r), 't')
}

func (e *Editor) newline() {
	if e.lang == 'm' && e.mdNewline() {
		return
	}
	if e.hasSel {
		e.deleteSel()
	}
	line := e.lines[e.cur.L].r
	before := string(line[:e.cur.C])
	ind := ""
	for _, c := range before {
		if c == ' ' || c == '\t' {
			ind += string(c)
		} else {
			break
		}
	}
	ins := "\n" + ind
	if c := e.cur.C; c > 0 && strings.ContainsRune("([{", line[c-1]) {
		// open the block; a closer right after the cursor gets its own line
		if c < len(line) && pairs[line[c-1]] == line[c] {
			e.cur = e.edit(e.cur, e.cur, ins+"  \n"+ind, 'x')
			e.cur = Pos{e.cur.L - 1, len([]rune(ind)) + 2}
			e.hasSel, e.want = false, -1
			return
		}
		ins += "  "
	} else if m := listRe.FindStringSubmatchIndex(before); m != nil && (e.lang == 't' || e.lang == 'c' && e.code == nil) {
		rest := strings.TrimSpace(before[m[1]:])
		if rest == "" && e.cur.C == len(line) {
			// empty item: drop the marker instead
			e.cur = e.edit(Pos{e.cur.L, 0}, e.cur, "", 'x')
			e.want = -1
			return
		}
		var marker string
		if m[4] >= 0 {
			marker = before[m[4]:m[5]]
		} else {
			n, _ := strconv.Atoi(before[m[6]:m[7]])
			marker = strconv.Itoa(n+1) + "."
		}
		ins = "\n" + ind + marker + " "
	}
	e.cur = e.edit(e.cur, e.cur, ins, 'x')
	e.hasSel, e.want = false, -1
}

func (e *Editor) backspace() {
	if e.deleteSel() {
		return
	}
	p := e.cur
	if p.C == 0 && p.L == 0 {
		return
	}
	line := e.lines[p.L].r
	if p.C > 0 && p.C < len(line) {
		if cl, ok := pairs[line[p.C-1]]; ok && cl == line[p.C] {
			e.cur = e.edit(Pos{p.L, p.C - 1}, Pos{p.L, p.C + 1}, "", 'd')
			e.want = -1
			return
		}
	}
	q := e.left1(p)
	e.cur = e.edit(q, p, "", 'd')
	e.want = -1
}

func (e *Editor) deleteFwd() {
	if e.deleteSel() {
		return
	}
	q := e.right1(e.cur)
	if q != e.cur {
		e.edit(e.cur, q, "", 'd')
	}
	e.want = -1
}

func (e *Editor) deleteWordBack() {
	if e.deleteSel() {
		return
	}
	q := e.wordLeft(e.cur)
	if q != e.cur {
		e.cur = e.edit(q, e.cur, "", 'x')
	}
	e.want = -1
}

func (e *Editor) deleteWordFwd() {
	if e.deleteSel() {
		return
	}
	if q := e.wordRight(e.cur); q != e.cur {
		e.cur = e.edit(e.cur, q, "", 'x')
	}
	e.want = -1
}

// findAgain repeats the last search after the prompt has closed.
func (e *Editor) findAgain(fwd bool) {
	if e.search == "" {
		e.setMsg("nothing to find again: ^F first")
		return
	}
	a0, z0, ok := e.selRange()
	from := e.cur
	if ok {
		from = z0
		if !fwd {
			from = a0
		}
	}
	if a, z, ok := e.find(e.search, from, fwd); ok {
		e.anchor, e.cur, e.hasSel, e.want = a, z, true, -1
		if e.countQ != e.search || e.countVer != e.version { // holding F3 must not rescan 5MB per press
			e.countQ, e.countVer, e.countN = e.search, e.version, e.countMatches(e.search)
		}
		e.setMsg("%s", matchInfo(e.countN))
	} else {
		e.setMsg("no match for %q", e.search)
	}
}

// expandSel grows the selection: word, then line, then paragraph, then all.
func (e *Editor) expandSel() {
	a, z, ok := e.selRange()
	try := func(na, nz Pos) bool {
		if ok && !na.less(a) && !z.less(nz) || na == nz {
			return false // not larger than what is selected
		}
		e.anchor, e.cur, e.hasSel, e.want = na, nz, true, -1
		return true
	}
	wa, wz := e.wordAt(e.cur)
	if !ok && try(wa, wz) {
		return
	}
	if !ok {
		a, z = e.cur, e.cur
	}
	if try(Pos{a.L, 0}, Pos{z.L, e.lineLen(z.L)}) {
		return
	}
	pa, pz := e.paragraphAround(a.L, z.L)
	if try(Pos{pa, 0}, Pos{pz, e.lineLen(pz)}) {
		return
	}
	L := len(e.lines) - 1
	try(Pos{}, Pos{L, e.lineLen(L)})
}

func (e *Editor) blank(L int) bool {
	return !slices.ContainsFunc(e.lines[L].r, func(r rune) bool { return !unicode.IsSpace(r) })
}

func (e *Editor) paragraphAround(a, z int) (int, int) {
	for a > 0 && !e.blank(a-1) {
		a--
	}
	for z+1 < len(e.lines) && !e.blank(z+1) {
		z++
	}
	return a, z
}

// paraMove goes to the blank line before (or after) the current paragraph.
func (e *Editor) paraMove(d int, extend bool) {
	L := e.cur.L
	for L+d >= 0 && L+d < len(e.lines) && e.blank(L+d) {
		L += d
	}
	for L+d >= 0 && L+d < len(e.lines) && !e.blank(L+d) {
		L += d
	}
	if L+d >= 0 && L+d < len(e.lines) {
		L += d
	}
	e.want = -1
	p := Pos{L, 0}
	if d > 0 && L == len(e.lines)-1 && !e.blank(L) {
		p.C = e.lineLen(L)
	}
	e.moveTo(p, extend)
}

// smartHome: the row start of a wrapped row, then the first non-blank, then column 0.
func (e *Editor) smartHome() Pos {
	rs := e.rowHome()
	r := e.lines[e.cur.L].r
	ind := 0
	for ind < len(r) && (r[ind] == ' ' || r[ind] == '\t') {
		ind++
	}
	switch {
	case rs.C > 0 && e.cur.C != rs.C:
		return rs
	case e.cur.C != ind:
		return Pos{e.cur.L, ind}
	}
	return Pos{e.cur.L, 0}
}

func (e *Editor) cutLine() {
	if a, z, ok := e.selRange(); ok {
		e.clipSet(e.text(a, z))
		e.deleteSel()
		return
	}
	L := e.cur.L
	s := string(e.lines[L].r) + "\n"
	e.clipSet(s)
	if L+1 < len(e.lines) {
		e.edit(Pos{L, 0}, Pos{L + 1, 0}, "", 'x')
	} else if L > 0 {
		e.edit(Pos{L - 1, e.lineLen(L - 1)}, Pos{L, e.lineLen(L)}, "", 'x')
		e.cur.L--
	} else {
		e.edit(Pos{0, 0}, Pos{0, e.lineLen(0)}, "", 'x')
	}
	e.cur.C = min(e.cur.C, e.lineLen(e.cur.L))
	e.cur.L = min(e.cur.L, len(e.lines)-1)
	e.hasSel = false
}

// selLines is the inclusive range of lines the selection (or the cursor) touches.
func (e *Editor) selLines() (int, int) {
	a, z, ok := e.selRange()
	if !ok {
		return e.cur.L, e.cur.L
	}
	if z.C == 0 && z.L > a.L {
		z.L--
	}
	return a.L, z.L
}

func (e *Editor) shiftCols(L, c, d int) {
	for _, p := range []*Pos{&e.cur, &e.anchor} {
		if p.L == L && p.C >= c {
			p.C = max(p.C+d, c)
		}
	}
}

func (e *Editor) indent(back bool) {
	_, _, ok := e.selRange()
	if !back && !ok && !e.isItem(e.cur.L) {
		e.insert(e.tab(), 'x')
		return
	}
	first, last := e.selLines()
	kind := byte('x')
	for L := first; L <= last; L++ {
		r := e.lines[L].r
		n := 0
		switch {
		case !back && len(r) > 0:
			e.edit(Pos{L, 0}, Pos{L, 0}, "  ", kind)
			e.shiftCols(L, 0, 2)
			kind = 'g'
			continue
		case !back:
			continue
		}
		for n < 2 && n < len(r) && r[n] == ' ' {
			n++
		}
		if n == 0 && len(r) > 0 && r[0] == '\t' {
			n = 1
		}
		if n > 0 {
			e.edit(Pos{L, 0}, Pos{L, n}, "", kind)
			e.shiftCols(L, 0, -n)
			kind = 'g'
		}
	}
	e.want = -1
}

// moveLines shifts the selected lines (or the current one) up or down one line.
func (e *Editor) moveLines(d int) {
	first, last := e.selLines()
	if (d < 0 && first == 0) || (d > 0 && last+1 >= len(e.lines)) {
		return
	}
	block := e.text(Pos{first, 0}, Pos{last, e.lineLen(last)})
	if d < 0 {
		e.edit(Pos{first - 1, 0}, Pos{last, e.lineLen(last)}, block+"\n"+string(e.lines[first-1].r), 'x')
	} else {
		e.edit(Pos{first, 0}, Pos{last + 1, e.lineLen(last + 1)}, string(e.lines[last+1].r)+"\n"+block, 'x')
	}
	e.cur = e.clampPos(Pos{e.cur.L + d, e.cur.C})
	e.anchor = e.clampPos(Pos{e.anchor.L + d, e.anchor.C})
	e.brk = true
}

// isItem reports whether line L starts a list item, which Tab indents whole.
func (e *Editor) isItem(L int) bool {
	r := e.lines[L].r
	if e.lang == 'm' {
		end, _, ok := mdMarkerOK(mdUnquote(r), 0)
		return ok && end > 0
	}
	return e.lang == 't' && listRe.MatchString(string(r))
}

// tab is what the Tab key inserts: a tab where the language wants one.
func (e *Editor) tab() string {
	if e.code != nil && (e.code.name == "go" || e.code.name == "makefile") {
		return "\t"
	}
	return "  "
}

// commentMarks are what comments a line out in the language being written.
func (e *Editor) commentMarks() (string, string) {
	switch e.lang {
	case 't':
		return "// ", ""
	case 'm':
		if e.mdX&xComments != 0 {
			return "%% ", " %%"
		}
		return "<!-- ", " -->"
	}
	return e.code.comment()
}

func (e *Editor) toggleComment() {
	open, cl := e.commentMarks()
	bare := []rune(strings.TrimRight(open, " "))
	first, last := e.selLines()
	indentOf := func(r []rune) int {
		n := 0
		for n < len(r) && (r[n] == ' ' || r[n] == '\t') {
			n++
		}
		return n
	}
	all, col := true, -1
	for L := first; L <= last; L++ {
		r := e.lines[L].r
		n := indentOf(r)
		if n == len(r) {
			continue
		}
		if col < 0 || n < col {
			col = n
		}
		all = all && hasPrefixRunes(r[n:], string(bare))
	}
	if col < 0 {
		return
	}
	kind := byte('x')
	for L := first; L <= last; L++ {
		r := e.lines[L].r
		n := indentOf(r)
		switch {
		case n == len(r):
			continue
		case all:
			z := n + len(bare)
			if z < len(r) && r[z] == ' ' {
				z++
			}
			if t := strings.TrimRight(cl, " "); t != "" && strings.HasSuffix(strings.TrimRight(string(r), " "), strings.TrimSpace(t)) {
				end := len([]rune(strings.TrimRight(string(r), " ")))
				a := end - len([]rune(strings.TrimSpace(t)))
				if a > z && r[a-1] == ' ' {
					a--
				}
				e.edit(Pos{L, max(a, z)}, Pos{L, len(r)}, "", kind)
				kind = 'g'
			}
			e.edit(Pos{L, n}, Pos{L, z}, "", kind)
			e.shiftCols(L, n, n-z)
		default:
			if cl != "" {
				e.edit(Pos{L, len(r)}, Pos{L, len(r)}, cl, kind)
				kind = 'g'
			}
			e.edit(Pos{L, col}, Pos{L, col}, open, kind)
			e.shiftCols(L, col, len([]rune(open)))
		}
		kind = 'g'
	}
	e.want = -1
}

func (e *Editor) wordAt(p Pos) (Pos, Pos) {
	r := e.lines[p.L].r
	a, z := p.C, p.C
	if a >= len(r) && a > 0 {
		a, z = len(r)-1, len(r)-1
	}
	if len(r) == 0 {
		return p, p
	}
	cls := func(c rune) int {
		switch {
		case isWordRune(c):
			return 1
		case c == ' ' || c == '\t':
			return 2
		}
		return 3
	}
	k := cls(r[a])
	for a > 0 && cls(r[a-1]) == k {
		a--
	}
	for z < len(r) && cls(r[z]) == k {
		z++
	}
	return Pos{p.L, a}, Pos{p.L, z}
}

func (e *Editor) find(q string, from Pos, fwd bool) (Pos, Pos, bool) {
	if q == "" {
		return from, from, false
	}
	ci := q == strings.ToLower(q)
	qr := []rune(q)
	if ci {
		for i, c := range qr {
			qr[i] = unicode.ToLower(c)
		}
	}
	n := len(e.lines)
	if fwd {
		for off := 0; off <= n; off++ {
			L := (from.L + off) % n
			r := e.lines[L].r
			s := 0
			if off == 0 {
				s = from.C
			}
			for i := s; i+len(qr) <= len(r); i++ {
				if off == n && i >= from.C {
					break
				}
				if eqAt(r, i, qr, ci) {
					return Pos{L, i}, Pos{L, i + len(qr)}, true
				}
			}
		}
		return from, from, false
	}
	for off := 0; off <= n; off++ {
		L := ((from.L-off)%n + n) % n
		r := e.lines[L].r
		s := len(r) - len(qr)
		if off == 0 {
			s = min(s, from.C-1)
		}
		for i := s; i >= 0; i-- {
			if off == n && i <= from.C {
				break
			}
			if eqAt(r, i, qr, ci) {
				return Pos{L, i}, Pos{L, i + len(qr)}, true
			}
		}
	}
	return from, from, false
}

func (e *Editor) countMatches(q string) int {
	if q == "" {
		return 0
	}
	ci := q == strings.ToLower(q)
	qr := []rune(q)
	n := 0
	for _, l := range e.lines {
		n += countIn(l.r, qr, ci)
	}
	return n
}

func matchInfo(n int) string {
	if n == 1 {
		return "1 match"
	}
	if n == 0 {
		return "no match"
	}
	return fmt.Sprintf("%d matches", n)
}

func (e *Editor) askFind() {
	orig, origSel, origAnchor := e.cur, e.hasSel, e.anchor
	start := e.cur
	if a, _, ok := e.selRange(); ok {
		start = a
	}
	p := &prompt{label: "Find", text: []rune(e.search)}
	dead, deadVer := "", -1 // a query with no match: longer ones need no scan while the text is unchanged
	jump := func(q string, from Pos, fwd bool) {
		e.search, p.info = q, ""
		n := -1
		if q != "" {
			if deadVer == e.version && dead != "" && strings.HasPrefix(q, dead) && q == strings.ToLower(q) == (dead == strings.ToLower(dead)) {
				n = 0
			} else {
				n = e.countMatches(q)
			}
			p.info = matchInfo(n)
			if n == 0 {
				dead, deadVer = q, e.version
			}
		}
		if n == 0 {
			e.cur, e.hasSel, e.anchor = orig, origSel, origAnchor
		} else if a, z, ok := e.find(q, from, fwd); ok {
			e.anchor, e.cur, e.hasSel = a, z, true
			e.want = -1
		} else {
			e.cur, e.hasSel, e.anchor = orig, origSel, origAnchor
		}
	}
	p.onChange = func(q string) { jump(q, start, true) }
	p.onNext = func(fwd bool) {
		a, z, ok := e.selRange()
		from := e.cur
		if ok {
			from = a
			if fwd {
				from = z
			}
		}
		jump(string(p.text), from, fwd)
	}
	p.onEnter = func(q string) {}
	p.onCancel = func() { e.search, e.cur, e.hasSel, e.anchor = "", orig, origSel, origAnchor }
	e.prompt = p
	if e.search != "" {
		p.onChange(e.search)
	}
}

func (e *Editor) askReplace() {
	seed := e.selText()
	if seed == "" || strings.Contains(seed, "\n") {
		seed = e.search
	}
	find := &prompt{label: "Replace", text: []rune(seed)}
	find.info = matchInfo(e.countMatches(seed))
	find.onChange = func(q string) { find.info = matchInfo(e.countMatches(q)) }
	find.onEnter = func(q string) {
		if e.countMatches(q) == 0 {
			e.setMsg("no match")
			return
		}
		e.prompt = &prompt{label: "Replace " + q + " with", onEnter: func(rep string) { e.replaceFrom(q, rep, e.cur, e.countMatches(q)) }}
	}
	e.prompt = find
}

func (e *Editor) replaceFrom(q, rep string, from Pos, left int) {
	a, z, ok := e.find(q, from, true)
	if left <= 0 || !ok {
		e.hasSel = false
		e.setMsg("done")
		return
	}
	e.anchor, e.cur, e.hasSel = a, z, true
	e.want, e.follow = -1, true
	e.prompt = &prompt{label: "Replace? y yes · n skip · a all · esc stop", keys: "yna", info: fmt.Sprintf("%d left", left), choice: func(r rune) {
		switch r {
		case 'y':
			e.cur = e.edit(a, z, rep, 'x')
			e.replaceFrom(q, rep, e.cur, left-1)
		case 'n':
			e.replaceFrom(q, rep, z, left-1)
		case 'a':
			n, kind := 0, byte('x')
			for ; left > 0; left-- {
				a, z, ok := e.find(q, from, true)
				if !ok {
					break
				}
				from = e.edit(a, z, rep, kind)
				kind = 'g'
				n++
			}
			e.cur, e.hasSel = from, false
			e.setMsg("replaced %d", n)
		}
	}}
	e.prompt.onCancel = func() { e.hasSel = false }
}

func expandPath(s string) string {
	if s == "~" || strings.HasPrefix(s, "~/") {
		h, _ := os.UserHomeDir()
		return filepath.Join(h, s[1:])
	}
	return s
}

func (e *Editor) askSaveAs() {
	e.prompt = &prompt{label: "Save as", onEnter: func(s string) {
		s = strings.TrimSpace(s)
		if s == "" {
			return
		}
		abs, _ := filepath.Abs(expandPath(s))
		do := func() {
			e.path, e.mtime, e.ro = abs, stamp{}, false
			if st, err := os.Stat(abs); err == nil {
				e.ro = st.Mode().Perm()&0o200 == 0
			}
			if e.root = findRoot(filepath.Dir(abs)); e.root != "" {
				e.wiki = scanWiki(e.root)
			} else {
				e.wiki = nil
			}
			e.setLang()
			e.write()
		}
		if _, err := os.Stat(abs); err == nil {
			e.prompt = &prompt{label: filepath.Base(abs) + " exists — o overwrite · esc cancel", keys: "o", choice: func(rune) { do() }}
			return
		}
		do()
	}}
}

// guard runs do, first resolving any unsaved changes.
func (e *Editor) guard(do func()) {
	if e.autoSave() {
		do()
		return
	}
	name := "untitled"
	if e.path != "" {
		name = filepath.Base(e.path)
	}
	e.prompt = &prompt{label: name + " has unsaved changes — s save · d discard · esc cancel", keys: "sd", choice: func(r rune) {
		if r == 'd' || e.save() {
			do()
		}
	}}
}

func (e *Editor) openPath(path string) {
	e.guard(func() {
		prev := histEntry{e.path, e.cur}
		if err := e.load(path); err != nil {
			e.setMsg("open: %v", err)
			return
		}
		e.remember(prev.path, prev.cur)
		e.restoreCursor()
		if prev.path != "" {
			e.history = append(e.history, prev)
		}
		e.remember(e.path, e.cur)
	})
}

// followLink opens the [[wikilink]] under the cursor, or asks for a path.
func (e *Editor) followLink() {
	if e.lang == 'm' {
		if !e.mdFollow() {
			e.browse("", "")
		}
		return
	}
	r := e.lines[e.cur.L].r
	c := e.cur.C
	a, z := -1, -1
	for i := min(c, len(r)-1); i >= 1; i-- {
		if r[i] == '[' && r[i-1] == '[' {
			a = i + 1
			break
		}
		if r[i] == ']' && i+1 < len(r) && r[i+1] == ']' && i < c {
			break
		}
	}
	if a >= 0 {
		for i := a; i+1 < len(r); i++ {
			if r[i] == ']' && r[i+1] == ']' {
				z = i
				break
			}
		}
	}
	if a >= 0 && z >= a && c <= z+1 {
		name := string(r[a:z])
		name, _, _ = strings.Cut(name, "|")
		name, _, _ = strings.Cut(name, "#")
		if p := e.wiki.path(name); p != "" {
			e.openPath(p)
			return
		}
		e.setMsg("no note %q", name)
		return
	}
	e.browse("", "")
}

func (e *Editor) goBack() {
	if len(e.history) == 0 {
		e.setMsg("no previous note")
		return
	}
	e.guard(func() {
		h := e.history[len(e.history)-1]
		e.history = e.history[:len(e.history)-1]
		if e.load(h.path) == nil {
			e.cur = e.clampPos(h.cur)
		}
	})
}
