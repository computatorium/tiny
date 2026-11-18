package main

import (
	"regexp"
	"strconv"
	"strings"
	"unicode"
)

type vimState struct {
	mode    byte    // n normal, i insert, v visual, V visual line
	keys    []rune  // the command being typed
	line    bool    // what was last yanked was whole lines
	find    [2]rune // the last f, F, t or T, and its character
	marks   map[rune]Pos
	last    []event // the keys of the last change, for .
	rec     []event // the keys of the command under way
	recVer  int
	replay  bool
	macros  map[rune][]event
	macro   rune   // the macro being recorded, or 0
	lastSel [3]Pos // gv: the ends of the last visual selection, and its mode in L of the third
}

func (e *Editor) setVim(on bool) {
	e.vim, e.vi = on, vimState{mode: 'n', marks: map[rune]Pos{}, macros: map[rune][]event{}}
	e.hasSel = false
	e.saveConfig()
	if on {
		e.setMsg("vim keys: you are in normal mode · i types · :help · M-v goes back to the usual keys")
	} else {
		e.setMsg("the usual keys: just type · M-v for vim keys")
	}
}

// vimName is the mode as the footer shows it.
func (e *Editor) vimName() string {
	if !e.vim {
		return ""
	}
	s := map[byte]string{'n': "NORMAL", 'i': "INSERT", 'v': "VISUAL", 'V': "V-LINE"}[e.vi.mode]
	if e.vi.macro != 0 {
		s += " @" + string(e.vi.macro)
	}
	if len(e.vi.keys) > 0 {
		s += " " + string(e.vi.keys)
	}
	return s
}

func (e *Editor) cursorShape() string {
	switch {
	case !e.vim || e.vi.mode == 'i' || e.prompt != nil || e.pick != nil:
		return "\x1b[5 q"
	case len(e.vi.keys) > 0:
		return "\x1b[4 q"
	}
	return "\x1b[2 q"
}

func (e *Editor) vimKey(ev event) bool {
	v := &e.vi
	if v.macro != 0 && !v.replay && !(ev.name == "rune" && ev.r == 'q' && v.mode != 'i' && len(v.keys) == 0) {
		v.macros[v.macro] = append(v.macros[v.macro], ev)
	}
	if v.rec != nil && !v.replay {
		v.rec = append(v.rec, ev)
	}
	if v.mode == 'i' {
		if ev.name == "esc" || ev.ctl && ev.r == '[' {
			v.mode, e.comp, e.brk = 'n', nil, true
			if e.cur.C > 0 {
				e.cur.C--
			}
			e.vimDone()
			return true
		}
		return false
	}
	plain := ev.name == "rune" && !ev.ctl && !ev.alt
	switch {
	case ev.name == "esc":
		v.keys, v.mode, e.hasSel, e.search = nil, 'n', false, ""
		v.rec = nil
		return true
	case ev.name == "enter" && len(v.keys) == 0:
		ev, plain = event{t: 'k', name: "rune", r: '+'}, true
	case ev.name == "bs" && len(v.keys) == 0:
		ev, plain = event{t: 'k', name: "rune", r: 'h'}, true
	case ev.name == "del" && len(v.keys) == 0:
		ev, plain = event{t: 'k', name: "rune", r: 'x'}, true
	case ev.name == "tab" || ev.name == "btab":
		return v.mode == 'n' // nothing to type into
	case !ev.ctl && !ev.alt && !ev.sh && len(v.keys) == 0 && (ev.name == "up" || ev.name == "down" || ev.name == "left" || ev.name == "right"):
		ev, plain = event{t: 'k', name: "rune", r: map[string]rune{"up": 'k', "down": 'j', "left": 'h', "right": 'l'}[ev.name]}, true
	}
	if ev.name == "rune" && ev.ctl && len(v.keys) == 0 {
		h := e.textRows()
		switch ev.r {
		case 'r':
			e.redoOnce()
			v.rec = nil
		case 'd':
			e.rowMove(h/2, v.mode != 'n')
		case 'u':
			e.rowMove(-h/2, v.mode != 'n')
		case 'f':
			e.rowMove(h-2, v.mode != 'n')
		case 'b':
			e.rowMove(-(h - 2), v.mode != 'n')
		case 'e':
			e.scrollBy(1)
		case 'y':
			e.scrollBy(-1)
		case 'v':
			v.mode = 'V'
			e.anchor, e.hasSel = e.cur, true
		default:
			return false
		}
		e.vimClamp()
		return true
	}
	if !plain {
		return false
	}
	if len(v.keys) == 0 && !v.replay {
		v.rec, v.recVer = []event{ev}, e.version
	}
	v.keys = append(v.keys, ev.r)
	if done := e.vimRun(v.keys); done {
		v.keys = nil
		if v.mode != 'i' {
			e.vimDone()
		}
		e.vimClamp()
	}
	return true
}

