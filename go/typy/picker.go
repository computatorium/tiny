package main

import (
	"bytes"
	"context"
	"fmt"
	"io/fs"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

type pickItem struct {
	text, fold []rune // shown text, and the same with case and accents folded
	base       int    // where the file name starts in text
	path       string
	dir        bool
	rank       int // added to the match score
	pos        Pos // go-to target
	virtual    bool
	create     bool
	pfx, note  string // drawn before and after text, never matched or cut
	doc        *tyDoc
	cut        int    // when > 0, only this much of text is drawn; the rest is search words
	run        *event // a command palette entry: the key it stands for,
	act        func() // or what it does
}

type scored struct {
	it    *pickItem
	score int
}

type pickBatch struct {
	id    int
	items []*pickItem
	done  bool
}

type picker struct {
	mode     byte // 'f' files, 'b' browse, 'g' go to, 'h' help
	title    string
	dir      string
	q        []rune
	items    []*pickItem
	shown    []scored
	fq       []rune // the query shown reflects
	fn       int    // how many items shown reflects
	sel, top int
	stale    bool
	selName  string
	selDoc   *tyDoc
	hidden   bool
	listTop  int // screen row of the first list row, for the mouse
	scan     int
	scanning bool
	stop     context.CancelFunc
	lastClk  time.Time
	pvPath   string
	pvLines  []*Line
	ext      string // what a new file is called when no extension is typed
}

var accentRunes = func() map[rune]rune {
	m := map[rune]rune{}
	for to, from := range map[rune]string{'a': "àáâãäå", 'c': "ç", 'e': "èéêë", 'i': "ìíîï", 'n': "ñ", 'o': "òóôõö", 'u': "ùúûü", 'y': "ýÿ", 's': "ß"} {
		for _, r := range from {
			m[r] = to
		}
	}
	return m
}()

func foldRune(r rune) rune {
	if r < 0x80 {
		if r >= 'A' && r <= 'Z' {
			return r + 32
		}
		return r
	}
	r = unicode.ToLower(r)
	if f, ok := accentRunes[r]; ok {
		return f
	}
	return r
}

func newItem(text string) *pickItem {
	it := &pickItem{text: []rune(text)}
	it.fold = make([]rune, len(it.text))
	for i, r := range it.text {
		it.fold[i] = foldRune(r)
		if r == '/' && i+1 < len(it.text) {
			it.base = i + 1
		}
	}
	return it
}

// A smart-case token: case matters only if the user typed a capital.
type fzToken struct {
	q     []rune
	exact bool
}

func fzTokens(q []rune) []fzToken {
	var out []fzToken
	for _, f := range strings.Fields(string(q)) {
		t := fzToken{q: []rune(f)}
		t.exact = strings.ToLower(f) != f
		if !t.exact {
			for i, r := range t.q {
				t.q[i] = foldRune(r)
			}
		}
		out = append(out, t)
	}
	return out
}

const fzNone = math.MinInt32 / 2

func fzBonus(s []rune, j, base int) int {
	b := 0
	if j >= base {
		b = 3 // prefer the file name to the folders above it
	}
	if j == 0 {
		return b + 10
	}
	p, c := s[j-1], s[j]
	switch {
	case p == '/':
		b += 10
	case p == '-' || p == '_' || p == ' ' || p == '.':
		b += 7
	case unicode.IsLower(p) && unicode.IsUpper(c):
		b += 6
	}
	return b
}

var fzPrev, fzCur []int32 // kept between calls: this runs for every candidate

func fuzzy(t fzToken, it *pickItem, hl []bool) int {
	s, q := it.fold, t.q
	if t.exact {
		s = it.text
	}
	n, m := len(q), len(s)
	if n > m {
		return fzNone
	}
	for i, j := 0, 0; ; j++ { // most candidates fail here, cheaply
		if i == n {
			break
		}
		if j == m {
			return fzNone
		}
		if s[j] == q[i] {
			i++
		}
	}
	if cap(fzPrev) < m {
		fzPrev, fzCur = make([]int32, m*2), make([]int32, m*2)
	}
	prev, cur := fzPrev[:m], fzCur[:m]
	var back []int32
	if hl != nil {
		back = make([]int32, n*m)
	}
	const hit, gapOpen, gapExt, run = 16, 3, 1, 8
	for j := range prev {
		prev[j] = fzNone
		if s[j] == q[0] {
			prev[j] = int32(hit + 2*fzBonus(it.text, j, it.base))
		}
	}
	for i := 1; i < n; i++ {
		best, from := int32(fzNone), int32(-1) // best way to arrive after a gap
		for j := 0; j < m; j++ {
			cur[j] = fzNone
			if j == 0 {
				continue
			}
			if best > fzNone {
				best -= gapExt
			}
			if prev[j-1] > fzNone && prev[j-1]-gapOpen > best {
				best, from = prev[j-1]-gapOpen, int32(j-1)
			}
			if s[j] != q[i] {
				continue
			}
			b := int32(fzBonus(it.text, j, it.base))
			if best > fzNone {
				cur[j] = best + hit + b
				if back != nil {
					back[i*m+j] = from
				}
			}
			if prev[j-1] > fzNone {
				if v := prev[j-1] + hit + max(b, run); v >= cur[j] {
					cur[j] = v
					if back != nil {
						back[i*m+j] = int32(j - 1)
					}
				}
			}
		}
		prev, cur = cur, prev
	}
	best, at := int32(fzNone), -1
	for j, v := range prev {
		if v >= best {
			best, at = v, j
		}
	}
	if at < 0 || best <= fzNone {
		return fzNone
	}
	if hl != nil {
		for i := n - 1; i >= 0 && at >= 0; i-- {
			hl[at] = true
			at = int(back[i*m+at])
		}
	}
	return int(best)
}

func (p *picker) score(toks []fzToken, it *pickItem) int {
	sum := it.rank
	for _, t := range toks {
		v := fuzzy(t, it, nil)
		if v == fzNone {
			return fzNone
		}
		sum += v
	}
	return sum
}

func (p *picker) refilter() {
	p.stale = false
	toks := fzTokens(p.q)
	same := slices.Equal(p.fq, p.q)
	narrow := len(p.fq) > 0 && len(p.q) > len(p.fq) && slices.Equal(p.q[:len(p.fq)], p.fq)
	old := p.shown
	p.shown = old[:0]
	add := func(it *pickItem) {
		if v := p.score(toks, it); v != fzNone && !it.virtual {
			p.shown = append(p.shown, scored{it, v})
		}
	}
	switch {
	case same: // the scores stand; only what the scan added is new
		p.shown = slices.DeleteFunc(old, func(s scored) bool { return s.it.virtual })
		for _, it := range p.items[p.fn:] {
			add(it)
		}
	case narrow:
		for _, s := range old {
			add(s.it)
		}
		for _, it := range p.items[p.fn:] {
			add(it)
		}
	default:
		for _, it := range p.items {
			add(it)
		}
	}
	if len(toks) > 0 {
		slices.SortStableFunc(p.shown, func(a, b scored) int {
			if a.score != b.score {
				return b.score - a.score
			}
			return len(a.it.text) - len(b.it.text)
		})
	}
	p.fq, p.fn = slices.Clone(p.q), len(p.items)
	if v, only := p.virtualItem(); v != nil {
		if only {
			p.shown = p.shown[:0]
			p.fq, p.fn = nil, 0 // shown no longer reflects any query: start over next time
		}
		p.shown = append(p.shown, scored{it: v})
	}
	if !same {
		p.sel, p.top = 0, 0
	}
	if p.selName != "" {
		if i := slices.IndexFunc(p.shown, func(s scored) bool { return string(s.it.text) == p.selName }); i >= 0 {
			p.sel = i
		}
		p.selName = ""
	}
	if p.selDoc != nil {
		if i := slices.IndexFunc(p.shown, func(s scored) bool { return s.it.doc == p.selDoc }); i >= 0 {
			p.sel = i
		}
		p.selDoc = nil
	}
	p.sel = max(min(p.sel, len(p.shown)-1), 0)
}

var gotoRe = regexp.MustCompile(`^\s*(\d+)\s*(?::\s*(\d*))?\s*$`)

func (p *picker) virtualItem() (it *pickItem, only bool) {
	q := strings.TrimSpace(string(p.q))
	switch {
	case q == "":
	case p.mode == 'g':
		if m := gotoRe.FindStringSubmatch(q); m != nil {
			l, _ := strconv.Atoi(m[1])
			c, _ := strconv.Atoi(m[2])
			it = newItem("line " + q)
			it.pfx = "→ "
			it.pos = Pos{max(l-1, 0), max(c-1, 0)}
			it.virtual = true
			return it, true
		}
	case p.mode == 'b':
		if q == ".." || q[0] == '/' || q[0] == '~' || strings.HasPrefix(q, "./") || strings.HasPrefix(q, "../") {
			abs := expandPath(q)
			if !filepath.IsAbs(abs) {
				abs = filepath.Join(p.dir, abs)
			}
			it = newItem(abs)
			it.pfx, it.path, it.virtual = "→ ", abs, true
			if st, err := os.Stat(abs); err == nil && st.IsDir() {
				it.dir = true
			}
			return it, true
		}
		name := q
		if filepath.Ext(name) == "" && !strings.HasSuffix(name, "/") {
			name += p.ext
		}
		if slices.ContainsFunc(p.items, func(i *pickItem) bool {
			t := strings.TrimSuffix(string(i.text), "/")
			return t == strings.TrimSuffix(name, "/") || t == q
		}) {
			return nil, false
		}
		kind := "new file "
		if strings.HasSuffix(name, "/") {
			kind = "new folder "
		}
		it = newItem(name)
		it.pfx = "+ " + kind
		it.path, it.virtual, it.create = filepath.Join(p.dir, name), true, true
		it.dir = strings.HasSuffix(name, "/")
		return it, false
	}
	return nil, false
}

func (e *Editor) closePick() {
	if p := e.pick; p != nil && p.stop != nil {
		p.stop()
	}
	e.pick = nil
}

// startDir is where the document lives, or failing that the working directory.
func (e *Editor) startDir() string {
	if e.path != "" {
		return filepath.Dir(e.path)
	}
	d, _ := os.Getwd()
	return d
}

// projectRoot is the widest folder that plausibly belongs to this document.
func (e *Editor) projectRoot() string {
	if e.root != "" {
		return e.root
	}
	d := e.startDir()
	if up := findUp(d, "typst.toml", ".git"); up != "" {
		return up
	}
	return d
}

var binaryExt = set(".pdf", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".ico", ".avif", ".heic", ".zip", ".gz", ".tar", ".tgz", ".bz2", ".xz", ".7z",
	".woff", ".woff2", ".ttf", ".otf", ".ttc", ".mp3", ".mp4", ".mov", ".webm", ".wav", ".exe", ".dll", ".so", ".dylib", ".o", ".a", ".bin",
	".class", ".pyc", ".ds_store", ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx")

var skipDir = set("node_modules", "target", "__pycache__", "vendor", "venv", "dist")

// finder opens the fuzzy file finder over root ("" for the project).
func (e *Editor) finder(root string) {
	if root == "" {
		root = e.projectRoot()
	}
	e.closePick()
	ctx, stop := context.WithCancel(context.Background())
	e.scanID++
	p := &picker{mode: 'f', title: "Files", dir: root, scan: e.scanID, scanning: true, stop: stop, stale: true}
	e.pick = p
	seen := map[string]bool{}
	for i, r := range e.recent { // recent files lead, and keep an edge once filtering
		rel, err := filepath.Rel(root, r.path)
		if err != nil || strings.HasPrefix(rel, "..") {
			continue
		}
		if _, err := os.Stat(r.path); err != nil {
			continue
		}
		it := fileItem(root, rel)
		it.rank += max(24-i, 8)
		p.items = append(p.items, it)
		seen[rel] = true
	}
	go scanFiles(ctx, root, seen, e.scanID, e.pickCh)
}

func fileItem(root, rel string) *pickItem {
	it := newItem(rel)
	it.path = filepath.Join(root, rel)
	if ext := filepath.Ext(rel); ext == ".typ" || mdFileExts[ext] {
		it.rank = 8
	}
	return it
}

func scanFiles(ctx context.Context, root string, seen map[string]bool, id int, ch chan<- pickBatch) {
	var batch []*pickItem
	flush := func(done bool) bool {
		select {
		case ch <- pickBatch{id, batch, done}:
			batch = nil
			return true
		case <-ctx.Done():
			return false
		}
	}
	n := 0
	emit := func(rel string) bool {
		if seen[rel] || binaryExt[strings.ToLower(filepath.Ext(rel))] {
			return true
		}
		batch = append(batch, fileItem(root, rel))
		n++
		if len(batch) >= 4096 {
			return flush(false)
		}
		return true
	}
	const limit = 200_000
	listed := false
	if have("git") && findUp(root, ".git") != "" {
		cmd := exec.CommandContext(ctx, "git", "-C", root, "ls-files", "-co", "--exclude-standard", "-z")
		if out, err := cmd.Output(); err == nil {
			listed = true
			for _, rel := range strings.Split(string(out), "\x00") {
				if rel != "" && (n >= limit || !emit(rel)) {
					break
				}
			}
		}
	}
	if !listed {
		filepath.WalkDir(root, func(p string, d fs.DirEntry, err error) error {
			if err != nil {
				if d != nil && d.IsDir() {
					return filepath.SkipDir
				}
				return nil
			}
			if p == root {
				return nil
			}
			name := d.Name()
			if d.IsDir() {
				if strings.HasPrefix(name, ".") || skipDir[name] {
					return filepath.SkipDir
				}
				return nil
			}
			if strings.HasPrefix(name, ".") || !d.Type().IsRegular() {
				return nil
			}
			rel, _ := filepath.Rel(root, p)
			if n >= limit || !emit(rel) {
				return filepath.SkipAll
			}
			return nil
		})
	}
	flush(true)
}

func (e *Editor) browse(dir, sel string) {
	if dir == "" {
		dir = e.startDir()
		if e.path != "" && sel == "" {
			sel = filepath.Base(e.path)
		}
	}
	hidden := e.pick != nil && e.pick.hidden
	ents, err := os.ReadDir(dir)
	if err != nil {
		if e.pick != nil && e.pick.mode == 'b' {
			e.pick.q, e.pick.stale = nil, true
		}
		e.setMsg("%v", err)
		return
	}
	var dirs, files []*pickItem
	for _, d := range ents {
		name := d.Name()
		if !hidden && strings.HasPrefix(name, ".") {
			continue
		}
		isDir := d.IsDir()
		if d.Type()&fs.ModeSymlink != 0 {
			if st, err := os.Stat(filepath.Join(dir, name)); err == nil {
				isDir = st.IsDir()
			}
		}
		text := name
		if isDir {
			text += "/"
		}
		it := newItem(text)
		it.base, it.path, it.dir = 0, filepath.Join(dir, name), isDir
		if ext := filepath.Ext(name); ext == ".typ" || mdFileExts[ext] {
			it.rank = 8
		}
		if isDir {
			dirs = append(dirs, it)
		} else {
			files = append(files, it)
		}
	}
	byName := func(a, b *pickItem) int { return slices.Compare(a.fold, b.fold) }
	slices.SortFunc(dirs, byName)
	slices.SortFunc(files, byName)
	items := append(dirs, files...)
	if parent := filepath.Dir(dir); parent != dir {
		up := newItem("../")
		up.base, up.path, up.dir = 0, parent, true
		items = slices.Insert(items, 0, up)
	}
	e.closePick()
	home, _ := os.UserHomeDir()
	shown := dir
	if home != "" && (dir == home || strings.HasPrefix(dir, home+"/")) {
		shown = "~" + dir[len(home):]
	}
	e.pick = &picker{mode: 'b', title: shown, dir: dir, items: items, hidden: hidden, selName: sel, stale: true, ext: e.newExt()}
}

// goTo lists the document's headings; a number typed instead goes to that line.
func (e *Editor) goTo() {
	p := &picker{mode: 'g', title: "Go to", stale: true}
	sel := -1
	for _, h := range e.headings() {
		it := newItem(strings.Repeat("  ", h.lvl-1) + h.text)
		it.base, it.pos = 0, Pos{h.L, h.C}
		p.items = append(p.items, it)
		if h.L <= e.cur.L {
			sel++
		}
	}
	e.closePick()
	e.pick = p
	p.refilter()
	p.sel = max(sel, 0)
}

type keyDoc struct {
	cat, key, label string
	ev              *event // nil: documentation only (mouse, prompt keys…)
}

func kc(r rune) *event   { return &event{t: 'k', name: "rune", r: r, ctl: true} }
func ka(r rune) *event   { return &event{t: 'k', name: "rune", r: r, alt: true} }
func kn(n string) *event { return &event{t: 'k', name: n} }
func km(n string, sh, alt, ctl bool) *event {
	return &event{t: 'k', name: n, sh: sh, alt: alt, ctl: ctl}
}

var keyHelp = []keyDoc{
	{"File", "^S", "save (autosave also writes after every pause)", kc('s')},
	{"File", "M-w", "autosave on/off", ka('w')},
	{"File", "^Q", "quit (saves first when autosave is on)", kc('q')},
	{"File", "^P", "find a file in the project  (type > for commands)", kc('p')},
	{"File", "^O", "follow [[link]] under the cursor, or browse directories", kc('o')},
	{"File", "M-o", "back to the previous file", ka('o')},

	{"Navigate", "^G", "go to a heading or line number", kc('g')},
	{"Navigate", "Home", "smart home: row start, first non-blank, column 0", kn("home")},
	{"Navigate", "^A / ^E", "start / end of row", kc('a')},
	{"Navigate", "^Home ^End", "start / end of the document", km("home", false, false, true)},
	{"Navigate", "M-b M-f  ^← ^→", "word left / right", ka('b')},
	{"Navigate", "^↑ ^↓", "previous / next paragraph (macOS gives ^arrows to Mission Control unless freed)", km("down", false, false, true)},
	{"Navigate", "PgUp PgDn", "page up / down", nil},

	{"Select", "S-arrows", "extend the selection (with ^ by word, with Home/End to row ends)", nil},
	{"Select", "M-l", "expand selection: word, line, paragraph, all", ka('l')},
	{"Select", "M-a", "select all", ka('a')},
	{"Select", "mouse", "click · drag · double-click word · triple-click line · S-click extends", nil},
	{"Select", "Esc", "clear the selection and search highlight", kn("esc")},

	{"Edit", "^Z", "undo", kc('z')},
	{"Edit", "^Y  M-z", "redo", kc('y')},
	{"Edit", "^C", "copy (to the system clipboard too)", kc('c')},
	{"Edit", "^X", "cut selection, or the line", kc('x')},
	{"Edit", "^V", "paste", kc('v')},
	{"Edit", "^K", "cut line", kc('k')},
	{"Edit", "^D", "duplicate line", kc('d')},
	{"Edit", "^W  M-⌫", "delete word back", kc('w')},
	{"Edit", "M-d  ^Del", "delete word forward", ka('d')},
	{"Edit", "^/  M-/", "toggle comment", kc('/')},
	{"Edit", "M-↑ M-↓", "move line up / down", km("up", false, true, false)},
	{"Edit", "Tab  S-Tab", "indent / unindent selection or list item", nil},

	{"Search", "^F", "find  (in the prompt: ↓ ^N next · ↑ ^P previous)", kc('f')},
	{"Search", "F3  M-g", "find next", kn("f3")},
	{"Search", "S-F3  M-G", "find previous", km("f3", true, false, false)},
	{"Search", "^R", "find and replace  (y yes · n no · a all)", kc('r')},

	{"Edit", "M-q", "reflow the paragraph to the column width", ka('q')},
	{"Edit", "M-j", "join the lines of the paragraph or selection", ka('j')},

	{"Language", "^Space", "complete what fits here: names, parameters, links, paths (opens by itself)", kc(' ')},
	{"Language", "Tab  ↵", "accept the completion  (↑↓ choose · Esc close)", nil},
	{"Language", "F2", "the reference for Typst or Markdown, with examples: ↵ inserts", kn("f2")},
	{"Language", "M-k", "explain what is under the cursor", ka('k')},
	{"Language", "^B", "Typst: check now with the compiler · Markdown: bold", kc('b')},

	{"Markdown", "M-p", "the view: edit, split (source and rendering), read", ka('p')},
	{"Markdown", "M-m", "choose the flavour, switch extensions", ka('m')},
	{"Markdown", "M-i", "italic: around the selection or the word, and off again", ka('i')},
	{"Markdown", "M-c", "inline code, the same way", ka('c')},
	{"Markdown", "M-x", "tick or untick a task, or make the line one", ka('x')},
	{"Markdown", "M-1 … M-6", "make the line a heading of that level (M-0 or the same again: plain)", ka('1')},
	{"Markdown", "↵", "continues lists, tasks and quotes; closes a code fence", nil},
	{"Markdown", "Tab", "in a table: line the columns up and go to the next cell", nil},

	{"Problems", "F7  M-↵", "fix the spelling or grammar problem here, else go to the next (1-9 pick)", kn("f7")},
	{"Problems", "F8  S-F8", "next / previous problem", kn("f8")},
	{"Problems", "M-e", "list all problems", ka('e')},
	{"Problems", "M-s", "spelling & grammar on/off", ka('s')},

	{"View", "^T  M-t", "next / previous theme", kc('t')},
	{"View", "^L", "focus mode: dim all but the paragraph", kc('l')},
	{"View", "M-n", "line numbers", ka('n')},
	{"View", "M--  M-=", "narrower / wider column", ka('-')},
	{"View", "M-h", "hide the hints", ka('h')},
	{"View", "M-v", "vim keys on/off", ka('v')},
	{"View", "F1", "this list, and the manual", nil},

	{"Prompts", "← → Home End", "move in the prompt · ^A ^E too", nil},
	{"Prompts", "^U ^K ^W", "delete to start / to end / word back", nil},
	{"Pickers", "Tab", "file finder ⇄ directory browser", nil},
	{"Pickers", "← ⌫", "up a directory · M-. shows hidden files", nil},

	{"typy", "M-u", "uninstall typy", ka('u')},
}

func (k keyDoc) line() string { return fmt.Sprintf("%-15s %s", k.key, k.label) }

func (e *Editor) keysHelp() { e.keysHelpQuery("") }

func (e *Editor) keysHelpQuery(q string) {
	p := &picker{mode: 'h', title: "Help, commands & keys — type to filter, ↵ runs it", stale: true}
	cmd := func(text, cat string, rank int, act func()) {
		it := newItem(text + "  " + cat)
		it.base, it.cut, it.note, it.act, it.rank = 0, utf8.RuneCountInString(text), cat, act, rank
		p.items = append(p.items, it)
	}
	for i, t := range helpTopics() {
		label := "the manual: " + t
		if i == 0 {
			label = "the manual, from the start"
		}
		cmd(fmt.Sprintf("%-15s %s", "", label), "Help", 20, func() { e.helpOpen(map[bool]string{true: t}[i > 0]) })
	}
	for _, k := range keyHelp {
		d := k.line()
		it := newItem(d + "  " + k.cat) // the category is searchable, drawn as a note
		it.base, it.cut, it.note = 0, utf8.RuneCountInString(d), k.cat
		it.run = k.ev
		if k.ev == nil {
			it.rank = -50 // runnable ones first when the query ties
		}
		p.items = append(p.items, it)
	}
	for _, o := range textOpList {
		cmd(fmt.Sprintf("%-15s %s", "text "+o[0], o[1]), "Text tools", 0, func() { e.textOp(o[0]) })
	}
	e.closePick()
	e.pick = p
	p.setQuery([]rune(q))
}

func (e *Editor) pickAccept() {
	p := e.pick
	if len(p.shown) == 0 {
		return
	}
	it := p.shown[p.sel].it
	switch p.mode {
	case 'h':
		e.closePick()
		if it.run != nil {
			ev := *it.run
			e.handle(ev)
		} else if it.act != nil {
			it.act()
		}
	case 'r':
		e.closePick()
		if d := it.doc; d != nil {
			ins := d.snippet()
			code := e.inCode(e.cur)
			switch {
			case d.kind == 'H' && code:
				ins = strings.TrimPrefix(ins, "#")
			case d.kind != 'M' && d.kind != 'H' && d.kind != 'm' && d.kind != 's' && !code:
				ins = "#" + ins
			}
			e.insertSnippet(e.cur, ins)
		}
	case 'g':
		e.closePick()
		e.moveTo(e.clampPos(it.pos), false)
		e.want, e.follow = -1, true
		e.relayout()
		e.topL, e.topR = e.back(e.cur.L, e.rowIndex(e.cur), e.textRows()/3)
	default:
		switch {
		case it.create && it.dir:
			if err := os.MkdirAll(it.path, 0o755); err != nil {
				e.setMsg("%v", err)
				return
			}
			e.browse(filepath.Dir(it.path), filepath.Base(it.path)+"/")
		case it.dir:
			sel := ""
			if strings.HasPrefix(p.dir, it.path+"/") || (it.path == "/" && p.dir != "/") { // going up: land on where we came from
				rel, _ := filepath.Rel(it.path, p.dir)
				sel, _, _ = strings.Cut(rel, "/")
				sel += "/"
			}
			e.browse(it.path, sel)
		default:
			e.closePick()
			e.openPath(it.path)
		}
	}
}

func (e *Editor) pickUp() {
	if p := e.pick; p.mode == 'b' && p.dir != filepath.Dir(p.dir) {
		e.browse(filepath.Dir(p.dir), filepath.Base(p.dir)+"/")
	}
}

func (p *picker) setQuery(q []rune) { p.q, p.stale = q, true }

func (p *picker) move(d int) {
	if n := len(p.shown); n > 0 {
		p.sel = max(min(p.sel+d, n-1), 0)
	}
}

func (e *Editor) pickEvent(ev event) {
	p := e.pick
	switch ev.t {
	case 'p':
		p.setQuery(append(p.q, []rune(clean(strings.TrimSpace(ev.text)))...))
	case 'm':
		e.pickMouse(ev)
	case 'k':
		if p.stale { // keys that act on the list must see what the query selects
			p.refilter()
		}
		switch {
		case ev.name == "esc", ev.ctl && (ev.r == 'c' || ev.r == 'q' || ev.r == 'g' && p.mode == 'g'):
			e.closePick()
		case ev.name == "enter":
			e.pickAccept()
		case ev.name == "up", ev.ctl && ev.r == 'p':
			p.move(-1)
		case ev.name == "down", ev.ctl && ev.r == 'n':
			p.move(1)
		case ev.name == "pgup":
			p.move(-(e.H - 6))
		case ev.name == "pgdn":
			p.move(e.H - 6)
		case ev.name == "home" && len(p.q) == 0:
			p.sel = 0
		case ev.name == "end" && len(p.q) == 0:
			p.sel = max(len(p.shown)-1, 0)
		case ev.name == "tab", ev.ctl && ev.r == 'o':
			switch p.mode {
			case 'f':
				dir, sel := p.dir, ""
				if len(p.shown) > 0 {
					it := p.shown[p.sel].it
					dir, sel = filepath.Dir(it.path), filepath.Base(it.path)
				}
				e.browse(dir, sel)
			case 'b':
				e.finder(p.dir)
			}
		case ev.name == "left" && len(p.q) == 0:
			e.pickUp()
		case ev.name == "right" && len(p.shown) > 0 && p.shown[p.sel].it.dir:
			e.pickAccept()
		case ev.name == "bs":
			if ev.alt {
				p.setQuery(trimWord(p.q))
			} else if n := len(p.q); n > 0 {
				p.setQuery(p.q[:n-1])
			} else {
				e.pickUp()
			}
		case ev.ctl && ev.r == 'u':
			p.setQuery(nil)
		case ev.ctl && ev.r == 'w':
			p.setQuery(trimWord(p.q))
		case ev.ctl && ev.r == 'v':
			if c := e.clipGet(); c != "" {
				p.setQuery(append(p.q, []rune(clean(strings.TrimSpace(c)))...))
			}
		case ev.alt && ev.r == '.' && p.mode == 'b':
			p.hidden = !p.hidden
			e.browse(p.dir, "")
		case ev.name == "rune" && !ev.ctl && !ev.alt && ev.r == '>' && p.mode == 'f' && len(p.q) == 0:
			e.keysHelp() // ^P > : the command palette, reachable without F-keys or Alt
		case ev.name == "rune" && !ev.ctl && !ev.alt:
			p.setQuery(append(p.q, ev.r))
		}
	}
}

func trimWord(q []rune) []rune {
	n := len(q)
	for n > 0 && q[n-1] == ' ' {
		n--
	}
	for n > 0 && q[n-1] != ' ' && q[n-1] != '/' {
		n--
	}
	return q[:n]
}

func (e *Editor) pickMouse(ev event) {
	p := e.pick
	switch {
	case ev.b&64 != 0:
		if ev.b&3 == 0 {
			p.move(-3)
		} else if ev.b&3 == 1 {
			p.move(3)
		}
	case ev.b&3 == 0 && ev.b&32 == 0 && !ev.rel:
		i := p.top + ev.y - p.listTop
		if ev.y < p.listTop || i >= len(p.shown) {
			return
		}
		now := time.Now()
		double := i == p.sel && now.Sub(p.lastClk) < 400*time.Millisecond
		p.sel, p.lastClk = i, now
		if double {
			e.pickAccept()
		}
	}
}

// explain lays out a reference entry: what it is, how it is written, an example.
func (p *picker) explain(e *Editor, d *tyDoc, w int) {
	key := "doc:" + d.name + string(d.kind)
	if p.pvPath == key {
		return
	}
	p.pvPath, p.pvLines = key, nil
	add := func(s string, st uint8) {
		l := newLine([]rune(s))
		l.sty = make([]uint8, len(l.r))
		for i := range l.sty {
			l.sty[i] = st
		}
		p.pvLines = append(p.pvLines, l)
	}
	wrap := func(s string, st uint8) {
		r := []rune(s)
		br := append(wrapLine(r, max(w, 20)), len(r))
		for i := 0; i+1 < len(br); i++ {
			add(strings.TrimSpace(string(r[br[i]:br[i+1]])), st)
		}
	}
	title := map[byte]string{'M': "markup", 'H': "how to", 'c': "function", 'f': "function", 'k': "keyword", 'm': "maths function", 's': "symbol",
		'T': "type", 'K': "constant", 'e': "emoji", '.': "method", 'v': "value"}[d.kind]
	if d.ext != 0 && e.lang == 'm' && e.mdX&d.ext == 0 {
		title += " — an extension that is off: M-m switches it on"
	}
	add(title, sComment)
	wrap(d.sig, sHead2)
	add("", sText)
	wrap(d.doc, sText)
	if n := 0; e.lang != 'm' && (d.kind == 'T' || d.kind == 'f' || d.kind == 'c') { // what a value of the type can do
		for _, m := range methods {
			if m.recv != d.name {
				continue
			}
			if n++; n == 1 {
				add("", sText)
				add("methods and fields", sComment)
			}
			wrap("."+m.sig+"  "+m.doc, sField)
		}
	}
	if d.ex != "" {
		add("", sText)
		add("example", sComment)
		state := "^"
		if d.kind == 'm' || d.kind == 's' {
			state = "$"
		}
		exLines := strings.Split(d.ex, "\n")
		lex := lexerFor(map[bool]string{true: "x.md", false: "x.typ"}[e.lang == 'm'], "", e)
		for i, ln := range exLines {
			l := newLine([]rune(ln))
			next := ""
			if i+1 < len(exLines) {
				next = exLines[i+1]
			}
			if state == "$" {
				state = lexLine(l, state, e.wiki)
			} else {
				state = lex(l, state, next)
			}
			p.pvLines = append(p.pvLines, l)
		}
	}
	// the other ways to write the same thing
	var rel []string
	for _, o := range e.refDocs() {
		if o != d && o.kind != d.kind && (o.name == d.name || strings.Contains(o.doc, d.name) && (d.kind == 'M' || o.kind == 'M') ||
			d.kind == 'M' && strings.Contains(d.doc, "#"+o.name+"[")) {
			rel = append(rel, o.sig)
		}
	}
	if len(rel) > 0 {
		add("", sText)
		add("see also", sComment)
		for _, r := range rel[:min(len(rel), 4)] {
			wrap(r, sFunc)
		}
	}
	add("", sText)
	add("↵ inserts it at the cursor", sComment)
}

// preview loads the first rows of the selected file (or folder) once per selection.
func (p *picker) preview(e *Editor, it *pickItem, h int) {
	if it.path == p.pvPath {
		return
	}
	p.pvPath, p.pvLines = it.path, nil
	plain := func(s string) {
		l := newLine([]rune(s))
		l.sty = make([]uint8, len(l.r))
		p.pvLines = append(p.pvLines, l)
	}
	st, err := os.Stat(it.path)
	switch {
	case err != nil:
	case st.IsDir():
		ents, _ := os.ReadDir(it.path)
		for _, d := range ents[:min(len(ents), h)] {
			plain(d.Name())
		}
	default:
		data := readHead(it.path, 32<<10)
		tail := len(data) // a rune may be cut in half at the end of what we read
		if tail == 32<<10 {
			tail -= 3
		}
		if bytes.IndexByte(data, 0) >= 0 || !utf8.Valid(data[:tail]) {
			plain("(binary)")
			return
		}
		lines := strings.Split(strings.ReplaceAll(string(data), "\r\n", "\n"), "\n")
		lex := lexerFor(it.path, lines[0], e)
		state := "^"
		for i, ln := range lines[:min(len(lines), h)] {
			l := newLine([]rune(ln))
			next := ""
			if i+1 < len(lines) {
				next = lines[i+1]
			}
			state = lex(l, state, next)
			p.pvLines = append(p.pvLines, l)
		}
	}
}

func (e *Editor) renderPicker() {
	p := e.pick
	if p.stale {
		p.refilter()
	}
	th := e.th
	pal := th.p
	bgSeq := th.plain(pal.fg, false)
	frame := make([]string, e.H)
	const margin = 2
	inner := max(e.W-2*margin, 10)
	pad := strings.Repeat(" ", margin)
	row := func(y int, body string, w int) { // left-aligned, filled to the edge
		frame[y] = bgSeq + pad + body + bgSeq + strings.Repeat(" ", max(e.W-margin-w, 0))
	}

	// header
	count := fmt.Sprintf("%d", len(p.shown))
	if p.scanning || len(p.items) != len(p.shown) {
		count = fmt.Sprintf("%d/%d", len(p.shown), len(p.items))
	}
	if p.scanning {
		count = "… " + count
	}
	title := clean(p.title)
	if p.mode == 'f' {
		title = "Files  " + clean(filepath.Base(p.dir))
	}
	title = fitTail(title, max(inner-strWidth(count)-2, 0))
	gap := max(inner-strWidth(title)-strWidth(count), 0)
	row(0, th.plain(th.ui, true)+title+bgSeq+strings.Repeat(" ", gap)+th.plain(th.dim, false)+count, inner)

	// query
	query := fitTail(clean(string(p.q)), inner-3)
	row(1, th.plain(pal.blu, true)+"› "+th.plain(pal.fg, false)+query, 2+strWidth(query))
	curX, curY := margin+2+strWidth(query), 1
	frame[2] = bgSeq + strings.Repeat(" ", e.W)

	// list + preview
	const top = 3
	p.listTop = top
	h := max(e.H-top-1, 1)
	p.sel = max(min(p.sel, len(p.shown)-1), 0)
	p.top = max(min(p.top, p.sel), p.sel-h+1, 0)
	listW := inner
	showPv := (p.mode == 'f' || p.mode == 'b' || p.mode == 'r') && e.W >= 100
	var hintDoc *tyDoc // the reference shows the selected entry's documentation
	if p.mode == 'r' && len(p.shown) > 0 {
		hintDoc = p.shown[p.sel].it.doc
	}
	if showPv {
		listW = inner * 2 / 5
		if len(p.shown) > 0 && p.mode == 'r' {
			p.explain(e, p.shown[p.sel].it.doc, inner-listW-3)
		} else if len(p.shown) > 0 {
			p.preview(e, p.shown[p.sel].it, h)
		} else {
			p.pvPath, p.pvLines = "", nil
		}
	}
	toks := fzTokens(p.q)
	var sb strings.Builder
	for y := 0; y < h; y++ {
		sb.Reset()
		sb.WriteString(bgSeq + pad)
		i := p.top + y
		w := 0
		if i < len(p.shown) {
			w = e.pickRow(&sb, p.shown[i].it, toks, i == p.sel, listW)
		} else if i == 0 {
			msg := "no matches"
			if p.scanning {
				msg = "scanning…"
			} else if len(p.items) == 0 && p.title == "Problems" {
				msg = "no problems"
			} else if len(p.items) == 0 && p.mode == 'g' {
				msg = "no headings — type a line number"
			} else if len(p.items) == 0 {
				msg = "nothing here"
			}
			msg = fitHead(msg, listW)
			sb.WriteString(th.plain(th.dim, false) + msg)
			w = strWidth(msg)
		}
		sb.WriteString(bgSeq)
		if showPv {
			sb.WriteString(strings.Repeat(" ", max(listW-w, 0)+1))
			sb.WriteString(th.plain(mix(pal.fg, pal.bg, .8), false) + "│ ")
			w = listW + 3
			if y < len(p.pvLines) {
				w += e.previewRow(&sb, p.pvLines[y], inner-w)
			}
			sb.WriteString(bgSeq)
		}
		sb.WriteString(strings.Repeat(" ", max(e.W-margin-w, 0)))
		frame[top+y] = sb.String()
	}

	// hints
	hints := map[byte]string{
		'f': "↵ open   ⇥ browse here   ⎋ close",
		'b': "↵ open   ← up   ⇥ fuzzy-find here   M-. hidden   a new name creates it, ~/ or ../ jumps   ⎋ close",
		'g': "↵ jump   type to filter headings, or a line number   ⎋ close",
		'h': "type to filter   ↵ run   ⎋ close   (on macOS, set Option as Meta for M- keys)",
		'r': "↵ insert at the cursor   type to filter   ⎋ close",
	}[p.mode]
	if m := e.msg; m != "" && time.Since(e.msgAt) < 4*time.Second {
		hints = m
	}
	if hintDoc != nil {
		h := fitHead(hintDoc.sig, inner)
		d := fitHead("  "+hintDoc.doc, inner-strWidth(h))
		row(e.H-1, th.plain(th.p.blu, false)+h+th.plain(th.p.fg, false)+d, strWidth(h)+strWidth(d))
	} else {
		hints = fitHead(clean(hints), inner)
		row(e.H-1, th.plain(th.dim, false)+hints, strWidth(hints))
	}
	e.flush(frame, min(curX, e.W-1), curY)
}

// pickRow writes one list row and returns its width in cells.
func (e *Editor) pickRow(sb *strings.Builder, it *pickItem, toks []fzToken, selected bool, w int) int {
	th := e.th
	bg := th.p.bg
	if selected {
		bg = th.p.sel
	}
	base := th.p.fg
	switch {
	case it.dir:
		base = th.p.blu
	case it.virtual:
		base = th.p.grn
	case it.path != "" && filepath.Ext(it.path) != ".typ" && !mdFileExts[filepath.Ext(it.path)]:
		base = th.ui
	}
	hl := make([]bool, len(it.text))
	if !it.virtual {
		for _, t := range toks {
			fuzzy(t, it, hl)
		}
	}
	start, width := 0, 2+strWidth(it.pfx)
	for _, r := range it.text {
		width += cellW(r, 0)
	}
	if width > w && it.path != "" {
		for n := width; start < len(it.text) && n > w-1; start++ {
			n -= cellW(it.text[start], 0)
		}
	}
	mark := "  "
	if selected {
		mark = "› "
	}
	sb.WriteString(paint(th.p.blu, bg, true) + mark)
	x := 2
	if it.pfx != "" {
		sb.WriteString(paint(th.dim, bg, false) + it.pfx)
		x += strWidth(it.pfx)
	}
	if start > 0 {
		sb.WriteString(paint(th.dim, bg, false) + "…")
		x++
	}
	last, end := -1, len(it.text)
	if it.cut > 0 {
		end = it.cut
	}
	for i := start; i < end; i++ {
		r := it.text[i]
		cw := cellW(r, 0)
		if x+cw > w || x+cw == w && i < end-1 { // leave room to show it goes on
			if x < w {
				sb.WriteString(paint(th.dim, bg, false) + "…")
				x++
			}
			break
		}
		state := 0
		if hl[i] {
			state = 1
		} else if i < it.base {
			state = 2 // folders fade so the eye lands on file names
		}
		if state != last {
			switch state {
			case 0:
				sb.WriteString(paint(base, bg, false))
			case 1:
				sb.WriteString(paint(th.p.org, bg, true))
			case 2:
				sb.WriteString(paint(th.dim, bg, false))
			}
			last = state
		}
		switch {
		case r == '\t':
			sb.WriteString(strings.Repeat(" ", cw))
		case isCtl(r):
			sb.WriteRune('·')
		default:
			sb.WriteRune(r)
		}
		x += cw
	}
	if it.note != "" && x+3 < w {
		note := fitHead("  "+it.note, w-x)
		sb.WriteString(paint(th.dim, bg, false) + note)
		x += strWidth(note)
	}
	if selected && x < w {
		sb.WriteString(paint(th.p.fg, bg, false) + strings.Repeat(" ", w-x))
		x = w
	}
	return x
}

// previewRow writes as much of a line as fits and returns the cells used.
func (e *Editor) previewRow(sb *strings.Builder, l *Line, w int) int {
	th := e.th
	x, last := 0, -1
	for i, r := range l.r {
		cw := cellW(r, x)
		if x+cw > w {
			break
		}
		if s := int(l.sty[i]); s != last {
			sb.WriteString(th.sgr(l.sty[i], 0))
			last = s
		}
		switch {
		case r == '\t':
			sb.WriteString(strings.Repeat(" ", cw))
		case isCtl(r):
			sb.WriteRune('·')
		default:
			sb.WriteRune(r)
		}
		x += cw
	}
	return x
}
