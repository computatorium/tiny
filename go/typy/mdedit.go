package main

import (
	"fmt"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"unicode"
	"unicode/utf8"
)

func (e *Editor) mdKey(ev event) bool {
	switch {
	case ev.name == "enter" && !ev.alt:
		return e.mdNewline()
	case ev.name == "tab", ev.name == "btab":
		return e.mdTab(ev.name == "btab")
	case ev.name != "rune":
	case ev.ctl && ev.r == 'b':
		e.mdToggle("**")
		return true
	case ev.alt && ev.r == 'i':
		e.mdToggle("*")
		return true
	case ev.alt && ev.r == 'c':
		e.mdToggle("`")
		return true
	case ev.alt && ev.r == 'x':
		e.mdTask()
		return true
	case ev.alt && ev.r >= '0' && ev.r <= '6':
		e.mdHeading(int(ev.r - '0'))
		return true
	case ev.alt && ev.r == 'm':
		e.mdSettings("")
		return true
	}
	return false
}

func (e *Editor) mdPrefix(L int) (pfx string, marker bool) {
	l := e.lines[L]
	var b strings.Builder
	for i := 0; i < int(l.md.pfx) && i < len(l.r); i++ {
		c := l.r[i]
		switch s := l.sty[i]; {
		case s == sQuoteBar:
			marker = true
			b.WriteRune(c)
		case s == sMarker && isDigit(c):
			j := i
			for j < len(l.r) && isDigit(l.r[j]) {
				j++
			}
			n, _ := strconv.Atoi(string(l.r[i:j]))
			b.WriteString(strconv.Itoa(n + 1))
			i, marker = j-1, true
		case s == sMarker:
			marker = true
			b.WriteRune(c)
		case s == sTask || s == sTaskDone:
			b.WriteString("[ ]")
			i += 2
		case c == ' ' || c == '\t':
			b.WriteRune(c)
		default:
			return "", false
		}
	}
	return b.String(), marker
}

func (e *Editor) mdNewline() bool {
	L := e.cur.L
	if e.hasSel {
		return false
	}
	e.lexTo(L)
	l := e.lines[L]
	switch l.md.kind {
	case mkFence:
		if e.cur.C != len(l.r) || mdStateOf(l.out).kind != 'F' {
			return false
		}
		e.lexTo(len(e.lines) - 1)
		if mdStateOf(e.lines[len(e.lines)-1].out).kind != 'F' {
			return false // something below closes it
		}
		ind := string(l.r[:int(l.md.pfx)])
		for i, c := range ind { // under a list marker the fence is indented, not bulleted
			if c != ' ' && c != '>' {
				ind = ind[:i] + strings.Repeat(" ", utf8.RuneCountInString(ind[i:]))
				break
			}
		}
		fence := strings.TrimRight(string(l.r[int(l.md.pfx):]), " ")
		fence = fence[:len(fence)-len(strings.TrimLeft(fence, "`~"))]
		e.cur = e.edit(e.cur, e.cur, "\n"+ind+"\n"+ind+fence, 'x')
		e.cur = Pos{L + 1, utf8.RuneCountInString(ind)}
		e.want = -1
		return true
	case mkPara, mkBlank:
	default:
		return false
	}
	pfx, marker := e.mdPrefix(L)
	if !marker || e.cur.C < int(l.md.pfx) {
		return false
	}
	if strings.TrimSpace(string(l.r[int(l.md.pfx):])) == "" { // an empty item: leave the list, a level at a time
		out := ""
		if ls := mdStateOf(l.out).lists; len(ls) > 1 {
			w := int(ls[len(ls)-1]) - int(ls[len(ls)-2]) // this item's marker is as wide as its parent's indent
			if lead := len(pfx) - len(strings.TrimLeft(pfx, " ")); lead >= w {
				out = pfx[w:]
				if strings.TrimSpace(out) == "" {
					out = ""
				}
			}
		} else if q := strings.LastIndex(pfx, ">"); q >= 0 && strings.Trim(pfx[q+1:], " ") != "" {
			out = pfx[:q+1] + " " // a list inside a quote: back to the quote
		}
		e.cur = e.edit(Pos{L, 0}, Pos{L, len(l.r)}, out, 'x')
		e.want = -1
		return true
	}
	e.cur = e.edit(e.cur, e.cur, "\n"+pfx, 'x')
	e.want = -1
	e.mdRenumber(e.cur.L)
	return true
}

var mdOrdRe = regexp.MustCompile(`^([ >]*?)(\d{1,9})([.)])( +)`)

// mdRenumber makes the numbered items after line L count on from it.
func (e *Editor) mdRenumber(L int) {
	m := mdOrdRe.FindStringSubmatch(string(e.lines[L].r))
	if m == nil {
		return
	}
	n, _ := strconv.Atoi(m[2])
	for k := L + 1; k < len(e.lines) && k < L+500; k++ {
		s := string(e.lines[k].r)
		q := mdOrdRe.FindStringSubmatch(s)
		switch {
		case q != nil && q[1] == m[1] && q[3] == m[3]:
			n++
			if want := strconv.Itoa(n); q[2] != want {
				a := utf8.RuneCountInString(q[1])
				e.edit(Pos{k, a}, Pos{k, a + len(q[2])}, want, 'g')
			}
		case strings.HasPrefix(s, m[1]+" ") && strings.TrimSpace(s) != "": // inside an item
		default:
			return
		}
	}
}

// mdTable is the range of lines of the table line L belongs to.
func (e *Editor) mdTable(L int) (int, int, bool) {
	isRow := func(k int) bool {
		if k < 0 || k >= len(e.lines) {
			return false
		}
		e.lexTo(k)
		kind := e.lines[k].md.kind
		return kind == mkTHead || kind == mkTDelim || kind == mkTRow
	}
	if !isRow(L) {
		return 0, 0, false
	}
	a, z := L, L
	for isRow(a-1) && L-a < 2000 {
		a--
	}
	for isRow(z+1) && z-L < 2000 {
		z++
	}
	return a, z, true
}