// vimDone ends a command: if it changed the text, its keys are what . repeats.
func (e *Editor) vimDone() {
	v := &e.vi
	if v.rec != nil && e.version != v.recVer && !v.replay {
		v.last = v.rec
	}
	v.rec = nil
}

func (e *Editor) vimClamp() {
	v := &e.vi
	if !e.vim || v.mode == 'i' {
		return
	}
	if e.hasSel && v.mode == 'n' {
		v.mode = 'v'
	} else if !e.hasSel && v.mode != 'n' {
		v.mode = 'n'
	}
	e.cur = e.clampPos(e.cur)
	if n := e.lineLen(e.cur.L); e.cur.C >= n && n > 0 {
		e.cur.C = n - 1
	}
}

func vcls(r rune, big bool) int {
	switch {
	case unicode.IsSpace(r):
		return 0
	case big || isIdCont(r):
		return 1
	}
	return 2
}

func (e *Editor) vWord(p Pos, big bool) Pos { // w
	if r := e.lines[p.L].r; p.C < len(r) && vcls(r[p.C], big) != 0 {
		for c := vcls(r[p.C], big); p.C < len(r) && vcls(r[p.C], big) == c; p.C++ {
		}
	}
	for {
		r := e.lines[p.L].r
		for p.C < len(r) && vcls(r[p.C], big) == 0 {
			p.C++
		}
		if p.C < len(r) || p.L+1 >= len(e.lines) {
			return p
		}
		if p = (Pos{p.L + 1, 0}); e.lineLen(p.L) == 0 {
			return p // an empty line is a word
		}
	}
}

func (e *Editor) vBack(p Pos, big bool) Pos { // b
	for {
		r := e.lines[p.L].r
		for p.C > 0 && vcls(r[p.C-1], big) == 0 {
			p.C--
		}
		if p.C > 0 {
			for c := vcls(r[p.C-1], big); p.C > 0 && vcls(r[p.C-1], big) == c; p.C-- {
			}
			return p
		}
		if p.L == 0 {
			return p
		}
		if p = (Pos{p.L - 1, e.lineLen(p.L - 1)}); p.C == 0 {
			return p
		}
	}
}

func (e *Editor) vEnd(p Pos, big bool) Pos { // e
	p.C++
	for {
		r := e.lines[p.L].r
		for p.C < len(r) && vcls(r[p.C], big) == 0 {
			p.C++
		}
		if p.C < len(r) {
			for c := vcls(r[p.C], big); p.C+1 < len(r) && vcls(r[p.C+1], big) == c; p.C++ {
			}
			return p
		}
		if p.L+1 >= len(e.lines) {
			return Pos{p.L, max(len(r)-1, 0)}
		}
		p = Pos{p.L + 1, 0}
	}
}

func (e *Editor) firstNonBlank(L int) Pos {
	r := e.lines[L].r
	c := 0
	for c < len(r) && (r[c] == ' ' || r[c] == '\t') {
		c++
	}
	return Pos{L, c}
}

// vMatch finds the bracket that pairs with the one at or after p on its line.
func (e *Editor) vMatch(p Pos) (Pos, bool) {
	const open, shut = "([{", ")]}"
	r := e.lines[p.L].r
	for p.C < len(r) && !strings.ContainsRune(open+shut, r[p.C]) {
		p.C++
	}
	if p.C >= len(r) {
		return p, false
	}
	c := r[p.C]
	d, want := 1, rune(shut[strings.IndexRune(open+shut, c)%3])
	if strings.ContainsRune(shut, c) {
		d, want = -1, rune(open[strings.IndexRune(shut, c)])
	}
	depth := 0
	for q, n := p, 0; n < 200000; n++ {
		if q.C >= 0 && q.C < e.lineLen(q.L) {
			switch e.lines[q.L].r[q.C] {
			case c:
				depth++
			case want:
				if depth--; depth == 0 {
					return q, true
				}
			}
		}
		if q.C += d; q.C < 0 || q.C >= e.lineLen(q.L) {
			if q.L += d; q.L < 0 || q.L >= len(e.lines) {
				break
			}
			q.C = 0
			if d < 0 {
				q.C = e.lineLen(q.L) - 1
			}
		}
	}
	return p, false
}

