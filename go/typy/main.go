// typy — a zen editor for Typst and Markdown. Zero dependencies.

package main

import (
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"syscall"
	"time"
)

const version = "2.0"

func dumpLex(path string) {
	data, _ := os.ReadFile(path)
	e := newEditor()
	for i, p := range strings.Split(string(data), "\n") {
		if i == 0 {
			e.lines = nil
		}
		e.lines = append(e.lines, newLine([]rune(p)))
	}
	e.root = findRoot(filepath.Dir(path))
	if e.root != "" {
		e.wiki = scanWiki(e.root)
	}
	names := [nStyles]byte{}
	for i := range names {
		names[i] = '?'
	}
	set := func(s uint8, c byte) { names[s] = c }
	set(sText, '.')
	set(sHead1, 'H')
	set(sHead2, 'h')
	set(sMarker, 'm')
	set(sStrong, 'B')
	set(sEmph, 'I')
	set(sStrongEmph, 'J')
	set(sComment, 'c')
	set(sRaw, 'r')
	set(sRawDelim, 'd')
	set(sRawLang, 'l')
	set(sMath, 'M')
	set(sMathD, '$')
	set(sMathOp, 'o')
	set(sMathFn, 'f')
	set(sMathSym, 'y')
	set(sMathVar, 'v')
	set(sHash, '#')
	set(sKeyword, 'K')
	set(sFunc, 'F')
	set(sIdent, 'i')
	set(sParam, 'p')
	set(sString, 's')
	set(sNumber, 'n')
	set(sConst, 'C')
	set(sType, 'T')
	set(sOp, '-')
	set(sPunct, ',')
	set(sLabel, 'L')
	set(sRef, '@')
	set(sLink, 'u')
	set(sWiki, 'W')
	set(sWikiBad, 'X')
	set(sWikiText, 'w')
	set(sEsc, 'e')
	set(sDef, 'D')
	set(sField, 'x')
	set(sTKey, 'k')
	set(sTKeyU, 'q')
	set(sTStr, 'S')
	set(sTNum, 'N')
	set(sTDate, 'A')
	set(sTBool, 'Z')
	set(sTDelim, '+')
	set(sTPunct, ':')
	set(sTComment, ';')
	set(sUserFn, 'g')
	set(sCtl, 'j')
	set(sModule, 'O')
	set(sUnit, 'U')
	set(sParDef, 'a')
	set(sPath, 'P')
	set(sHead3, 'G')
	set(sRefBad, 'R')
	set(sCite, 'Q')
	set(sCText, 't')
	set(sCBrk, '[')
	set(sBad, '!')
	for i, c := range "~=q>oxtHfliRcad" { // the Markdown styles, sStrike to sDel
		names[int(sStrike)+i] = byte(c)
	}
	e.path = path
	e.mdSpec = os.Getenv("TYPY_MARKDOWN")
	e.setLang()
	e.lexTo(len(e.lines))
	e.restyle(0, len(e.lines))
	for i, l := range e.lines {
		b := make([]byte, len(l.sty))
		for c, s := range l.sty {
			b[c] = names[s]
		}
		if e.lang == 't' {
			for _, r := range e.refRuns(i) { // as render shows them
				for c := r[0]; c < r[1]; c++ {
					b[c] = names[r[2]]
				}
			}
		}
		if e.lang != 'm' {
			fmt.Printf("%s\n%s   [%q]\n", string(l.r), b, e.states[i+1])
			continue
		}
		f := make([]byte, len(l.fl)) // what the rendered view makes of each rune
		for c, v := range l.fl {
			f[c] = '.'
			for k, n := range "BISMCLhU" {
				if v&(1<<k) != 0 {
					f[c] = byte(n)
				}
			}
		}
		fmt.Printf("%s\n%s\n%s   kind %d lvl %d call %d pfx %d cont %v\n", string(l.r), b, f, l.md.kind, l.md.lvl, l.md.call, l.md.pfx, l.md.cont)
	}
}