// mdAlign reads a delimiter cell: l, c, r, or 0 for no alignment.
func mdAlign(cell string) byte {
	cell = strings.TrimSpace(cell)
	l, r := strings.HasPrefix(cell, ":"), strings.HasSuffix(cell, ":")
	switch {
	case l && r:
		return 'c'
	case r:
		return 'r'
	case l:
		return 'l'
	}
	return 0
}

func (e *Editor) mdFormatTable(a, z int) [][][2]int {
	rows := make([][]string, 0, z-a+1)
	pfx := make([]string, 0, z-a+1)
	cols := 0
	for L := a; L <= z; L++ {
		l := e.lines[L]
		p := int(l.md.pfx)
		var cells []string
		for _, c := range mdCells(l.r, p) {
			cells = append(cells, strings.TrimSpace(string(l.r[c[0]:c[1]])))
		}
		rows, pfx = append(rows, cells), append(pfx, string(l.r[:p]))
		cols = max(cols, len(cells))
	}
	w := make([]int, cols)
	al := make([]byte, cols)
	for i, cells := range rows {
		for c, t := range cells {
			if e.lines[a+i].md.kind == mkTDelim {
				al[c] = mdAlign(t)
			} else {
				w[c] = max(w[c], strWidth(t))
			}
		}
	}
	pos := make([][][2]int, len(rows))
	kind := byte('x')
	for i, cells := range rows {
		var b strings.Builder
		b.WriteString(pfx[i])
		n := utf8.RuneCountInString(pfx[i])
		for c := range cols {
			t := ""
			if c < len(cells) {
				t = cells[c]
			}
			wc := max(w[c], 3)
			if e.lines[a+i].md.kind == mkTDelim {
				t = strings.Repeat("-", wc)
				if al[c] == 'l' || al[c] == 'c' {
					t = ":" + t[1:]
				}
				if al[c] == 'r' || al[c] == 'c' {
					t = t[:len(t)-1] + ":"
				}
			}
			pad := wc - strWidth(t)
			lp := 0
			switch al[c] {
			case 'r':
				lp = pad
			case 'c':
				lp = pad / 2
			}
			b.WriteString("| " + strings.Repeat(" ", lp))
			start := n + 2 + lp
			b.WriteString(t + strings.Repeat(" ", pad-lp) + " ")
			pos[i] = append(pos[i], [2]int{start, start + utf8.RuneCountInString(t)})
			n = start + utf8.RuneCountInString(t) + pad - lp + 1
		}
		b.WriteString("|")
		if s := b.String(); s != string(e.lines[a+i].r) {
			e.edit(Pos{a + i, 0}, Pos{a + i, e.lineLen(a + i)}, s, kind)
			kind = 'g'
		}
	}
	return pos
}

func (e *Editor) mdTab(back bool) bool {
	if e.hasSel && e.anchor.L != e.cur.L {
		return false
	}
	a, z, ok := e.mdTable(e.cur.L)
	if !ok {
		return false
	}
	l := e.lines[e.cur.L]
	cell := 0
	for i, c := range mdCells(l.r, int(l.md.pfx)) {
		if e.cur.C >= c[0] {
			cell = i
		}
	}
	e.brk = true
	pos := e.mdFormatTable(a, z)
	row := e.cur.L - a
	step := func() bool {
		if back {
			if cell--; cell < 0 {
				row--
				if row < 0 {
					return false
				}
				cell = len(pos[row]) - 1
			}
		} else if cell++; cell >= len(pos[row]) {
			row, cell = row+1, 0
		}
		return true
	}
	for step() && row < len(pos) && e.lines[a+row].md.kind == mkTDelim {
	}
	if row < 0 || cell < 0 {
		row, cell = 0, 0
	}
	if row >= len(pos) { // past the last cell: a new row
		last := e.lines[z]
		s := string(last.r[:int(last.md.pfx)])
		for _, c := range pos[len(pos)-1] {
			s += "| " + strings.Repeat(" ", max(c[1]-c[0], 3)) + " "
		}
		e.edit(Pos{z, e.lineLen(z)}, Pos{z, e.lineLen(z)}, "\n"+s+"|", 'g')
		c := utf8.RuneCountInString(string(last.r[:int(last.md.pfx)])) + 2
		e.cur, e.hasSel, e.want = Pos{z + 1, c}, false, -1
		return true
	}
	c := pos[row][min(cell, len(pos[row])-1)]
	e.anchor, e.cur, e.hasSel, e.want = Pos{a + row, c[0]}, Pos{a + row, c[1]}, c[1] > c[0], -1
	return true
}

func (e *Editor) mdToggle(m string) {
	n := utf8.RuneCountInString(m)
	a, z, ok := e.selRange()
	if !ok {
		a, z = e.wordAt(e.cur)
		if r := e.lines[a.L].r; a == z || !isWordRune(r[a.C]) {
			e.cur = e.edit(e.cur, e.cur, m+m, 'x')
			e.cur.C -= n
			e.hasSel, e.want = false, -1
			return
		}
	}
	if a.L != z.L {
		e.setMsg("select within one line to format it")
		return
	}
	r := e.lines[a.L].r
	in := string(r[a.C:z.C])
	e.brk = true
	switch {
	case strings.HasPrefix(in, m) && strings.HasSuffix(in, m) && len(in) >= 2*len(m): // the markers are selected too
		e.edit(a, z, in[len(m):len(in)-len(m)], 'x')
		z.C -= 2 * n
	case a.C >= n && z.C+n <= len(r) && string(r[a.C-n:a.C]) == m && string(r[z.C:z.C+n]) == m &&
		!(n == 1 && (a.C > n && string(r[a.C-n-1:a.C-n]) == m) != (z.C+n < len(r) && string(r[z.C+n:z.C+n+1]) == m)):
		e.edit(Pos{a.L, a.C - n}, Pos{a.L, z.C + n}, in, 'x')
		a.C, z.C = a.C-n, z.C-n
	default:
		e.edit(a, z, m+in+m, 'x')
		a.C, z.C = a.C+n, z.C+n
	}
	e.anchor, e.cur, e.hasSel, e.want = a, z, true, -1
}

var mdHeadRe = regexp.MustCompile(`^((?:\s{0,3}>\s?)*\s{0,3})(#{1,6}(?:\s+|$))?`)