func (e *Editor) vimMotion(ks []rune, n int, counted, op bool) (Pos, byte, int) {
	p := e.cur
	r := e.lines[p.L].r
	last := len(e.lines) - 1
	if len(ks) == 0 {
		return p, '?', 0
	}
	line := func(L int) (Pos, byte, int) { return e.firstNonBlank(max(min(L, last), 0)), 'l', 1 }
	switch k := ks[0]; k {
	case 'h':
		return Pos{p.L, max(p.C-n, 0)}, 'c', 1
	case 'l', ' ':
		return Pos{p.L, min(p.C+n, len(r))}, 'c', 1
	case 'j', 'k':
		if k == 'k' {
			n = -n
		}
		if op {
			return Pos{max(min(p.L+n, last), 0), p.C}, 'l', 1
		}
		e.rowMove(n, e.vi.mode != 'n') // by rows of the screen: paragraphs are single long lines
		return e.cur, 'm', 1
	case 'w', 'W', 'b', 'B', 'e', 'E':
		kind := byte('c')
		for ; n > 0; n-- {
			switch unicode.ToLower(k) {
			case 'w':
				p = e.vWord(p, k == 'W')
			case 'b':
				p = e.vBack(p, k == 'B')
			default:
				p, kind = e.vEnd(p, k == 'E'), 'i'
			}
		}
		if op && unicode.ToLower(k) == 'w' && p.L > e.cur.L {
			p = Pos{e.cur.L, len(r)} // dw on the last word stops at the end of the line
		}
		return p, kind, 1
	case '0':
		return Pos{p.L, 0}, 'c', 1
	case '^':
		return e.firstNonBlank(p.L), 'c', 1
	case '_':
		return line(p.L + n - 1)
	case '$':
		L := min(p.L+n-1, last)
		return Pos{L, max(e.lineLen(L)-1, 0)}, 'i', 1
	case '|':
		return Pos{p.L, min(n-1, len(r))}, 'c', 1
	case '+':
		return line(p.L + n)
	case '-':
		return line(p.L - n)
	case 'G':
		if !counted {
			n = last + 1
		}
		return line(n - 1)
	case 'g':
		if len(ks) < 2 {
			return p, '?', 0
		}
		switch ks[1] {
		case 'g':
			return e.firstNonBlank(max(min(n-1, last), 0)), 'l', 2
		case 'e', 'E':
			for ; n > 0; n-- {
				q := e.vBack(p, ks[1] == 'E')
				if p = e.vEnd(e.vBack(q, ks[1] == 'E'), ks[1] == 'E'); !p.less(q) {
					p = Pos{}
				}
			}
			return p, 'i', 2
		case 'j', 'k':
			if ks[1] == 'k' {
				n = -n
			}
			e.rowMove(n, e.vi.mode != 'n')
			return e.cur, 'm', 2
		case '_':
			c := len(r)
			for c > 0 && unicode.IsSpace(r[c-1]) {
				c--
			}
			return Pos{p.L, max(c-1, 0)}, 'i', 2
		}
		return p, 0, 0
	case '{', '}':
		d := 1
		if k == '{' {
			d = -1
		}
		for ; n > 0; n-- {
			for p.L+d >= 0 && p.L+d <= last && e.blank(p.L) {
				p.L += d
			}
			for p.L+d >= 0 && p.L+d <= last && !e.blank(p.L) {
				p.L += d
			}
		}
		p.C = 0
		if !e.blank(p.L) && d > 0 {
			p.C = e.lineLen(p.L)
		}
		return p, 'c', 1
	case 'f', 'F', 't', 'T', ';', ',':
		used, again := 2, k == ';' || k == ','
		var ch rune
		switch {
		case again && e.vi.find[0] == 0:
			return p, 0, 0
		case again:
			used, ch = 1, e.vi.find[1]
			if rev := k == ','; rev {
				k = e.vi.find[0] ^ 0x20 // the other way: f for F, t for T
			} else {
				k = e.vi.find[0]
			}
		case len(ks) < 2:
			return p, '?', 0
		default:
			ch = ks[1]
			e.vi.find = [2]rune{k, ch}
		}
		fwd := k == 'f' || k == 't'
		c := p.C
		for ; n > 0; n-- {
			if fwd {
				if c++; k == 't' && again && c < len(r) && r[c] == ch {
					c++ // ; after t: past the one the cursor is just before
				}
				for c < len(r) && r[c] != ch {
					c++
				}
			} else {
				if c--; k == 'T' && again && c >= 0 && r[c] == ch {
					c--
				}
				for c >= 0 && r[c] != ch {
					c--
				}
			}
			if c < 0 || c >= len(r) {
				return p, 0, 0
			}
		}
		switch k {
		case 't':
			c--
		case 'T':
			c++
		}
		if fwd {
			return Pos{p.L, c}, 'i', used
		}
		return Pos{p.L, c}, 'c', used
	case '%':
		if q, ok := e.vMatch(p); ok {
			return q, 'i', 1
		}
		return p, 0, 0
	case 'H', 'M', 'L':
		if len(e.rows) == 0 {
			return p, 0, 0
		}
		i := map[rune]int{'H': 0, 'M': len(e.rows) / 2, 'L': len(e.rows) - 1}[k]
		return line(e.rows[i].L)
	case 'n', 'N', '*', '#':
		if k == '*' || k == '#' {
			a, z := e.wordAt(p)
			if e.search = e.text(a, z); strings.TrimSpace(e.search) == "" {
				return p, 0, 0
			}
		}
		if e.search == "" {
			e.setMsg("nothing to find again: / first")
			return p, 0, 0
		}
		for ; n > 0; n-- {
			from := p
			if k == 'n' || k == '*' {
				from = e.right1(p)
			}
			a, _, ok := e.find(e.search, from, k == 'n' || k == '*')
			if !ok {
				e.setMsg("no match for %q", e.search)
				return p, 0, 0
			}
			p = a
		}
		return p, 'c', 1
	case '\'', '`':
		if len(ks) < 2 {
			return p, '?', 0
		}
		m, ok := e.vi.marks[ks[1]]
		if !ok {
			e.setMsg("no mark %c", ks[1])
			return p, 0, 0
		}
		m = e.clampPos(m)
		if k == '\'' {
			return e.firstNonBlank(m.L), 'l', 2
		}
		return m, 'c', 2
	}
	return p, 0, 0
}