func main() {
	args := os.Args[1:]
	line := 0
	var file string
	for i := 0; i < len(args); i++ {
		a := args[i]
		switch {
		case a == "--install" || a == "install":
			if err := install(); err != nil {
				fmt.Fprintln(os.Stderr, "install:", err)
				os.Exit(1)
			}
			return
		case a == "--uninstall" || a == "uninstall":
			if gone := uninstall(); len(gone) == 0 {
				fmt.Println("nothing to remove")
			} else {
				fmt.Println("removed:\n  " + strings.Join(gone, "\n  "))
			}
			return
		case a == "-v" || a == "--version":
			fmt.Println("typy", version)
			return
		case a == "-h" || a == "--help":
			fmt.Println("typy [+line] [file|dir]     Typst, Markdown, or anything else; F1 inside for help\n  --install   install to " + installDir() + " (and typst, harper if missing)\n  --uninstall remove typy and its settings (also M-u inside the editor)\n  --themes    list themes\n\nwith no file, or a directory, typy opens the browser\nspelling & grammar come from Harper (brew install harper); for British spelling put\ndialect=british in " + configPath() + " (also canadian, australian, indian)\n\nkeys:")
			cat := ""
			for _, k := range keyHelp {
				if k.cat != cat {
					cat = k.cat
					fmt.Printf("\n  %s\n", cat)
				}
				fmt.Printf("    %s\n", k.line())
			}
			return
		case a == "--themes":
			for _, p := range palettes {
				fmt.Println(p.name)
			}
			return
		case a == "--lex" && i+1 < len(args):
			dumpLex(args[i+1])
			return
		case strings.HasPrefix(a, "+") && len(a) > 1:
			line, _ = strconv.Atoi(a[1:])
		default:
			file = a
		}
	}
	offerInstall()

	e := newEditor()
	e.loadConfig()
	e.loadRecent()
	startDir := ""
	if st, err := os.Stat(file); file == "" || (err == nil && st.IsDir()) {
		if startDir, err = filepath.Abs(file); err != nil {
			startDir = "."
		}
		file = ""
	}
	if file != "" {
		if err := e.load(file); err != nil {
			fmt.Fprintln(os.Stderr, "typy:", err)
			os.Exit(1)
		}
		if line > 0 {
			e.cur = e.clampPos(Pos{line - 1, 0})
		} else if !e.dirty {
			e.restoreCursor()
		}
		e.remember(e.path, e.cur)
	}
	if err := makeRaw(); err != nil {
		fmt.Fprintln(os.Stderr, "typy needs a terminal:", err)
		os.Exit(1)
	}
	os.Stdout.WriteString(termOn)
	cleanup := func() {
		os.Stdout.WriteString(termOff)
		restoreTerm()
	}
	defer func() {
		if r := recover(); r != nil {
			cleanup()
			if p := e.rescue(); p != "" {
				fmt.Fprintln(os.Stderr, "typy crashed; unsaved changes are in", p)
			}
			panic(r)
		}
	}()
	e.W, e.H = termSize()
	if e.typst == "" {
		e.setMsg("typst not found — live checks off (typy --install)")
	} else if e.proseOn && !have("harper-ls") {
		e.setMsg("spelling & grammar need harper: brew install harper (or typy --install)")
	}
	if startDir != "" {
		e.browse(startDir, "")
	} else {
		e.startCheck()
	}

	in := make(chan []byte, 16)
	go func() {
		buf := make([]byte, 8192)
		for {
			n, err := os.Stdin.Read(buf)
			if n > 0 {
				in <- slices.Clone(buf[:n])
			}
			if err != nil {
				close(in)
				return
			}
		}
	}()
	winch := make(chan os.Signal, 1)
	signal.Notify(winch, syscall.SIGWINCH)
	term := make(chan os.Signal, 1)
	signal.Notify(term, syscall.SIGTERM, syscall.SIGHUP, syscall.SIGINT)
	tstp := make(chan os.Signal, 1)
	signal.Notify(tstp, syscall.SIGTSTP)
	tick := time.NewTicker(time.Second)
	defer tick.Stop()

	var p parser
	var esc <-chan time.Time
	lost := func() { // the terminal went away: nobody can answer a prompt
		e.quit = true
		e.autoSave()
		if r := e.rescue(); r != "" {
			exitNote = "typy: unsaved changes are in " + r
		}
	}
	for !e.quit {
		e.render()
		select {
		case data, ok := <-in:
			for more := true; more && ok && !e.quit; { // take all queued input before repainting
				p.feed(data, e.handle)
				select {
				case data, ok = <-in:
				default:
					more = false
				}
			}
			esc = nil
			if !ok {
				lost()
			} else if p.pendingEsc() {
				wait := 60 * time.Millisecond // Esc vs. Alt-key: long enough for ssh and tmux
				if p.partialSeq() {
					wait = 600 * time.Millisecond // a sequence was started: give a slow link time to finish it
				}
				esc = time.After(wait)
			}
		case <-esc:
			esc = nil
			p.flushEsc(e.handle)
		case b := <-e.pickCh:
			if p := e.pick; p != nil && b.id == p.scan {
				p.items = append(p.items, b.items...)
				p.scanning = !b.done
				p.stale = true
			}
		case <-winch:
			e.W, e.H = termSize()
			e.prev = nil
			os.Stdout.WriteString("\x1b[2J")
		case <-term:
			lost()
		case <-tstp: // kill -TSTP: hand the terminal back, stop, and take it again on fg
			e.autoSave()
			cleanup()
			signal.Reset(syscall.SIGTSTP)
			syscall.Kill(os.Getpid(), syscall.SIGTSTP)
			signal.Notify(tstp, syscall.SIGTSTP) // running again
			makeRaw()
			os.Stdout.WriteString(termOn + "\x1b[2J")
			e.W, e.H = termSize()
			e.prev = nil
			for _, im := range e.imgs { // the terminal may have forgotten them
				im.id = 0
			}
		case <-e.checkTick:
			e.startCheck()
		case <-e.proseTick:
			e.proseSync()
		case <-e.saveTick:
			e.autoSaveBg()
		case f := <-e.fontRes:
			e.fonts = f
			if e.comp != nil {
				e.complete(false)
			}
		case r := <-e.saveRes:
			e.finishSave(r, true)
		case im := <-e.imgRes:
			if e.imgs[im.path] != nil {
				e.imgs[im.path] = im
			}
		case m := <-e.harpCh:
			e.harperMsg(m)
		case r := <-e.checkRes:
			e.checking = false
			if r.version == e.version {
				e.diags, e.diagOK = r.diags, r.msg == ""
				if r.msg != "" && len(r.diags) == 0 {
					e.setMsg("%s", r.msg)
				}
			} else {
				e.scheduleCheck()
			}
		case w := <-e.wikiRes:
			if w.root == e.root || w.root == e.vault {
				e.wiki = w
				e.relex()
			}
		case got := <-wpedia.res:
			e.wpDone(got)
		case <-tick.C:
			e.watch()
			e.wpScan()
			e.imageTick()
			if h := e.harp; h != nil && h.busy && time.Since(h.busyAt) > 10*time.Second {
				h.busy = false // it never answered; try again
				e.proseSync()
			}
		}
	}
	e.stopCheck()
	e.stopProse()
	if !uninstalled {
		e.remember(e.path, e.cur)
		e.saveRecent()
	}
	cleanup()
	if exitNote != "" {
		fmt.Println(exitNote)
	}
}