func (e *Editor) mdHeading(level int) {
	first, last := e.selLines()
	kind := byte('x')
	for L := first; L <= last; L++ {
		s := string(e.lines[L].r)
		m := mdHeadRe.FindStringSubmatch(s)
		if strings.TrimSpace(s) == "" && first != last {
			continue
		}
		want := strings.Repeat("#", level) + " "
		if level == 0 || strings.TrimSpace(m[2]) == strings.Repeat("#", level) {
			want = ""
		}
		a := utf8.RuneCountInString(m[1])
		old := utf8.RuneCountInString(m[2])
		e.edit(Pos{L, a}, Pos{L, a + old}, want, kind)
		e.shiftCols(L, a, len(want)-old)
		kind = 'g'
	}
	e.want = -1
}

var mdTaskRe = regexp.MustCompile(`^((?:\s{0,3}>\s?)*\s*)(?:([-*+]|\d{1,9}[.)])(\s+))?(\[(.)\]\s)?`)

func (e *Editor) mdTask() {
	first, last := e.selLines()
	kind := byte('x')
	for L := first; L <= last; L++ {
		s := string(e.lines[L].r)
		if strings.TrimSpace(s) == "" && first != last {
			continue
		}
		m := mdTaskRe.FindStringSubmatchIndex(s)
		col := func(b int) int { return utf8.RuneCountInString(s[:b]) }
		switch {
		case m[8] >= 0: // a task: flip it
			box := "x"
			if s[m[10]:m[11]] != " " {
				box = " "
			}
			e.edit(Pos{L, col(m[10])}, Pos{L, col(m[11])}, box, kind)
		case m[4] >= 0: // a list item: give it a box
			e.edit(Pos{L, col(m[7])}, Pos{L, col(m[7])}, "[ ] ", kind)
			e.shiftCols(L, col(m[7]), 4)
		default:
			e.edit(Pos{L, col(m[3])}, Pos{L, col(m[3])}, "- [ ] ", kind)
			e.shiftCols(L, col(m[3]), 6)
		}
		kind = 'g'
	}
	e.want = -1
}

var urlRe = regexp.MustCompile(`^(https?://|mailto:|www\.)\S+$`)

// mdPaste turns a URL pasted over selected words into a link to it.
func (e *Editor) mdPaste(s string) bool {
	a, z, ok := e.selRange()
	s = strings.TrimSpace(s)
	if e.lang != 'm' || !ok || a.L != z.L || !urlRe.MatchString(s) || urlRe.MatchString(e.text(a, z)) {
		return false
	}
	e.cur = e.edit(a, z, "["+e.text(a, z)+"]("+s+")", 'x')
	e.hasSel, e.want = false, -1
	return true
}

type heading struct {
	L, C, lvl int
	text      string
}

func (e *Editor) headings() []heading {
	e.lexTo(len(e.lines) - 1)
	var out []heading
	for L, l := range e.lines {
		j := 0
		for j < len(l.r) && (l.r[j] == ' ' || l.r[j] == '\t') {
			j++
		}
		switch e.lang {
		case 't':
			if j == len(l.r) || l.r[j] != '=' || l.sty[j] != sMarker {
				continue
			}
			k := j
			for k < len(l.r) && l.r[k] == '=' {
				k++
			}
			out = append(out, heading{L, j, k - j, strings.TrimSpace(string(l.r[k:]))})
		case 'm':
			if l.md.kind == mkHead {
				out = append(out, heading{L, j, int(l.md.lvl), mdVisible(l, int(l.md.pfx))})
			}
		default:
			if c := slices.Index(l.sty, sDef); c >= 0 && j < len(l.r) {
				out = append(out, heading{L, c, 1 + min(j/2, 5), strings.TrimSpace(string(l.r))})
			}
		}
	}
	return out
}

// mdVisible is the text of a line from a as a reader sees it, without syntax.
func mdVisible(l *Line, a int) string {
	var b strings.Builder
	for i := a; i < len(l.r); i++ {
		if i >= len(l.fl) || l.fl[i]&fHide == 0 {
			b.WriteRune(l.r[i])
		}
	}
	return strings.TrimSpace(b.String())
}

// mdSlug is the anchor GitHub and most renderers give a heading.
func mdSlug(s string) string {
	var b strings.Builder
	for _, r := range strings.ToLower(strings.TrimSpace(s)) {
		switch {
		case unicode.IsLetter(r) || unicode.IsDigit(r) || r == '-' || r == '_':
			b.WriteRune(r)
		case r == ' ':
			b.WriteByte('-')
		}
	}
	return b.String()
}

// goHeading moves to the heading called name (as written or as an anchor).
func (e *Editor) goHeading(name string) bool {
	want := mdSlug(name)
	for _, h := range e.headings() {
		if mdSlug(h.text) == want {
			e.moveTo(Pos{h.L, 0}, false)
			e.want, e.follow = -1, true
			return true
		}
	}
	return false
}

var mdLinkRes = []*regexp.Regexp{
	regexp.MustCompile(`!?\[\[([^\]\[]+)\]\]`),                                     // 0 [[wikilink]]
	regexp.MustCompile(`\[\^([^\]\s\[]+)\]`),                                       // 1 [^note]
	regexp.MustCompile(`!?\[[^\]\[]*\]\(\s*<?([^)\s>]*)>?(?:\s+["'(][^)]*)?\s*\)`), // 2 [text](dest)
	regexp.MustCompile(`\[[^\]\[]+\]\[([^\]\[]*)\]`),                               // 3 [text][label]
	regexp.MustCompile(`<((?:https?://|mailto:)[^>\s]+)>`),                         // 4 <autolink>
	regexp.MustCompile(`(?:https?://|www\.)[^\s<>"` + "`" + `]+`),                  // 5 bare
	regexp.MustCompile(`\[([^\]\[]+)\]`),                                           // 6 [shortcut]
}