func (e *Editor) vimObject(inner bool, k rune) (Pos, Pos, bool, bool) {
	p := e.cur
	r := e.lines[p.L].r
	switch k {
	case 'w', 'W':
		if len(r) == 0 {
			return p, p, false, true
		}
		c := min(p.C, len(r)-1)
		a, z := c, c+1
		cl := vcls(r[c], k == 'W')
		for a > 0 && vcls(r[a-1], k == 'W') == cl {
			a--
		}
		for z < len(r) && vcls(r[z], k == 'W') == cl {
			z++
		}
		if !inner { // and the space after it, or failing that before it
			if z0 := z; z < len(r) && unicode.IsSpace(r[z]) {
				for z < len(r) && unicode.IsSpace(r[z]) {
					z++
				}
			} else if z0 == z {
				for a > 0 && unicode.IsSpace(r[a-1]) {
					a--
				}
			}
		}
		return Pos{p.L, a}, Pos{p.L, z}, false, true
	case 'p':
		a, z := e.paragraphAround(p.L, p.L)
		for !inner && z+1 < len(e.lines) && e.blank(z+1) {
			z++
		}
		return Pos{a, 0}, Pos{z, e.lineLen(z)}, true, true
	case '(', ')', 'b', '[', ']', '{', '}', 'B', '<', '>':
		i := strings.IndexRune("()b[]_{}B<>_", k) / 3
		o, c := rune("([{<"[i]), rune(")]}>"[i])
		depth := 0
		a, ok := p, false
	back:
		for n := 0; n < 100000; n++ {
			if a.C < e.lineLen(a.L) {
				switch ch := e.lines[a.L].r[a.C]; {
				case ch == c && a != p:
					depth++
				case ch == o && depth > 0:
					depth--
				case ch == o:
					ok = true
					break back
				}
			}
			if a.C--; a.C < 0 {
				if a.L--; a.L < 0 {
					break
				}
				a.C = e.lineLen(a.L)
			}
		}
		if !ok {
			return p, p, false, false
		}
		z, depth := e.right1(a), 0
		for n := 0; ; n++ {
			if z.C < e.lineLen(z.L) {
				if ch := e.lines[z.L].r[z.C]; ch == o {
					depth++
				} else if ch == c {
					if depth == 0 {
						break
					}
					depth--
				}
			}
			if q := e.right1(z); q == z || n > 100000 {
				return p, p, false, false
			} else {
				z = q
			}
		}
		if inner {
			return e.right1(a), z, false, true
		}
		return a, e.right1(z), false, true
	}
	if k < 128 && isMdPunct(k) { // "quotes", 'quotes', `code`, *emphasis*, $maths$: the pair around the cursor
		var at []int
		for i, c := range r {
			if c == k && (i == 0 || r[i-1] != '\\') {
				at = append(at, i)
			}
		}
		for i := 0; i+1 < len(at); i += 2 {
			if a, z := at[i], at[i+1]; p.C <= z {
				if inner {
					return Pos{p.L, a + 1}, Pos{p.L, z}, false, true
				}
				return Pos{p.L, a}, Pos{p.L, z + 1}, false, true
			}
		}
	}
	return p, p, false, false
}

// vimYank puts text where p pastes it from.
func (e *Editor) vimYank(a, z Pos, lines bool) {
	s := e.text(a, z)
	if lines {
		s += "\n"
	}
	e.clipSet(s)
	e.vi.line = lines
}

