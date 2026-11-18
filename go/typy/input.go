package main

import (
	"bytes"
	"regexp"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

type event struct {
	t            byte // 'k' key, 'm' mouse, 'p' paste
	name         string
	r            rune
	sh, alt, ctl bool
	x, y, b      int
	rel          bool
	text         string
}

type parser struct {
	junk    time.Time // a partial sequence was dropped then: its tail may still arrive
	buf     []byte
	inPaste bool
	paste   []byte
}

var pasteEnd = []byte("\x1b[201~")

// seqTail matches the rest of a CSI sequence whose ESC [ was dropped.
var seqTail = regexp.MustCompile(`^[<?]?[0-9]+(?:[;:][0-9]*)*[~A-Za-z]`)

func (p *parser) feed(data []byte, out func(event)) {
	p.buf = append(p.buf, data...)
	if !p.junk.IsZero() && len(data) > 0 {
		fresh := time.Since(p.junk) < time.Second
		p.junk = time.Time{}
		if m := seqTail.Find(p.buf); fresh && m != nil {
			p.buf = p.buf[len(m):]
		}
	}
	for len(p.buf) > 0 {
		if p.inPaste {
			if i := bytes.Index(p.buf, pasteEnd); i >= 0 {
				p.paste = append(p.paste, p.buf[:i]...)
				out(event{t: 'p', text: string(p.paste)})
				p.paste, p.inPaste, p.buf = nil, false, p.buf[i+len(pasteEnd):]
				continue
			}
			keep := 0
			for k := 1; k < len(pasteEnd) && k <= len(p.buf); k++ {
				if bytes.HasPrefix(pasteEnd, p.buf[len(p.buf)-k:]) {
					keep = k
				}
			}
			p.paste = append(p.paste, p.buf[:len(p.buf)-keep]...)
			p.buf = slices.Clone(p.buf[len(p.buf)-keep:])
			return
		}
		b := p.buf[0]
		switch {
		case b == 0x1b:
			if len(p.buf) == 1 { // Esc, or a sequence split across reads: see pendingEsc
				return
			}
			switch p.buf[1] {
			case '[':
				j := 2
				for j < len(p.buf) && (p.buf[j] < 0x40 || p.buf[j] > 0x7e) {
					j++
				}
				if j >= len(p.buf) {
					return
				}
				p.csi(string(p.buf[2:j]), p.buf[j], out)
				p.buf = p.buf[j+1:]
			case 'O':
				if len(p.buf) < 3 {
					return
				}
				names := map[byte]string{'A': "up", 'B': "down", 'C': "right", 'D': "left", 'H': "home", 'F': "end", 'P': "f1", 'Q': "f2", 'R': "f3", 'S': "f4"}
				if n, ok := names[p.buf[2]]; ok {
					out(event{t: 'k', name: n})
				}
				p.buf = p.buf[3:]
			case 0x1b:
				out(event{t: 'k', name: "esc"})
				p.buf = p.buf[1:]
			default:
				if !utf8.FullRune(p.buf[1:]) {
					return
				}
				r, sz := utf8.DecodeRune(p.buf[1:])
				switch {
				case r == 0x7f:
					out(event{t: 'k', name: "bs", alt: true})
				case r == '\r':
					out(event{t: 'k', name: "enter", alt: true})
				default:
					out(event{t: 'k', name: "rune", r: r, alt: true})
				}
				p.buf = p.buf[1+sz:]
			}
		case b == '\r' || b == '\n':
			out(event{t: 'k', name: "enter"})
			p.buf = p.buf[1:]
		case b == '\t':
			out(event{t: 'k', name: "tab"})
			p.buf = p.buf[1:]
		case b == 0x7f || b == 0x08:
			out(event{t: 'k', name: "bs"})
			p.buf = p.buf[1:]
		case b == 0:
			out(event{t: 'k', name: "rune", r: ' ', ctl: true})
			p.buf = p.buf[1:]
		case b == 0x1f: // ^/
			out(event{t: 'k', name: "rune", r: '/', ctl: true})
			p.buf = p.buf[1:]
		case b >= 0x1c && b <= 0x1e: // ^\ ^] ^^
			out(event{t: 'k', name: "rune", r: rune("\\]^"[b-0x1c]), ctl: true})
			p.buf = p.buf[1:]
		case b < 0x20:
			out(event{t: 'k', name: "rune", r: rune('a' + b - 1), ctl: true})
			p.buf = p.buf[1:]
		default:
			if !utf8.FullRune(p.buf) {
				return
			}
			r, sz := utf8.DecodeRune(p.buf)
			out(event{t: 'k', name: "rune", r: r})
			p.buf = p.buf[sz:]
		}
	}
}

func (p *parser) pendingEsc() bool { return !p.inPaste && len(p.buf) > 0 && p.buf[0] == 0x1b }

// partialSeq: the buffer holds the start of a CSI/SS3 sequence, not a lone Esc.
func (p *parser) partialSeq() bool {
	return p.pendingEsc() && len(p.buf) >= 3 && (p.buf[1] == '[' || p.buf[1] == 'O') // a bare ESC [ is Alt+[
}

func (p *parser) flushEsc(out func(event)) {
	if p.partialSeq() { // the rest never came: drop it rather than type "[<0;1" into the text
		p.buf, p.junk = p.buf[:0], time.Now()
		return
	}
	if p.pendingEsc() {
		p.buf = p.buf[1:]
		out(event{t: 'k', name: "esc"})
		p.feed(nil, out)
	}
}

func (p *parser) csi(params string, final byte, out func(event)) {
	if strings.HasPrefix(params, "<") && (final == 'M' || final == 'm') {
		f := strings.Split(params[1:], ";")
		if len(f) == 3 {
			b, _ := strconv.Atoi(f[0])
			x, _ := strconv.Atoi(f[1])
			y, _ := strconv.Atoi(f[2])
			out(event{t: 'm', b: b, x: x - 1, y: y - 1, rel: final == 'm'})
		}
		return
	}
	f := strings.Split(params, ";")
	num := func(i int) int {
		if i < len(f) {
			n, _ := strconv.Atoi(f[i])
			return n
		}
		return 0
	}
	ev := event{t: 'k'}
	if params == "" && (final == 'I' || final == 'O') { // focus reporting (?1004)
		out(event{t: 'f', rel: final == 'O'})
		return
	}
	if m := num(1); m > 1 {
		m--
		ev.sh, ev.alt, ev.ctl = m&1 != 0, m&2 != 0, m&4 != 0
	}
	switch final {
	case 'A':
		ev.name = "up"
	case 'B':
		ev.name = "down"
	case 'C':
		ev.name = "right"
	case 'D':
		ev.name = "left"
	case 'H':
		ev.name = "home"
	case 'F':
		ev.name = "end"
	case 'Z':
		ev.name = "btab"
	case 'P':
		ev.name = "f1"
	case 'Q':
		ev.name = "f2"
	case 'R':
		ev.name = "f3"
	case 'S':
		ev.name = "f4"
	case 'u': // CSI-u (kitty, iTerm2, WezTerm, tmux extended-keys): codepoint;modifiers
		p.csiU(num(0), ev, out)
		return
	case '~':
		switch num(0) {
		case 200:
			p.inPaste = true
			return
		case 1, 7:
			ev.name = "home"
		case 4, 8:
			ev.name = "end"
		case 3:
			ev.name = "del"
		case 5:
			ev.name = "pgup"
		case 6:
			ev.name = "pgdn"
		case 11:
			ev.name = "f1"
		case 12:
			ev.name = "f2"
		case 13:
			ev.name = "f3"
		case 14:
			ev.name = "f4"
		case 27: // xterm modifyOtherKeys: 27;mod;codepoint~
			if m := num(1); m > 1 {
				m--
				ev.sh, ev.alt, ev.ctl = m&1 != 0, m&2 != 0, m&4 != 0
			}
			p.csiU(num(2), ev, out)
			return
		default:
			n, ok := map[int]string{15: "f5", 17: "f6", 18: "f7", 19: "f8", 20: "f9", 21: "f10", 23: "f11", 24: "f12"}[num(0)]
			if !ok {
				return
			}
			ev.name = n
		}
	default:
		return
	}
	out(ev)
}

func (p *parser) csiU(cp int, ev event, out func(event)) {
	switch cp {
	case 13:
		ev.name = "enter"
	case 9:
		ev.name = "tab"
		if ev.sh {
			ev.name, ev.sh = "btab", false
		}
	case 127, 8:
		ev.name = "bs"
	case 27:
		ev.name = "esc"
	default:
		if cp < 32 || cp > unicode.MaxRune || cp >= 57344 && cp <= 63743 {
			return // kitty's private-use keys (keypad, F13+, media, bare modifiers) are not text
		}
		r := rune(cp)
		if ev.ctl {
			r = unicode.ToLower(r)
		}
		if ev.sh && !ev.ctl {
			r = unicode.ToUpper(r) // kitty reports the unshifted key: Alt+Shift+g is M-G
			ev.sh = false
		}
		ev.name, ev.r = "rune", r
	}
	out(ev)
}

func (e *Editor) mouse(ev event) {
	if v := e.viewMode(); v == vRead || v == vSplit && ev.x >= e.edW && !e.dragging {
		e.comp, e.fix = nil, nil
		e.pvMouse(ev)
		return
	}
	b := ev.b
	if b&64 == 0 { // a click moves the cursor: popups anchored to the old spot go
		e.comp, e.fix = nil, nil
	}
	if b&64 != 0 { // wheel
		if b&3 == 0 {
			e.scrollBy(-3)
		} else if b&3 == 1 {
			e.scrollBy(3)
		}
		return
	}
	posAt := func() (Pos, bool) {
		y := ev.y - 1
		if y < 0 {
			return Pos{}, false
		}
		if y >= len(e.rows) {
			L := len(e.lines) - 1
			return Pos{L, e.lineLen(L)}, true
		}
		ri := e.rows[y]
		return Pos{ri.L, e.indexAtCol(ri.L, ri.k, max(ev.x-e.left-e.gutter, 0))}, true
	}
	motion := b&32 != 0
	switch {
	case b&3 == 0 && !motion && !ev.rel:
		p, ok := posAt()
		if !ok || ev.y >= e.H-1 {
			return
		}
		e.follow = true
		now := time.Now()
		if now.Sub(e.lastClick) < 400*time.Millisecond && p.L == e.clickPos.L && abs(p.C-e.clickPos.C) < 2 {
			e.clicks++
		} else {
			e.clicks = 1
		}
		e.lastClick, e.clickPos = now, p
		switch {
		case e.clicks == 2:
			a, z := e.wordAt(p)
			e.anchor, e.cur, e.hasSel = a, z, true
		case e.clicks >= 3:
			e.anchor, e.cur, e.hasSel = Pos{p.L, 0}, Pos{p.L, e.lineLen(p.L)}, true
			e.clicks = 0
		default:
			if ev.sh || ev.b&4 != 0 {
				e.moveTo(p, true)
			} else {
				e.cur, e.anchor, e.hasSel = p, p, false
			}
			e.dragging = true
		}
		e.want, e.brk = -1, true
	case motion && e.dragging:
		if ev.y <= 0 {
			e.scrollBy(-1)
			e.follow = false
		} else if ev.y >= e.H-1 {
			e.scrollBy(1)
		}
		ev.y = min(max(ev.y, 1), e.H-2)
		if p, ok := posAt(); ok {
			e.hasSel = true
			e.cur = p
			e.want = -1
		}
	case ev.rel:
		e.dragging = false
	}
}

func abs(a int) int {
	if a < 0 {
		return -a
	}
	return a
}

func (p *prompt) cursor() int {
	if p.at < 0 || p.at > len(p.text) {
		return len(p.text)
	}
	return p.at
}

// setText edits the prompt line, leaving the cursor at "at".
func (p *prompt) setText(t []rune, at int) {
	p.text, p.at = t, at
	if at >= len(t) {
		p.at = -1
	}
	if p.onChange != nil {
		p.onChange(string(p.text))
	}
}

func (p *prompt) insertText(s string) {
	at := p.cursor()
	ins := []rune(s)
	t := slices.Concat(p.text[:at], ins, p.text[at:])
	p.setText(t, at+len(ins))
}

func (e *Editor) handlePrompt(ev event) {
	p := e.prompt
	done := func() { e.prompt = nil }
	if p.keys != "" && ev.t == 'k' && ev.name == "rune" && !ev.ctl && !ev.alt {
		if strings.ContainsRune(p.keys, ev.r) {
			done()
			p.choice(ev.r)
		}
		return
	}
	at := p.cursor()
	switch {
	case p.keys != "" && ev.name != "esc" && !ev.ctl:
	case ev.t == 'p':
		p.insertText(strings.ReplaceAll(strings.ReplaceAll(ev.text, "\r", ""), "\n", " "))
	case ev.t != 'k':
	case ev.name == "esc" || (ev.ctl && ev.r == 'c') || (ev.ctl && ev.r == 'q'):
		if p.onCancel != nil {
			p.onCancel()
		}
		done()
	case ev.name == "enter":
		done()
		if p.onEnter != nil {
			p.onEnter(string(p.text))
		}
	case ev.name == "bs" && ev.alt, ev.ctl && ev.r == 'w':
		w := len(trimWord(p.text[:at]))
		p.setText(slices.Concat(p.text[:w], p.text[at:]), w)
	case ev.name == "bs":
		if at > 0 {
			p.setText(slices.Concat(p.text[:at-1], p.text[at:]), at-1)
		}
	case ev.name == "del", ev.ctl && ev.r == 'd':
		if at < len(p.text) {
			p.setText(slices.Concat(p.text[:at], p.text[at+1:]), at)
		}
	case ev.name == "left":
		p.at = max(at-1, 0)
	case ev.name == "right":
		p.at = min(at+1, len(p.text))
	case ev.name == "home", ev.ctl && ev.r == 'a':
		p.at = 0
	case ev.name == "end", ev.ctl && ev.r == 'e':
		p.at = -1
	case ev.name == "down" || (ev.ctl && ev.r == 'n') || (ev.ctl && ev.r == 'f') || ev.name == "f3" && !ev.sh:
		if p.onNext != nil {
			p.onNext(true)
		}
	case ev.name == "up" || (ev.ctl && ev.r == 'p') || ev.name == "f3":
		if p.onNext != nil {
			p.onNext(false)
		}
	case ev.ctl && ev.r == 'u':
		p.setText(p.text[at:], 0)
	case ev.ctl && ev.r == 'k':
		p.setText(slices.Clone(p.text[:at]), at)
	case ev.ctl && ev.r == 'v':
		if c := e.clipGet(); c != "" {
			p.insertText(strings.ReplaceAll(strings.ReplaceAll(c, "\r", ""), "\n", " "))
		}
	case ev.name == "rune" && !ev.ctl && !ev.alt:
		p.insertText(string(ev.r))
	}
}

func (e *Editor) key(ev event) {
	e.follow = true
	if e.viewMode() == vRead && e.readKey(ev) {
		return
	}
	if m := e.fix; m != nil {
		e.fix = nil
		switch {
		case ev.name == "up", ev.ctl && ev.r == 'p':
			m.sel = (m.sel + len(m.items) - 1) % max(len(m.items), 1)
			e.fix = m
			return
		case ev.name == "down", ev.ctl && ev.r == 'n':
			m.sel = (m.sel + 1) % max(len(m.items), 1)
			e.fix = m
			return
		case ev.name == "enter" || ev.name == "tab":
			if m.sel < len(m.items) {
				m.items[m.sel].run()
			}
			return
		case ev.name == "rune" && ev.r >= '1' && ev.r <= '9' && !ev.ctl && !ev.alt:
			if i := int(ev.r - '1'); i < len(m.items) {
				m.items[i].run()
			}
			return
		case ev.name == "esc", ev.name == "f7":
			return
		}
	}
	if c := e.comp; c != nil {
		switch {
		case ev.name == "up", ev.ctl && ev.r == 'p':
			c.sel = (c.sel + len(c.shown) - 1) % len(c.shown)
			return
		case ev.name == "down", ev.ctl && ev.r == 'n':
			c.sel = (c.sel + 1) % len(c.shown)
			return
		case ev.name == "tab", ev.name == "enter" && !c.exact():
			e.acceptComp()
			return
		case ev.name == "esc":
			e.comp = nil
			return
		}
	}
	if e.vim {
		if e.vimKey(ev) {
			return
		}
		defer e.vimClamp()
	}
	typing := ev.name == "bs" && !ev.alt || ev.name == "rune" && !ev.ctl && !ev.alt
	defer func() {
		if typing && (e.comp != nil || ev.name == "rune") {
			e.complete(false)
		} else if !(ev.ctl && ev.r == ' ') {
			e.comp = nil
		}
	}()
	if ev.t != 'k' || ev.name != "rune" || !(ev.ctl && ev.r == 'q') {
		e.quitArmed = false
	}
	if e.lang == 'm' && e.mdKey(ev) {
		return
	}
	sh := ev.sh
	switch ev.name {
	case "up":
		if ev.alt {
			e.moveLines(-1)
		} else if ev.ctl {
			e.paraMove(-1, sh)
		} else {
			e.rowMove(-1, sh)
		}
		return
	case "down":
		if ev.alt {
			e.moveLines(1)
		} else if ev.ctl {
			e.paraMove(1, sh)
		} else {
			e.rowMove(1, sh)
		}
		return
	case "pgup":
		e.rowMove(-(e.textRows() - 2), sh)
		return
	case "pgdn":
		e.rowMove(e.textRows()-2, sh)
		return
	case "left":
		e.want = -1
		switch {
		case ev.ctl || ev.alt:
			e.moveTo(e.wordLeft(e.cur), sh)
		case e.hasSel && !sh:
			a, _, _ := e.selRange()
			e.moveTo(a, false)
		default:
			e.moveTo(e.left1(e.cur), sh)
		}
		return
	case "right":
		e.want = -1
		switch {
		case ev.ctl || ev.alt:
			e.moveTo(e.wordRight(e.cur), sh)
		case e.hasSel && !sh:
			_, z, _ := e.selRange()
			e.moveTo(z, false)
		default:
			e.moveTo(e.right1(e.cur), sh)
		}
		return
	case "home":
		e.want = -1
		if ev.ctl {
			e.moveTo(Pos{}, sh)
		} else {
			e.moveTo(e.smartHome(), sh)
		}
		return
	case "end":
		e.want = -1
		if ev.ctl {
			L := len(e.lines) - 1
			e.moveTo(Pos{L, e.lineLen(L)}, sh)
		} else {
			e.moveTo(e.rowEnd(), sh)
		}
		return
	case "enter":
		if ev.alt {
			e.openFix()
		} else {
			e.newline()
		}
		return
	case "bs":
		if ev.alt {
			e.deleteWordBack()
		} else {
			e.backspace()
		}
		return
	case "del":
		if ev.ctl || ev.alt {
			e.deleteWordFwd()
		} else {
			e.deleteFwd()
		}
		return
	case "tab":
		e.indent(false)
		return
	case "btab":
		e.indent(true)
		return
	case "esc":
		e.hasSel, e.search = false, ""
		return
	case "f1":
		e.keysHelp()
		return
	case "f2":
		e.reference("")
		return
	case "f7":
		e.openFix()
		return
	case "f8":
		e.nextProblem(!sh)
		return
	case "f3":
		e.findAgain(!sh)
		return
	}
	if ev.name != "rune" {
		return
	}
	if ev.ctl {
		switch ev.r {
		case 's':
			e.save()
		case 'q':
			if e.autoSave() {
				e.quit = true
			} else if e.dirty && !e.quitArmed {
				e.quitArmed = true
				e.setMsg("unsaved changes — ^Q again to discard, ^S to save")
			} else {
				e.quit = true
			}
		case 'z':
			e.undoOnce()
		case 'y':
			e.redoOnce()
		case 'f':
			e.askFind()
		case ' ':
			e.complete(true)
		case 'g':
			e.goTo()
		case 'r':
			e.askReplace()
		case 'p':
			e.finder("")
		case 'w':
			e.deleteWordBack()
		case '/':
			e.toggleComment()
		case 't':
			e.setTheme(e.themeIdx + 1)
			e.setMsg("theme: %s  (%d/%d)", e.th.p.name, e.themeIdx+1, len(palettes))
			e.saveConfig()
		case 'l':
			e.focus = !e.focus
			e.setMsg("focus %s", map[bool]string{true: "on", false: "off"}[e.focus])
			e.saveConfig()
		case 'b':
			if e.typst == "" {
				e.setMsg("typst not found — run typy --install")
			} else {
				e.setMsg("checking…")
				e.startCheck()
			}
		case 'o':
			e.followLink()
		case 'c':
			if s := e.selText(); s != "" {
				e.clipSet(s)
				e.setMsg("copied")
			}
		case 'x':
			if s := e.selText(); s != "" {
				e.clipSet(s)
				e.deleteSel()
			} else {
				e.cutLine()
			}
		case 'k':
			e.cutLine()
		case 'v':
			if s := e.clipGet(); s != "" && !e.mdPaste(s) {
				e.insert(s, 'x')
			}
		case 'a':
			e.want = -1
			e.moveTo(e.rowHome(), false)
		case 'e':
			e.want = -1
			e.moveTo(e.rowEnd(), false)
		case 'd': // duplicate line
			L := e.cur.L
			s := "\n" + string(e.lines[L].r)
			e.edit(Pos{L, e.lineLen(L)}, Pos{L, e.lineLen(L)}, s, 'x')
			e.cur.L++
			e.brk = true
		}
		return
	}
	if ev.alt {
		switch ev.r {
		case 'b':
			e.moveTo(e.wordLeft(e.cur), sh)
		case 'f':
			e.moveTo(e.wordRight(e.cur), sh)
		case 'd':
			e.deleteWordFwd()
		case 'l':
			e.expandSel()
		case 'g':
			e.findAgain(true)
		case 'G':
			e.findAgain(false)
		case 'h':
			e.help = !e.help
		case 'p':
			e.setView((e.view + 1) % 3)
		case 'v':
			e.setVim(!e.vim)
		case 'q':
			e.textOp("reflow")
		case 'j':
			e.textOp("join")
		case 'n':
			e.numbers = !e.numbers
			e.saveConfig()
		case 't':
			e.setTheme(e.themeIdx - 1)
			e.setMsg("theme: %s  (%d/%d)", e.th.p.name, e.themeIdx+1, len(palettes))
			e.saveConfig()
		case '-', '_':
			e.width = max(e.width-4, 30)
			e.saveConfig()
		case '=', '+':
			e.width = min(e.width+4, 160)
			e.saveConfig()
		case 'a':
			e.anchor, e.hasSel = Pos{}, true
			L := len(e.lines) - 1
			e.cur = Pos{L, e.lineLen(L)}
		case 'w':
			e.autosave = !e.autosave
			e.saveConfig()
			if e.autosave {
				e.setMsg("autosave on")
				e.scheduleSave()
			} else {
				e.setMsg("autosave off — ^S saves")
			}
		case 'u':
			e.askUninstall()
		case 'o':
			e.goBack()
		case 'z':
			e.redoOnce()
		case '/':
			e.toggleComment()
		case 'k': // explain what the cursor is on, else look up the word
			if d := e.contextDoc(); d != nil {
				e.referenceAt("", d)
			} else {
				a, z := e.wordAt(e.cur)
				e.reference(strings.Trim(e.text(a, z), "#.-' "))
			}
		case 'e':
			e.problems()
		case 's':
			e.proseOn = !e.proseOn
			e.saveConfig()
			if e.proseOn && !have("harper-ls") {
				e.setMsg("spelling & grammar need harper-ls: brew install harper (or typy --install)")
			} else if e.proseOn {
				e.proseOpen()
				e.setMsg("spelling & grammar on")
			} else {
				e.stopProse()
				e.setMsg("spelling & grammar off")
			}
		}
		return
	}
	e.optionHint(ev.r)
	e.typeRune(ev.r)
}

var macOptionGlyph = map[rune]rune{'ø': 'o', '˚': 'k', 'å': 'a', 'ß': 's', '†': 't', '˙': 'h', '∫': 'b', 'ƒ': 'f',
	'∂': 'd', '¬': 'l', 'Ω': 'z', '∑': 'w', '÷': '/', '≠': '=', '˜': 'n', '´': 'e', '¨': 'u'}

func (e *Editor) optionHint(r rune) {
	k, ok := macOptionGlyph[r]
	if !ok || e.hinted || runtime.GOOS != "darwin" {
		return
	}
	e.hinted = true
	e.setMsg("typed %c — if you meant M-%c, set Option to act as Meta/Esc+ in your terminal's settings · ^P > lists every command", r, k)
}

func (e *Editor) handle(ev event) {
	if ev.t == 'f' {
		if ev.rel { // the terminal lost focus: the user went elsewhere, so save now
			e.autoSave()
		}
		return
	}
	if e.pick != nil {
		e.pickEvent(ev)
		return
	}
	if e.prompt != nil {
		e.handlePrompt(ev)
		return
	}
	switch ev.t {
	case 'k':
		e.key(ev)
	case 'm':
		e.mouse(ev)
		e.vimClamp()
	case 'p':
		e.follow, e.comp, e.fix = true, nil, nil
		s := strings.ReplaceAll(strings.ReplaceAll(ev.text, "\r\n", "\n"), "\r", "\n")
		if !e.mdPaste(s) {
			e.insert(s, 'x')
		}
	}
}