func (e *Editor) mdLinkAt(p Pos) (int, string) {
	s := string(e.lines[p.L].r)
	at := len(string(e.lines[p.L].r[:p.C]))
	for kind, re := range mdLinkRes {
		for _, m := range re.FindAllStringSubmatchIndex(s, -1) {
			if at < m[0] || at > m[1] {
				continue
			}
			t := s[m[0]:m[1]]
			if len(m) > 2 && m[2] >= 0 {
				t = s[m[2]:m[3]]
			}
			return kind, strings.TrimRight(t, ".,;")
		}
	}
	return -1, ""
}

// openExternal hands a URL or a file to the system.
func openExternal(target string) error {
	cmd := "xdg-open"
	if runtime.GOOS == "darwin" {
		cmd = "open"
	}
	return exec.Command(cmd, target).Start()
}

func (e *Editor) mdFollow() bool {
	kind, t := e.mdLinkAt(e.cur)
	switch kind {
	case 0:
		t, _, _ = strings.Cut(t, "|")
		name, head, _ := strings.Cut(t, "#")
		name = strings.TrimSpace(name)
		if name == "" {
			if !e.goHeading(head) {
				e.setMsg("no heading %q", head)
			}
			return true
		}
		p := e.wiki.path(name)
		if p == "" {
			if p = filepath.Join(filepath.Dir(e.path), name); filepath.Ext(name) == "" {
				p += ".md" // a note that does not exist yet: typing in it makes it
			}
		}
		e.mdOpen(p, head)
	case 1:
		def := "[^" + t + "]:"
		for L, l := range e.lines {
			s := strings.TrimLeft(string(l.r), " >")
			if isDef := strings.HasPrefix(s, def); isDef != strings.HasPrefix(strings.TrimLeft(string(e.lines[e.cur.L].r), " >"), def) &&
				(isDef || strings.Contains(s, "[^"+t+"]")) {
				e.moveTo(Pos{L, strings.Index(string(l.r), "[^"+t+"]")}, false)
				e.want = -1
				return true
			}
		}
		e.setMsg("no footnote [^%s]", t)
	case 3, 6:
		if kind == 3 && t == "" {
			return false
		}
		for _, l := range e.lines {
			if k, dest := l.mdDef(); k == mdLabel(t) {
				e.mdGo(dest)
				return true
			}
		}
		if kind == 6 {
			return false
		}
		e.setMsg("no link definition [%s]", t)
	case 2, 4, 5:
		e.mdGo(t)
	default:
		return false
	}
	return true
}

// mdGo opens a link's destination.
func (e *Editor) mdGo(dest string) {
	switch {
	case dest == "":
		e.setMsg("the link has no destination")
	case strings.HasPrefix(dest, "#"):
		if !e.goHeading(dest[1:]) {
			e.setMsg("no heading %s", dest)
		}
	case strings.Contains(dest, "://") || strings.HasPrefix(dest, "mailto:") || strings.HasPrefix(dest, "www."):
		if strings.HasPrefix(dest, "www.") {
			dest = "https://" + dest
		}
		if err := openExternal(dest); err != nil {
			e.setMsg("%v", err)
		} else {
			e.setMsg("opened %s", dest)
		}
	default:
		p, head, _ := strings.Cut(dest, "#")
		if u, err := url.PathUnescape(p); err == nil {
			p = u
		}
		e.mdOpen(e.mdPath(p), head)
	}
}

func (e *Editor) mdPath(p string) string {
	switch {
	case strings.HasPrefix(p, "@/"):
		return filepath.Join(e.vault, "content", p[2:])
	case strings.HasPrefix(p, "/"):
		if q := filepath.Join(e.vault, p); e.vault != "" && exists(q) {
			return q
		}
		return p
	}
	return filepath.Join(filepath.Dir(e.path), p)
}

func exists(p string) bool { _, err := os.Stat(p); return err == nil }

func (e *Editor) mdOpen(p, head string) {
	if ext := strings.ToLower(filepath.Ext(p)); binaryExt[ext] || ext == ".svg" || ext == ".html" {
		if !exists(p) {
			e.setMsg("no file %s", filepath.Base(p))
		} else if err := openExternal(p); err != nil {
			e.setMsg("%v", err)
		}
		return
	}
	if st, err := os.Stat(p); err == nil && st.IsDir() {
		e.browse(p, "")
		return
	}
	if same, _ := filepath.Abs(p); same == e.path {
		if head != "" && !e.goHeading(head) {
			e.setMsg("no heading %q", head)
		}
		return
	}
	e.openPath(p)
	if head != "" && e.pick == nil && e.prompt == nil {
		e.goHeading(head)
	}
}

func (e *Editor) mdSettings(sel string) {
	p := &picker{mode: 'h', title: "Markdown — " + e.mdName + "  ·  ↵ chooses a flavour or switches an extension", stale: true, selName: sel}
	add := func(text, note string, act func()) {
		it := newItem(text)
		it.base, it.note, it.act = 0, note, act
		p.items = append(p.items, it)
	}
	mark := func(on bool) string {
		if on {
			return "● "
		}
		return "○ "
	}
	set := func(spec, sel string) func() {
		return func() {
			e.mdSpec = spec
			e.saveConfig()
			e.setLang()
			e.mdSettings(sel)
		}
	}
	base, _, _ := strings.Cut(e.mdSpec+" ", " ")
	if strings.ContainsAny(base, "+-") {
		base = ""
	}
	add(mark(base == "")+"auto", "by where the file lives: an Obsidian vault, a Zola or Hugo site, else gfm", set("", "● auto"))
	for _, ps := range mdPresets {
		add(mark(base == ps.name)+ps.name, ps.doc, set(ps.name, "● "+ps.name))
	}
	for i, x := range mdExts {
		on := e.mdX&(1<<i) != 0
		sign := "+"
		if on {
			sign = "-"
		}
		keep := strings.Fields(e.mdSpec) // the same setting, with this extension the other way
		keep = slices.DeleteFunc(keep, func(w string) bool { return strings.TrimLeft(w, "+-") == x[0] })
		add(mark(on)+x[0], x[1], set(strings.Join(append(keep, sign+x[0]), " "), mark(!on)+x[0]))
	}
	e.closePick()
	e.pick = p
}