// vimOp applies an operator to a..z (whole lines of it when lines is set).
func (e *Editor) vimOp(op string, a, z Pos, lines bool) {
	if z.less(a) {
		a, z = z, a
	}
	last := len(e.lines) - 1
	if lines {
		a.C, z.C = 0, e.lineLen(z.L)
	}
	e.hasSel, e.brk = false, true
	switch op {
	case "y":
		e.vimYank(a, z, lines)
		e.cur = a
		if lines {
			if e.cur = (Pos{a.L, min(e.cur.C, e.lineLen(a.L))}); z.L-a.L >= 2 {
				e.setMsg("%d lines yanked", z.L-a.L+1)
			}
		}
	case "d", "c":
		e.vimYank(a, z, lines)
		switch {
		case !lines || op == "c":
			if lines { // cc keeps the line, and its indent
				a = e.firstNonBlank(a.L)
			}
			e.cur = e.edit(a, z, "", 'x')
		case z.L < last:
			e.edit(a, Pos{z.L + 1, 0}, "", 'x')
			e.cur = e.firstNonBlank(a.L)
		case a.L > 0:
			e.edit(Pos{a.L - 1, e.lineLen(a.L - 1)}, z, "", 'x')
			e.cur = e.firstNonBlank(a.L - 1)
		default:
			e.cur = e.edit(a, z, "", 'x')
		}
		if op == "c" {
			e.vi.mode = 'i'
		}
	case ">", "<", "gc":
		e.vi.mode = 'n'
		e.anchor, e.cur, e.hasSel = Pos{a.L, 0}, Pos{z.L, e.lineLen(z.L)}, true
		if op == "gc" {
			e.toggleComment()
		} else {
			e.indent(op == "<")
		}
		e.hasSel, e.cur = false, e.firstNonBlank(a.L)
	case "g~", "gu", "gU":
		s := e.text(a, z)
		t := strings.Map(func(r rune) rune {
			switch {
			case op == "gu" || op == "g~" && unicode.IsUpper(r):
				return unicode.ToLower(r)
			case op == "gU" || unicode.IsLower(r):
				return unicode.ToUpper(r)
			}
			return r
		}, s)
		if t != s {
			e.edit(a, z, t, 'x')
		}
		e.cur = a
	case "gq":
		e.anchor, e.cur, e.hasSel = Pos{a.L, 0}, Pos{z.L, e.lineLen(z.L)}, true
		e.textOp("reflow")
		e.hasSel = false
	}
	e.want = -1
}

func (e *Editor) vimRun(ks []rune) bool {
	v := &e.vi
	i, n, counted := 0, 0, false
	count := func() {
		for i < len(ks) && (ks[i] >= '1' && ks[i] <= '9' || ks[i] == '0' && counted) {
			n, counted = min(n*10+int(ks[i]-'0'), 100000), true
			i++
		}
	}
	count()
	if i >= len(ks) {
		return false
	}
	n1 := max(n, 1)
	visual := v.mode == 'v' || v.mode == 'V'
	rest := ks[i:]
	two := func() string {
		if len(rest) < 2 {
			return ""
		}
		return string(rest[:2])
	}
	// operators
	op := ""
	switch {
	case strings.ContainsRune("dcy<>", rest[0]):
		op = string(rest[0])
	case rest[0] == 'g' && len(rest) == 1:
		return false
	case two() == "g~" || two() == "gu" || two() == "gU" || two() == "gc" || two() == "gq":
		op = two()
	}
	if visual { // in visual mode the selection is what a command acts on
		a, z, _ := e.selRange()
		lines := v.mode == 'V'
		k := rest[0]
		if op == "" {
			op = map[rune]string{'x': "d", 's': "c", 'X': "d", 'D': "d", 'C': "c", 'S': "c", 'Y': "y", '~': "g~", 'u': "gu", 'U': "gU", 'R': "c"}[k]
			lines = lines || strings.ContainsRune("XDCSYR", k)
		}
		switch {
		case op != "":
			v.lastSel = [3]Pos{e.anchor, e.cur, {int(v.mode), 0}}
			v.mode = 'n'
			e.vimOp(op, a, z, lines)
			return true
		case k == 'v' || k == 'V':
			if v.mode == byte(k) {
				v.mode, e.hasSel = 'n', false
			} else {
				v.mode = byte(k)
			}
			return true
		case k == 'o':
			e.anchor, e.cur = e.cur, e.anchor
			return true
		case k == 'J':
			v.mode, e.hasSel, e.cur = 'n', false, a
			e.vimJoin(max(z.L-a.L+1, 2))
			return true
		case k == 'p' || k == 'P':
			v.mode, e.hasSel = 'n', false
			old := e.clipGet()
			e.cur = e.edit(a, z, strings.TrimSuffix(old, "\n"), 'x')
			return true
		case k == ':':
			e.vimCmdline(strconv.Itoa(a.L+1) + "," + strconv.Itoa(z.L+1))
			return true
		case (k == 'i' || k == 'a') && len(rest) < 2:
			return false
		case k == 'i' || k == 'a':
			if oa, oz, lines, ok := e.vimObject(k == 'i', rest[1]); ok {
				e.anchor, e.cur = oa, e.left1(oz)
				if lines {
					v.mode, e.cur = 'V', oz
				}
			}
			return true
		}
	}
	if op != "" {
		i += len(op)
		n = 0
		c0 := counted
		counted = false
		count()
		n1 *= max(n, 1)
		counted = counted || c0
		if i >= len(ks) {
			return false
		}
		k := ks[i]
		if k == rune(op[len(op)-1]) || op == "gc" && k == 'c' || op == "gq" && k == 'q' { // dd, yy, >>, gcc: lines
			z := Pos{min(e.cur.L+n1-1, len(e.lines)-1), 0}
			e.vimOp(op, e.cur, z, true)
			return true
		}
		if k == 'i' || k == 'a' {
			if i+1 >= len(ks) {
				return false
			}
			if a, z, lines, ok := e.vimObject(k == 'i', ks[i+1]); ok {
				e.vimOp(op, a, z, lines)
			}
			return true
		}
		from := e.cur
		if op == "c" && (k == 'w' || k == 'W') && from.C < e.lineLen(from.L) && !unicode.IsSpace(e.lines[from.L].r[from.C]) {
			ks = append(append([]rune{}, ks[:i]...), k+('e'-'w')) // cw changes to the end of the word, as ce does
			if r := e.lines[from.L].r; n1 == 1 && (from.C+1 >= len(r) || vcls(r[from.C], k == 'W') != vcls(r[from.C+1], k == 'W')) {
				e.vimOp(op, from, e.right1(from), false) // on its last letter already
				return true
			}
		}
		to, kind, _ := e.vimMotion(ks[i:], n1, counted, true)
		switch kind {
		case '?':
			return false
		case 'c':
			e.vimOp(op, from, to, false)
		case 'i':
			if to.less(from) {
				from, to = to, from
			}
			e.vimOp(op, from, e.right1(to), false)
		case 'l':
			e.vimOp(op, from, to, true)
		}
		return true
	}
	// motions
	if to, kind, _ := e.vimMotion(rest, n1, counted, false); kind == '?' {
		return false
	} else if kind != 0 {
		if kind != 'm' {
			if strings.ContainsRune("G'`nN*#{}%HML", rest[0]) || two() == "gg" {
				v.marks['\''], v.marks['`'] = e.cur, e.cur // where '' goes back to
			}
			e.moveTo(to, visual)
			e.want = -1
			if rest[0] == 'n' || rest[0] == 'N' || rest[0] == '*' || rest[0] == '#' {
				e.follow = true
			}
		}
		return true
	}
	// everything else
	L := e.cur.L
	r := e.lines[L].r
	insert := func(p Pos) {
		e.cur, v.mode, e.brk, e.want = p, 'i', true, -1
	}
	switch k := rest[0]; k {
	case 'i':
		insert(e.cur)
	case 'a':
		insert(Pos{L, min(e.cur.C+1, len(r))})
	case 'I':
		insert(e.firstNonBlank(L))
	case 'A':
		insert(Pos{L, len(r)})
	case 'o':
		insert(Pos{L, len(r)})
		e.newline()
	case 'O':
		ind := string(r[:e.firstNonBlank(L).C])
		e.edit(Pos{L, 0}, Pos{L, 0}, ind+"\n", 'x')
		insert(Pos{L, len([]rune(ind))})
	case 'v', 'V':
		v.mode = byte(k)
		e.anchor, e.hasSel = e.cur, true
	case 'x', 'X', 's', 'D', 'C', 'Y', 'S':
		m := map[rune]string{'x': "dl", 'X': "dh", 's': "cl", 'D': "d$", 'C': "c$", 'Y': "yy", 'S': "cc"}[k]
		if len(r) == 0 && (k == 'x' || k == 'X') {
			return true
		}
		if k == 'C' || k == 's' {
			if len(r) == 0 || k == 'C' && e.cur.C >= len(r) {
				insert(Pos{L, len(r)})
				return true
			}
		}
		return e.vimRun([]rune(strconv.Itoa(n1) + m))
	case 'p', 'P':
		s := e.clipGet()
		if s == "" {
			return true
		}
		lines := v.line && s == e.clip || strings.HasSuffix(s, "\n")
		s = strings.Repeat(s, n1)
		e.brk = true
		switch {
		case lines && k == 'p':
			e.edit(Pos{L, len(r)}, Pos{L, len(r)}, "\n"+strings.TrimSuffix(s, "\n"), 'x')
			e.cur = e.firstNonBlank(L + 1)
		case lines:
			if !strings.HasSuffix(s, "\n") {
				s += "\n"
			}
			e.edit(Pos{L, 0}, Pos{L, 0}, s, 'x')
			e.cur = e.firstNonBlank(L)
		default:
			at := e.cur
			if k == 'p' && len(r) > 0 {
				at.C++
			}
			e.cur = e.left1(e.edit(at, at, s, 'x'))
		}
	case 'r':
		if len(rest) < 2 {
			return false
		}
		if e.cur.C+n1 <= len(r) {
			e.edit(e.cur, Pos{L, e.cur.C + n1}, strings.Repeat(string(rest[1]), n1), 'x')
			e.cur.C += n1 - 1
		}
	case 'J':
		e.vimJoin(max(n1, 2))
	case '~':
		z := Pos{L, min(e.cur.C+n1, len(r))}
		e.vimOp("g~", e.cur, z, false)
		e.cur = z
	case 'u':
		for ; n1 > 0; n1-- {
			e.undoOnce()
		}
		v.rec = nil // not something . repeats
	case 'U':
		e.redoOnce()
		v.rec = nil
	case '.':
		if v.last != nil && !v.replay {
			v.replay = true
			keys := v.keys
			for ; n1 > 0; n1-- {
				for _, ev := range v.last {
					v.keys = nil
					e.key(ev)
				}
			}
			v.replay, v.keys = false, keys
		}
	case '/', '?':
		e.askFind()
		if p := e.prompt; p != nil {
			p.label = string(k)
			done := p.onEnter
			p.onEnter = func(q string) { // the match is a place, not a selection
				done(q)
				if a, _, ok := e.selRange(); ok {
					e.cur = a
				}
				e.hasSel = false
			}
		}
	case ':':
		e.vimCmdline("")
	case 'z':
		if len(rest) < 2 {
			return false
		}
		e.relayout()
		row, h := e.rowIndex(e.cur), e.textRows()
		back := map[rune]int{'t': 0, '\r': 0, 'z': h / 2, '.': h / 2, 'b': h - 1, '-': h - 1}[rest[1]]
		e.topL, e.topR = e.back(e.cur.L, row, back)
	case 'Z':
		if len(rest) < 2 {
			return false
		}
		if rest[1] == 'Q' || rest[1] == 'Z' && (!e.dirty || e.save()) {
			e.quit = true
		}
	case 'm':
		if len(rest) < 2 {
			return false
		}
		v.marks[rest[1]] = e.cur
	case 'q':
		if v.macro != 0 {
			e.setMsg("recorded @%c", v.macro)
			v.macro = 0
			return true
		}
		if len(rest) < 2 {
			return false
		}
		v.macro, v.macros[rest[1]] = rest[1], nil
	case '@':
		if len(rest) < 2 {
			return false
		}
		if m := v.macros[rest[1]]; m != nil && !v.replay {
			v.replay = true
			for ; n1 > 0; n1-- {
				for _, ev := range m {
					v.keys = nil
					e.key(ev)
				}
			}
			v.replay = false
		}
	case 'g':
		switch two() {
		case "gf", "gx":
			e.followLink()
		case "gv":
			if m := byte(v.lastSel[2].L); m != 0 {
				e.anchor, e.cur, e.hasSel, v.mode = e.clampPos(v.lastSel[0]), e.clampPos(v.lastSel[1]), true, m
			}
		case "gi":
			insert(e.cur)
		case "gh":
			e.goTo()
		}
	case 'K':
		e.key(event{t: 'k', name: "rune", r: 'k', alt: true})
	case '&':
		e.vimCmd("s")
	}
	return true
}