var (
	mdFenceRe   = regexp.MustCompile("^[ >]*(?:[-*+] +|\\d+[.)] +)*(?:```+|~~~+)([\\w+#.-]*)$")
	mdCalloutRe = regexp.MustCompile(`^[ >]*> *\[!(\w*)$`)
	mdTagRe     = regexp.MustCompile(`(?:^|[\s(])#([\pL\d_/-]*[\pL_][\pL\d_/-]*)`)
	mdFootRe    = regexp.MustCompile(`^[ >]*\[\^([^\]\s]+)\]:`)
	mdKeyRe     = regexp.MustCompile(`^([A-Za-z_-]*)$`)
	imageExts   = []string{".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".avif", ".bmp"}
	mdFrontKeys = [][2]string{{"title", "the document's title"}, {"date", "when it was written"}, {"updated", "when it was last changed"},
		{"tags", "a list of tags"}, {"aliases", "other names [[links]] find it by"}, {"draft", "true keeps it unpublished"},
		{"description", "a summary, for search engines and listings"}, {"author", "who wrote it"}, {"categories", "a list of categories"},
		{"slug", "the name in its address"}, {"lang", "the language it is written in"}, {"layout", "the template that renders it"},
		{"weight", "its place among its siblings"}, {"cssclasses", "CSS classes Obsidian gives the note"}, {"publish", "whether Obsidian Publish shows it"},
		{"summary", "a teaser"}, {"template", "the template that renders it"}, {"taxonomies", "tags and categories, in Zola"}, {"extra", "anything else, in Zola"}}
)

func (e *Editor) mdComplete(force bool) {
	L := e.cur.L
	line := e.lines[L].r
	if e.hasSel || e.cur.C < len(line) && isIdCont(line[e.cur.C]) {
		return
	}
	e.lexTo(L)
	pre := string(line[:e.cur.C])
	col := func(b int) int { return utf8.RuneCountInString(pre[:b]) }
	doc := func(kind byte, name, sig, ins, text string) *tyDoc {
		return &tyDoc{kind: kind, name: name, sig: sig, ins: ins, doc: text}
	}
	show := func(docs []*tyDoc, from int, bonus func(*tyDoc) int) {
		if bonus == nil {
			bonus = func(*tyDoc) int { return 0 }
		}
		typed := pre[from:]
		e.showComp(rankDocs(typed, docs, bonus), Pos{L, col(from)}, typed)
	}
	kind := e.lines[L].md.kind
	var docs []*tyDoc
	switch {
	case kind == mkCode || kind == mkMath || kind == mkHTML:
		return
	case kind == mkFront || kind == mkFrontD:
		if m := mdKeyRe.FindStringSubmatch(pre); m != nil && (force || m[1] != "") {
			for _, k := range mdFrontKeys {
				docs = append(docs, doc('p', k[0], k[0]+":", k[0]+": ", k[1]))
			}
			show(docs, 0, nil)
		}
		return
	}
	if m := mdFenceRe.FindStringSubmatchIndex(pre); m != nil && e.cur.C == len(line) {
		for _, d := range langs {
			docs = append(docs, doc('k', d.name, d.name, d.name, "code block in "+strings.Join(d.names, ", ")))
		}
		show(docs, m[2], nil)
		return
	}
	if m := mdCalloutRe.FindStringSubmatchIndex(pre); m != nil && e.mdX&xCallouts != 0 {
		for _, c := range mdCallouts {
			docs = append(docs, doc('v', c.name, c.glyph+" "+c.name, c.name+"] ", "callout"+map[bool]string{true: " · also " + c.also}[c.also != ""]))
		}
		show(docs, m[2], nil)
		return
	}
	if i := strings.LastIndex(pre, "[["); i >= 0 && e.mdX&xWiki != 0 && !strings.Contains(pre[i:], "]]") {
		in := pre[i+2:]
		if strings.Contains(in, "|") {
			return
		}
		if note, _, ok := strings.Cut(in, "#"); ok { // a heading of that note, or of this one
			for _, h := range e.noteHeadings(note) {
				docs = append(docs, doc('l', h.text, strings.Repeat("#", h.lvl)+" "+h.text, h.text+"]]", "heading"))
			}
			show(docs, i+2+len(note)+1, nil)
			return
		}
		for _, n := range e.wiki.notes() {
			docs = append(docs, doc('P', n[0], n[0], n[0]+"]]", n[1]))
		}
		show(docs, i+2, nil)
		return
	}
	if i := strings.LastIndex(pre, "]("); i >= 0 && !strings.ContainsAny(pre[i:], ") ") {
		in := pre[i+2:]
		switch {
		case strings.HasPrefix(in, "#"):
			for _, h := range e.headings() {
				s := mdSlug(h.text)
				docs = append(docs, doc('l', s, strings.Repeat("#", h.lvl)+" "+h.text, s, "heading on line "+strconv.Itoa(h.L+1)))
			}
			show(docs, i+3, nil)
		case !strings.Contains(in, ":"):
			var exts []string
			if b := strings.LastIndex(pre[:i], "["); b > 0 && pre[b-1] == '!' {
				exts = imageExts
			}
			show(e.pathDocs(in, exts), i+2, dirLast)
		}
		return
	}
	if i := strings.LastIndex(pre, "[^"); i >= 0 && e.mdX&xFootnotes != 0 && !strings.ContainsAny(pre[i:], "] ") {
		for k, l := range e.lines {
			if m := mdFootRe.FindStringSubmatch(string(l.r)); m != nil {
				docs = append(docs, doc('l', m[1], "[^"+m[1]+"]", m[1]+"]", fitHead(strings.TrimSpace(string(l.r[min(len(m[0]), len(l.r)):])), 50)+" · line "+strconv.Itoa(k+1)))
			}
		}
		show(docs, i+2, nil)
		return
	}
	if i := strings.LastIndex(pre, "]["); i >= 0 && !strings.ContainsAny(pre[i+1:], "]") {
		for _, l := range e.lines {
			if k, dest := l.mdDef(); k != "" {
				docs = append(docs, doc('l', k, "["+k+"]", k+"]", dest))
			}
		}
		show(docs, i+2, nil)
		return
	}
	a := e.cur.C // the word being typed, and what comes right before it
	for a > 0 && (isIdCont(line[a-1]) || strings.ContainsRune("/-+", line[a-1])) {
		a--
	}
	from := len(string(line[:a]))
	lead := rune(0)
	if a > 0 {
		lead = line[a-1]
	}
	switch {
	case lead == '#' && e.mdX&xTags != 0 && (a == 1 || unicode.IsSpace(line[a-2]) || line[a-2] == '(') && (a < e.cur.C || force):
		seen := map[string]bool{pre[from:]: true}
		for _, l := range e.lines {
			if !hasRunes(l.r, "#") {
				continue
			}
			for _, m := range mdTagRe.FindAllStringSubmatch(string(l.r), -1) {
				if !seen[m[1]] && !strings.HasPrefix(strings.TrimLeft(string(l.r), " >"), "#"+m[1]+" ") {
					seen[m[1]] = true
					docs = append(docs, doc('l', m[1], "#"+m[1], m[1], "tag"))
				}
			}
		}
		show(docs, from, nil)
	case lead == ':' && e.mdX&xEmoji != 0 && (a == 1 || !isIdCont(line[a-2])) && (e.cur.C-a >= 2 || force):
		for name, g := range mdEmoji {
			docs = append(docs, doc('v', name, g+"  :"+name+":", name+":", "emoji"))
		}
		slices.SortFunc(docs, func(x, y *tyDoc) int { return strings.Compare(x.name, y.name) })
		show(docs, from, nil)
	case force && strings.TrimSpace(pre) == "" || force && a < e.cur.C:
		for _, d := range mdDocs() {
			if d.ins != "" && e.mdX&d.ext == d.ext {
				docs = append(docs, d)
			}
		}
		show(docs, from, nil)
	}
}

// notes lists the notes of the index by name, with where each one is.
func (w *wikiIndex) notes() [][2]string {
	if w == nil {
		return nil
	}
	if w.list == nil {
		seen := map[string]bool{}
		for k, p := range w.keys {
			if !seen[p] && !strings.HasPrefix(k, "file:") {
				seen[p] = true
				rel, _ := filepath.Rel(w.root, p)
				w.list = append(w.list, [2]string{strings.TrimSuffix(filepath.Base(p), filepath.Ext(p)), rel})
			}
		}
		slices.SortFunc(w.list, func(a, b [2]string) int { return strings.Compare(a[0], b[0]) })
	}
	return w.list
}

func (e *Editor) noteHeadings(name string) []heading {
	if strings.TrimSpace(name) == "" {
		return e.headings()
	}
	p := e.wiki.path(name)
	if p == "" {
		return nil
	}
	var out []heading
	fence := false
	for _, ln := range strings.Split(string(readHead(p, 256<<10)), "\n") {
		t := strings.TrimSpace(ln)
		if strings.HasPrefix(t, "```") || strings.HasPrefix(t, "~~~") {
			fence = !fence
		}
		if h := strings.TrimLeft(t, "#"); !fence && len(h) < len(t) && len(t)-len(h) <= 6 && strings.HasPrefix(h, " ") {
			out = append(out, heading{lvl: len(t) - len(h), text: strings.TrimSpace(strings.TrimRight(h, "# "))})
		}
	}
	return out
}

func mdLint(text []string, path, vault string, c *mdCtx) []diag {
	lines := make([]*Line, len(text))
	state := "^"
	slugs := map[string]bool{}
	foots, footUsed := map[string]int{}, map[string]bool{}
	var diags []diag
	add := func(L, a, z int, warn bool, f string, args ...any) {
		if len(diags) < 200 {
			diags = append(diags, diag{L: L, C0: a, C1: z, warn: warn, msg: fmt.Sprintf(f, args...)})
		}
	}
	open, openAt := byte(0), 0
	for L, s := range text {
		l := newLine([]rune(s))
		lines[L] = l
		var next []rune
		if L+1 < len(text) {
			next = []rune(text[L+1])
		}
		was := mdStateOf(state).kind
		state = mdLexLine(l, state, next, c)
		if k := mdStateOf(state).kind; k != was && k != 0 && k != 'H' {
			open, openAt = k, L
		} else if k == 0 {
			open = 0
		}
		if L == 0 && l.md.kind == mkFrontD {
			open, openAt = 'y', 0
		}
		if l.md.kind == mkHead {
			slugs[mdSlug(mdVisible(l, int(l.md.pfx)))] = true
		}
		if m := mdFootRe.FindStringSubmatch(s); m != nil && l.md.kind == mkPara {
			if _, dup := foots[m[1]]; dup {
				add(L, 0, len(m[0]), true, "footnote [^%s] is defined twice", m[1])
			}
			foots[m[1]] = L
		}
	}
	if open != 0 {
		what := map[byte]string{'F': "code block is never closed", 'M': "$$ maths is never closed", 'C': "<!-- comment is never closed",
			'%': "%% comment is never closed", 'y': "front matter is never closed with ---", 't': "front matter is never closed with +++"}[open]
		add(openAt, 0, len(lines[openAt].r), false, "%s", what)
	}
	dir := filepath.Dir(path)
	for L, l := range lines {
		if l.md.kind != mkPara && l.md.kind != mkHead && l.md.kind != mkTRow && l.md.kind != mkTHead {
			continue
		}
		r := l.r
		for i := 0; i < len(r); i++ {
			j := i
			for j < len(r) && l.sty[j] == l.sty[i] && l.fl[j]&fHide == l.fl[i]&fHide {
				j++
			}
			t := string(r[i:j])
			switch s := l.sty[i]; {
			case s == sWikiBad:
				add(L, i, j, true, "no note called %q — ^O on it makes one", t)
			case s == sFoot && strings.HasPrefix(t, "[^") && strings.HasSuffix(t, "]"):
				id := strings.Trim(t, "[^]")
				footUsed[id] = true
				if _, ok := foots[id]; !ok {
					add(L, i, j, false, "no footnote [^%s]: is defined", id)
				}
			case s == sLabel && l.fl[i]&fHide != 0 && strings.HasPrefix(t, "[") && i > 0 && r[i-1] == ']':
				label := strings.Trim(t, "[]")
				if label == "" { // [text][]: the text is the label
					a := i - 1
					for a > 0 && r[a-1] != '[' {
						a--
					}
					label = string(r[a : i-1])
				}
				if _, ok := c.refs[mdLabel(label)]; !ok {
					add(L, i, j, false, "no link definition [%s]: is given", label)
				}
			case s == sLink && l.fl[i]&fHide != 0: // the destination of [text](…)
				dest := strings.Trim(t, "<>")
				p, anchor, hasAnchor := strings.Cut(dest, "#")
				switch {
				case dest == "":
				case strings.Contains(dest, ":") || strings.HasPrefix(dest, "//") || strings.HasPrefix(dest, "{"):
				case p == "":
					if hasAnchor && anchor != "" && !slugs[strings.ToLower(anchor)] {
						add(L, i, j, true, "no heading makes the anchor #%s", anchor)
					}
				case path != "":
					if u, err := url.PathUnescape(p); err == nil {
						p = u
					}
					q := filepath.Join(dir, p)
					if strings.HasPrefix(p, "/") {
						q = filepath.Join(vault, p)
					} else if strings.HasPrefix(p, "@/") {
						q = filepath.Join(vault, "content", p[2:])
					}
					if !exists(q) && !exists(p) {
						add(L, i, j, true, "no file %s", p)
					}
				}
			case s == sPunct && t == "](" && j < len(r) && r[j] == ')':
				add(L, i, j+1, true, "the link has no destination")
			}
			i = j - 1
		}
	}
	for id, L := range foots {
		if !footUsed[id] {
			add(L, 0, len([]rune(id))+4, true, "footnote [^%s] is never referred to", id)
		}
	}
	slices.SortFunc(diags, func(a, b diag) int {
		if a.L != b.L {
			return a.L - b.L
		}
		return a.C0 - b.C0
	})
	return diags
}

// ext names|name|what it looks like|snippet|what it does|search words|example
const mdTable = `|# Heading|# Title, ## Section … ######|# ‸|Heading: one # per level, a space, then the title. M-1 to M-6 set the level|header title section h1 h2|# Chapter\n## Section\n### Subsection
|Heading ===|Title over === or ---||Setext heading: text underlined with = is level 1, with - level 2|underline header|Title\n=====\n\nSection\n-------
|**bold**|**text** or __text__|**‸**|Bold text. ^B wraps the selection or the word|strong heavy|This is **bold**.
|*italic*|*text* or _text_|*‸*|Italic text. M-i wraps the selection or the word|emphasis emph slanted|This is *italic*, so is _this_.
|***bold italic***|***text***|***‸***|Bold and italic together|strong emphasis both|***Both at once***
|` + "`code`" + `|` + "`code`" + `|` + "`‸`" + `|Inline code, shown as typed. M-c wraps the selection. More backticks hold a backtick|verbatim monospace literal|Run ` + "`go build`" + ` first.
|code block|` + "```lang … ```" + `|` + "```‸\\n```" + `|Fenced code block; name the language after the fence for highlighting. ↵ after the fence closes it|fence listing syntax highlight pre|` + "```go\\nfmt.Println(\"hi\")\\n```" + `
|[link](url)|[text](https://… "title")|[‸]()|Link. Paste a URL over selected words to link them; ^O follows it|url hyperlink href|See [the guide](guide.md#setup) or [Typst](https://typst.app "home").
|[link][ref]|[text][label] … [label]: url|[‸][]|Reference link: the address is given once, in a definition anywhere|reference definition label|Read [the spec][cm].\n\n[cm]: https://commonmark.org
|![image](src)|![alt text](path "title")|![‸]()|Image; shown in the preview where the terminal can draw it|picture photo figure img|![A cat](cat.png)
|<url>|<https://…>|<‸>|Autolink: an address in angle brackets|url link|<https://example.com>
|- item|- item, * item or + item|- ‸|Bullet list; indent to nest. ↵ continues it, ↵ on an empty item leaves it|bullet unordered list|- apples\n  - green ones\n- pears
|1. item|1. item or 1) item|1. ‸|Numbered list. ↵ counts on and renumbers what follows|ordered numbered list enumerate|1. first\n2. second
|> quote|> text|> ‸|Block quote; nest with >>|blockquote citation|> Know thyself.\n> — Plato
|---|--- or *** or ___|---\n‸|Horizontal rule|hr thematic break divider line|above\n\n---\n\nbelow
|line break|two spaces or \ at the end of a line||A line break inside a paragraph|newline br hard break|first line\\\nsecond line
|\escape|\* \_ \# \[|\‸|A backslash makes the next character plain text|backslash literal|\*not italic\*
|<html>|<kbd>, <br>, <details>…||HTML passes through; the preview knows kbd, mark, sub, sup, u, b, i, s|tag inline block kbd details|Press <kbd>Ctrl</kbd>+<kbd>C</kbd>.
tables|table|… cells between bars, --- under the header|\| ‸ \|  \|\n\| --- \| --- \|\n\|  \|  \||Table. Tab lines the columns up and moves to the next cell; :-- --: :-: align a column|grid columns rows cells pipe|\| Name \| Age \|\n\| :--- \| --: \|\n\| Ann  \|  31 \|
tasks|- [ ] task|- [ ] to do, - [x] done|- [ ] ‸|Task list. M-x ticks, unticks or makes one|todo checkbox checklist|- [x] write\n- [ ] publish
strikethrough|~~struck~~|~~text~~|~~‸~~|Struck-through text|strikethrough deleted del|~~old~~ new
footnotes|[^note]|text[^1] … [^1]: the note|[^‸]|Footnote: a reference in the text, the note anywhere else. ^O jumps between them|footnote endnote reference|Claim.[^src]\n\n[^src]: Where it is from.
callouts|> [!note]|> [!note] Title, then > lines|> [!‸]|Callout: note, tip, important, warning, caution, and in Obsidian many more|alert admonition callout info|> [!warning] Careful\n> This cannot be undone.
math|$maths$|$x^2$ inline, $$ … $$ on its own lines|$‸$|LaTeX maths|latex equation formula katex mathjax|Euler: $e^{i\pi} + 1 = 0$\n\n$$\n\int_0^1 x^2 \, dx\n$$
frontmatter|front matter|--- then key: value lines, then ---|---\ntitle: ‸\n---\n|Metadata at the very top: YAML between ---, or TOML between +++|yaml toml metadata properties|---\ntitle: Notes\ntags: [a, b]\n---
wikilinks|[[wikilink]]|[[Note]], [[Note#Heading]], [[Note\|shown text]]|[[‸]]|Link to another note by name. ^O opens it, or makes it|wiki internal link note backlink|See [[Projects/Typy\|typy]] and [[#Setup]].
wikilinks|![[embed]]|![[Note]] or ![[image.png\|300]]|![[‸]]|Embed a note or an image; a number after the bar is its width|transclusion embed image|![[diagram.png\|400]]
tags|#tag|#tag, #nested/tag|#‸|Tag|hashtag label|#idea #project/typy
highlight|==highlight==|==text==|==‸==|Highlighted text|mark marker|==the key point==
comments|%% comment %%|%% text %%, also over several lines|%% ‸ %%|Comment: kept out of the rendered note|hidden note|%% to do: check this %%
blockids|^block-id|text ^id, linked as [[Note#^id]]| ^‸|Block identifier, for linking to a paragraph|anchor block reference|An important line. ^key
emoji|:emoji:|:rocket: :+1: :tada:|:‸:|Emoji by name|shortcode smiley|Shipped :rocket:
subsup|sub~script~|H~2~O and x^2^|~‸~|Subscript between tildes, superscript between carets|subscript superscript|H~2~O is water; E = mc^2^
deflists|definition list|Term, then : definition on the next line|‸\n: |Definition list|glossary term description|Markdown\n: A plain-text format
attributes|{#id .class}|# Heading {#id .class key=value}|{#‸}|Attributes on a heading, span, code block or div|identifier class anchor|# Results {#results .unnumbered}
divs|::: div|::: name … :::|::: ‸\n\n:::|Fenced div|container block class|::: warning\nMind the gap.\n:::
shortcodes|{{ shortcode }}|{{ name(arg=1) }} and {% name() %} … {% end %}|{{ ‸ }}|Shortcode: a template the site generator fills in|zola hugo template macro|{{ youtube(id="dQw4w9WgXcQ") }}`

var mdDocList []*tyDoc

// mdDocs is the Markdown reference: what F2 lists and M-k explains.
func mdDocs() []*tyDoc {
	if mdDocList == nil {
		nl := func(s string) string { return strings.ReplaceAll(strings.ReplaceAll(s, `\n`, "\n"), `\|`, "|") }
		for _, ln := range strings.Split(mdTable, "\n") {
			f := strings.Split(strings.ReplaceAll(ln, `\|`, "\x00"), "|")
			for i := range f {
				f[i] = strings.ReplaceAll(f[i], "\x00", `\|`)
			}
			d := &tyDoc{kind: 'M', name: nl(f[1]), sig: nl(f[2]), ins: nl(f[3]), doc: f[4], also: f[5], ex: nl(f[6])}
			for i, x := range mdExts {
				if x[0] == f[0] {
					d.ext = 1 << i
					d.also += " " + x[0]
				}
			}
			mdDocList = append(mdDocList, d)
		}
	}
	return mdDocList
}

func mdDoc(name string) *tyDoc {
	for _, d := range mdDocs() {
		if d.name == name {
			return d
		}
	}
	return nil
}

// mdContextDoc explains the Markdown the cursor is on.
func (e *Editor) mdContextDoc() *tyDoc {
	if e.hasSel {
		return nil
	}
	e.lexTo(e.cur.L)
	l := e.lines[e.cur.L]
	c := e.cur.C
	if c >= len(l.r) || c > 0 && unicode.IsSpace(l.r[c]) {
		c--
	}
	name := ""
	switch l.md.kind {
	case mkHead:
		name = "# Heading"
		if strings.TrimLeft(string(l.r), " >")[0] != '#' {
			name = "Heading ==="
		}
	case mkCode, mkFence:
		name = "code block"
	case mkRule:
		name = "---"
	case mkTHead, mkTDelim, mkTRow:
		name = "table"
	case mkMath:
		name = "$maths$"
	case mkFront, mkFrontD:
		name = "front matter"
	case mkHTML:
		name = "<html>"
	}
	if name == "" && c >= 0 && c < len(l.sty) {
		r := l.r[c]
		switch l.sty[c] {
		case sStrong:
			name = "**bold**"
		case sEmph:
			name = "*italic*"
		case sStrongEmph:
			name = "***bold italic***"
		case sStrike:
			name = "~~struck~~"
		case sMark:
			name = "==highlight=="
		case sRaw, sRawDelim:
			name = "`code`"
		case sWiki, sWikiBad, sWikiText:
			name = "[[wikilink]]"
		case sLinkText, sLink, sLabel:
			name = "[link](url)"
			if k, _ := e.mdLinkAt(e.cur); k == 3 || k == 6 {
				name = "[link][ref]"
			} else if k == 4 {
				name = "<url>"
			}
			if l.sty[c] == sLabel && r == '^' {
				name = "^block-id"
			}
		case sImage:
			name = "![image](src)"
		case sFoot:
			name = "[^note]"
		case sTag:
			name = "#tag"
		case sTask, sTaskDone:
			name = "- [ ] task"
		case sQuoteBar, sQuote:
			name = "> quote"
		case sCallout:
			name = "> [!note]"
		case sMath, sMathD, sMathFn, sMathVar, sMathOp:
			name = "$maths$"
		case sComment:
			name = "%% comment %%"
		case sHTML:
			name = "<html>"
		case sUserFn:
			name = "{{ shortcode }}"
		case sEsc:
			name = map[bool]string{true: ":emoji:", false: `\escape`}[r != '\\' && r != '&']
		case sMarker:
			switch {
			case isDigit(r) || r == '.' || r == ')':
				name = "1. item"
			case c < int(l.md.pfx):
				name = "- item"
			case r == '*' || r == '_':
				name = "*italic*"
			case r == '~':
				name = "~~struck~~"
			case r == '=':
				name = "==highlight=="
			}
		}
	}
	return mdDoc(name)
}