// vimJoin joins n lines into one, a single space between them.
func (e *Editor) vimJoin(n int) {
	kind := byte('x')
	for ; n > 1 && e.cur.L+1 < len(e.lines); n-- {
		L := e.cur.L
		a := Pos{L, e.lineLen(L)}
		for a.C > 0 && unicode.IsSpace(e.lines[L].r[a.C-1]) {
			a.C--
		}
		sep := " "
		if a.C == 0 || e.firstNonBlank(L+1).C == e.lineLen(L+1) {
			sep = ""
		}
		e.edit(a, e.firstNonBlank(L+1), sep, kind)
		e.cur, kind = a, 'g'
	}
}

func (e *Editor) vimCmdline(text string) {
	e.prompt = &prompt{label: ":", text: []rune(text), at: -1, onEnter: func(s string) { e.vimCmd(s) }}
}

var vimRangeRe = regexp.MustCompile(`^(%|\d+|\.|\$)?(?:,(\d+|\.|\$))?\s*(.*)$`)

// vimCmd runs a : command.
func (e *Editor) vimCmd(s string) {
	s = strings.TrimSpace(strings.TrimPrefix(strings.TrimSpace(s), ":"))
	m := vimRangeRe.FindStringSubmatch(s)
	last := len(e.lines) - 1
	lineOf := func(t string, def int) int {
		switch t {
		case "":
			return def
		case ".":
			return e.cur.L
		case "$":
			return last
		}
		n, _ := strconv.Atoi(t)
		return max(min(n-1, last), 0)
	}
	a, z := lineOf(m[1], e.cur.L), lineOf(m[2], -1)
	if m[1] == "%" {
		a, z = 0, last
	} else if z < 0 {
		z = a
	}
	cmd, arg, _ := strings.Cut(m[3], " ")
	arg = strings.TrimSpace(arg)
	bang := strings.HasSuffix(cmd, "!")
	cmd = strings.TrimSuffix(cmd, "!")
	sel := func() { e.anchor, e.cur, e.hasSel = Pos{a, 0}, Pos{z, e.lineLen(z)}, a != z }
	switch {
	case cmd == "" && m[1] != "":
		e.vi.marks['\''] = e.cur
		e.moveTo(e.firstNonBlank(a), false)
	case cmd == "w" || cmd == "write" || cmd == "wq" || cmd == "x" || cmd == "up" || cmd == "update":
		if arg != "" {
			e.setMsg("to save under another name, clear the name with ^S on an untitled file, or use the shell")
			return
		}
		if ok := e.save(); ok && cmd != "w" && cmd != "write" && cmd != "up" && cmd != "update" {
			e.quit = true
		}
	case cmd == "q" || cmd == "quit" || cmd == "qa" || cmd == "qall":
		if e.dirty && !bang && !e.autoSave() {
			e.setMsg("unsaved changes — :w saves, :q! discards")
			return
		}
		e.quit = true
	case cmd == "e" || cmd == "edit":
		if arg == "" {
			e.finder("")
		} else {
			e.openPath(expandPath(arg))
		}
	case cmd == "noh" || cmd == "nohlsearch":
		e.search = ""
	case cmd == "set" || cmd == "se":
		switch arg {
		case "nu", "number":
			e.numbers = true
		case "nonu", "nonumber":
			e.numbers = false
		case "novim", "nano", "traditional":
			e.setVim(false)
		default:
			e.setMsg("set: nu, nonu, novim")
			return
		}
		e.saveConfig()
	case cmd == "h" || cmd == "help":
		e.helpOpen(arg)
	case cmd == "d" || cmd == "delete":
		e.vimOp("d", Pos{a, 0}, Pos{z, 0}, true)
	case cmd == "y" || cmd == "yank":
		e.vimOp("y", Pos{a, 0}, Pos{z, 0}, true)
	case cmd == "sort" || cmd == "sor":
		if a == z {
			a, z = 0, last
		}
		sel()
		e.textOp(map[bool]string{false: "sort", true: "sort reverse"}[bang])
		e.hasSel = false
	case cmd == "preview" || cmd == "split" || cmd == "read":
		e.setView(map[string]int{"preview": (e.view + 1) % 3, "split": vSplit, "read": vRead}[cmd])
	case cmd == "theme" || cmd == "colorscheme" || cmd == "colo":
		for i, p := range palettes {
			if p.name == arg {
				e.setTheme(i)
				e.saveConfig()
				return
			}
		}
		e.setMsg("no theme %q — typy --themes lists them", arg)
	case strings.HasPrefix(m[3], "s") && len(m[3]) > 1 && !unicode.IsLetter(rune(m[3][1])) || m[3] == "s" || m[3] == "&&":
		e.vimSub(m[3], a, z)
	default:
		if op := strings.TrimSpace(m[3]); textOps[op] != "" || op == "sort reverse" {
			sel()
			e.textOp(op)
			e.hasSel = false
			return
		}
		e.setMsg("not a command: %s  ·  :help lists them", m[3])
	}
}

func (e *Editor) vimSub(cmd string, a, z int) {
	if cmd != "s" && cmd != "&&" {
		sep := string(cmd[1])
		parts := strings.Split(strings.ReplaceAll(cmd[2:], `\`+sep, "\x01"), sep)
		for i := range parts {
			parts[i] = strings.ReplaceAll(parts[i], "\x01", sep)
		}
		parts = append(parts, "", "")
		e.subPat, e.subRep, e.subFlags = parts[0], parts[1], parts[2]
	}
	if e.subPat == "" {
		e.setMsg("no pattern: :s/old/new/g")
		return
	}
	pat := e.subPat
	if strings.Contains(e.subFlags, "i") {
		pat = "(?i)" + pat
	}
	re, err := regexp.Compile(pat)
	if err != nil {
		e.setMsg("%v", err)
		return
	}
	rep := regexp.MustCompile(`\\(\d)`).ReplaceAllString(strings.ReplaceAll(e.subRep, "&", "${0}"), "${$1}")
	n, kind := 0, byte('x')
	for L := a; L <= z && L < len(e.lines); L++ {
		s := string(e.lines[L].r)
		done := false
		t := re.ReplaceAllStringFunc(s, func(m string) string {
			if done && !strings.Contains(e.subFlags, "g") {
				return m
			}
			done = true
			n++
			return re.ReplaceAllString(m, rep)
		})
		if t != s {
			e.edit(Pos{L, 0}, Pos{L, len(e.lines[L].r)}, t, kind)
			kind = 'g'
			e.cur = e.firstNonBlank(L)
		}
	}
	e.hasSel = false
	e.setMsg("%d replaced", n)
}
