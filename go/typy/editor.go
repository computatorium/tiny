package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unicode/utf8"
)

type Pos struct{ L, C int }

func (a Pos) less(b Pos) bool { return a.L < b.L || (a.L == b.L && a.C < b.C) }

type edOp struct {
	at, delEnd, end Pos
	del, ins        string
}
type group struct {
	id     int
	ops    []edOp
	before Pos
}

type diag struct {
	L, C0, C1 int
	msg       string
	warn      bool
	kind      byte            // 0 typst, 's' spelling, 'g' grammar
	raw       json.RawMessage // the LSP diagnostic, to ask for its fixes
	fixes     []fixAct
	asked     bool
}

type fixAct struct {
	title, text string // a replacement when cmd is ""
	cmd         string
	args        json.RawMessage
}

type rowInfo struct{ L, k, x0 int }

type prompt struct {
	label    string
	text     []rune
	onChange func(string)
	onEnter  func(string)
	onCancel func()
	onNext   func(fwd bool)
	info     string // shown at the right of the footer
	keys     string // when set, the prompt takes one key from this set
	choice   func(r rune)
	at       int // cursor in text; -1 (or past the end) means at the end
}

type Editor struct {
	lines  []*Line
	cur    Pos
	anchor Pos
	hasSel bool
	want   int
	topL   int
	topR   int
	W, H   int
	colW   int
	left   int
	gutter int

	path     string
	dirty    bool
	version  int
	valid    int    // lines before this have a current state
	lexEp    uint32 // bumped when styles depend on something new: see relex
	states   []string
	crlf     bool
	mtime    stamp // the file as we last read or wrote it
	ro       bool  // the file is not writable by its owner: saving asks first
	warned   bool  // already told the user the file changed underneath them
	wiki     *wikiIndex
	root     string
	th       *theme
	themeIdx int
	width    int
	focus    bool
	numbers  bool
	help     bool
	follow   bool

	undo, redo []group
	gid        int
	savedID    int
	lastEdit   time.Time
	lastKind   byte
	brk        bool
	clip       string
	msg        string
	msgAt      time.Time
	prompt     *prompt
	search     string
	diags      []diag
	diagOK     bool
	checking   bool
	rows       []rowInfo
	prev       []string
	prevCursor string
	dragging   bool
	lastClick  time.Time
	clicks     int
	clickPos   Pos
	quitArmed  bool
	history    []histEntry
	recent     []recentEntry
	typst      string
	checkTimer *time.Timer
	checkTick  chan struct{}
	checkRes   chan checkResult
	checkStop  context.CancelFunc
	wikiRes    chan *wikiIndex
	pick       *picker
	prose      []diag // spelling and grammar, from harper
	proseOn    bool
	proseSkip  map[string]bool // typy's own prose findings ignored, by skipKey
	dialect    string
	harp       *harper
	harpCh     chan lspMsg
	proseTimer *time.Timer
	proseTick  chan struct{}
	fix        *fixMenu
	comp       *completion
	locDocs    []*tyDoc
	locVer     int
	syms       *symTab // the document's own names, for highlighting
	symVer     int
	ov, ovLast []overlay
	pickCh     chan pickBatch
	scanID     int
	quit       bool

	hinted     bool     // the macOS Option-as-Meta hint was shown
	fonts      []string // from typst fonts, for font: completion
	fontsAsked bool
	fontRes    chan []string
	autosave   bool        // write the file shortly after every change
	touched    bool        // the user changed this buffer (a seeded note is not yet worth a file)
	saveTimer  *time.Timer // fires saveTick once typing pauses
	saveTick   chan struct{}
	saveRes    chan saveResult
	saving     bool      // an autosave is being written in the background
	dirtyAt    time.Time // when the oldest unsaved change was made
	autoErr    string    // last autosave failure, reported once
	countQ     string    // findAgain's cached match count
	countVer   int
	countN     int
	reloadID   int // the undo step that took in an outside change; undoing it is never autosaved
	refs       *refIndex

	lang   byte     // t Typst, m Markdown, c anything else
	code   *langDef // the language of anything else, or nil for plain text
	vault  string   // Markdown: the folder its [[wikilinks]] are looked up in
	mdSpec string   // Markdown: the flavour asked for, as in the config: "gfm +wikilinks"
	mdX    mdExt    // and the extensions that makes for this file
	mdName string   // and its name
	mdc    *mdCtx
	mdcVer int
	mdGen  uint32

	view     int              // vEdit, vSplit or vRead
	edW      int              // the width of the pane the source is in
	pvL, pvK int              // reading: the block at the top, and the row of it
	pvCur    Pos              // reading: where the cursor was when the view last followed it
	pvScreen []pvRow          // the rows of the view on screen,
	pvX      int              // the column they start at,
	pvLinks  []string         // and where their links lead
	pvTabs   map[int]*pvTable // the tables measured for this frame
	imgs     map[string]*pvImage
	imgRes   chan *pvImage
	imgNow   []imgPlace // the images of the frame being drawn,
	imgPrev  []imgPlace // and of the one on screen
	imgSeq   int

	vim      bool // vim keys, in front of the usual ones
	vi       vimState
	shape    string // the cursor shape the terminal was last told
	helpBack int    // the view to go back to after the manual, or -1
	subPat   string // the last :s
	subRep   string
	subFlags string
}

type histEntry struct {
	path string
	cur  Pos
}

func newEditor() *Editor {
	e := &Editor{width: 76, help: true, follow: true, want: -1, checkTick: make(chan struct{}, 1), checkRes: make(chan checkResult, 1),
		wikiRes: make(chan *wikiIndex, 1), pickCh: make(chan pickBatch, 4), proseOn: true,
		harpCh: make(chan lspMsg, 64), proseTick: make(chan struct{}, 1), saveTick: make(chan struct{}, 1), saveRes: make(chan saveResult, 1), fontRes: make(chan []string, 1), autosave: true}
	e.lines = []*Line{newLine(nil)}
	e.lang, e.imgRes, e.helpBack = 't', make(chan *pvImage, 16), -1
	e.vi = vimState{mode: 'n', marks: map[rune]Pos{}, macros: map[rune][]event{}}
	e.typst, _ = exec.LookPath("typst")
	return e
}

func (e *Editor) setMsg(f string, a ...any) {
	e.msg = fmt.Sprintf(f, a...)
	e.msgAt = time.Now()
}

func (e *Editor) setTheme(i int) {
	n := len(palettes)
	e.themeIdx = ((i % n) + n) % n
	e.th = buildTheme(palettes[e.themeIdx])
	e.prev = nil
}

func (e *Editor) load(path string) error {
	data, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	if bytes.IndexByte(data, 0) >= 0 || !utf8.Valid(data) {
		return fmt.Errorf("%s is not a text file", filepath.Base(path)) // saving it back would corrupt it
	}
	if e.helpBack >= 0 { // leaving the manual: back to the view it was opened from
		e.view, e.helpBack = e.helpBack, -1
	}
	e.vi.mode, e.vi.keys = 'n', nil
	parts := splitText(data)
	e.crlf = len(parts) > 1 && bytes.Count(data, []byte("\r\n")) == len(parts)-1 // mixed endings save as LF
	e.lines = make([]*Line, len(parts))
	for i, p := range parts {
		e.lines[i] = newLine([]rune(p))
	}
	e.cur, e.hasSel, e.topL, e.topR, e.want, e.follow, e.search = Pos{}, false, 0, 0, -1, true, ""
	e.undo, e.redo, e.dirty, e.savedID, e.valid, e.states, e.diags, e.diagOK = nil, nil, false, 0, 0, nil, nil, false
	e.version++ // a check still running belongs to the previous file
	e.prose, e.fix, e.comp, e.touched, e.autoErr, e.dragging, e.reloadID = nil, nil, nil, false, "", false, 0
	if e.saveTimer != nil {
		e.saveTimer.Stop()
	}
	defer e.proseOpen()
	e.path, _ = filepath.Abs(path)
	e.mtime, e.warned = modTime(e.path), false
	e.ro = false
	if st, err := os.Stat(e.path); err == nil {
		e.ro = st.Mode().Perm()&0o200 == 0
	}
	root := findRoot(filepath.Dir(e.path))
	if root == "" {
		e.wiki = nil
	} else if root != e.root || e.wiki == nil {
		e.wiki = scanWiki(root)
	}
	e.root = root
	e.setLang()
	if os.IsNotExist(err) {
		e.seed()
	}
	if st, err := os.Stat(e.path + rescueExt); err == nil && st.ModTime().After(e.mtime.t) {
		e.setMsg("rescued copy exists: %s", filepath.Base(e.path)+rescueExt)
	}
	e.scheduleCheck()
	return nil
}

// Size and inode distinguish replacements with the same modification time.
type stamp struct {
	t    time.Time
	size int64
	ino  uint64
}

func (a stamp) IsZero() bool       { return a.t.IsZero() }
func (a stamp) Equal(b stamp) bool { return a.t.Equal(b.t) && a.size == b.size && a.ino == b.ino }

func stampOf(st os.FileInfo) stamp {
	s := stamp{t: st.ModTime(), size: st.Size()}
	if sys, ok := st.Sys().(*syscall.Stat_t); ok {
		s.ino = uint64(sys.Ino)
	}
	return s
}

// splitText splits file contents into lines, CRLF or LF.
func splitText(data []byte) []string {
	return strings.Split(strings.ReplaceAll(string(data), "\r\n", "\n"), "\n")
}

func modTime(p string) stamp {
	if st, err := os.Stat(p); err == nil {
		return stampOf(st)
	}
	return stamp{}
}

// watch reloads a clean buffer whose file changed on disk, and warns a dirty one.
func (e *Editor) watch() {
	if e.path == "" || e.mtime.IsZero() || e.saving {
		return
	}
	m := modTime(e.path)
	if st, err := os.Stat(e.path); err == nil { // chmod -w / +w after opening
		e.ro = st.Mode().Perm()&0o200 == 0
	}
	if m.Equal(e.mtime) {
		return
	}
	if m.IsZero() {
		if !e.warned {
			e.warned = true
			e.setMsg("%s was moved or deleted — ^S writes it back", filepath.Base(e.path))
		}
		return
	}
	if e.dirty {
		if !e.warned {
			e.warned = true
			e.setMsg("%s changed on disk — ^S to choose", filepath.Base(e.path))
		}
		return
	}
	if e.prompt != nil || e.comp != nil || e.fix != nil || e.pick != nil || e.dragging {
		return // they hold positions in the text; reload once they are done
	}
	if e.reload() {
		e.setMsg("reloaded %s  (^Z undoes)", filepath.Base(e.path))
	}
}

func (e *Editor) reload() bool {
	st := modTime(e.path)
	data, err := os.ReadFile(e.path)
	if err != nil || bytes.IndexByte(data, 0) >= 0 || !utf8.Valid(data) || !modTime(e.path).Equal(st) {
		return false // unreadable, or still being written: the next tick tries again
	}
	parts := splitText(data)
	crlf := len(parts) > 1 && bytes.Count(data, []byte("\r\n")) == len(parts)-1
	e.mtime, e.warned = st, false
	if strings.Join(parts, "\n") == string(e.join(false)) {
		e.crlf = crlf
		return false // only touched
	}
	cur, L, R := e.cur, e.topL, e.topR
	last := len(e.lines) - 1
	e.brk = true
	e.edit(Pos{}, Pos{last, e.lineLen(last)}, strings.Join(parts, "\n"), 'x')
	e.brk, e.crlf, e.hasSel = true, crlf, false
	e.savedID, e.dirty, e.dirtyAt = e.topGroup(), false, time.Time{}
	e.reloadID = e.topGroup()
	if e.saveTimer != nil {
		e.saveTimer.Stop()
	}
	e.cur = e.clampPos(cur)
	e.topL, e.topR = min(L, len(e.lines)-1), R
	return true
}

func (e *Editor) clampPos(p Pos) Pos {
	p.L = max(min(p.L, len(e.lines)-1), 0)
	p.C = max(min(p.C, e.lineLen(p.L)), 0)
	return p
}

// seed gives a brand-new note under content/ its front matter.
func (e *Editor) seed() {
	if e.root == "" || !strings.HasSuffix(e.path, ".typ") {
		return
	}
	if rel, err := filepath.Rel(filepath.Join(e.root, "content"), e.path); err != nil || strings.HasPrefix(rel, "..") {
		return
	}
	name := strings.TrimSuffix(filepath.Base(e.path), ".typ")
	title := strings.ReplaceAll(strings.ReplaceAll(name, "-", " "), "_", " ")
	if title != "" {
		title = strings.ToUpper(title[:1]) + title[1:]
	}
	txt := fmt.Sprintf("+++\ntitle = %q\ndate = %s\n+++\n\n", title, time.Now().Format("2006-01-02T15:04:05-07:00"))
	e.apply(Pos{}, Pos{}, txt)
	e.cur = Pos{len(e.lines) - 1, 0}
	e.dirty, e.savedID = true, -1
}

func (e *Editor) bytes() []byte { return e.join(e.crlf) }

func (e *Editor) join(crlf bool) []byte {
	nl := []byte("\n")
	if crlf {
		nl = []byte("\r\n")
	}
	n := 0
	for _, l := range e.lines {
		n += len(l.r) + len(nl)
		for _, r := range l.r {
			if r >= utf8.RuneSelf {
				n += utf8.RuneLen(r) - 1
			}
		}
	}
	b := make([]byte, 0, n)
	for i, l := range e.lines {
		if i > 0 {
			b = append(b, nl...)
		}
		for _, r := range l.r {
			if r < utf8.RuneSelf {
				b = append(b, byte(r))
			} else {
				b = utf8.AppendRune(b, r)
			}
		}
	}
	return b
}

func (e *Editor) save() bool {
	e.awaitSave()
	if e.ro && e.path != "" {
		e.prompt = &prompt{label: filepath.Base(e.path) + " is read-only — o overwrite anyway · esc cancel", keys: "o", choice: func(rune) {
			e.ro = false
			e.save()
		}}
		return false
	}
	if e.path == "" {
		e.askSaveAs()
		return false
	}
	if m := modTime(e.path); !m.IsZero() && !e.mtime.IsZero() && !m.Equal(e.mtime) {
		e.prompt = &prompt{label: filepath.Base(e.path) + " changed on disk — o overwrite · r reload · esc cancel", keys: "or", choice: func(r rune) {
			if r == 'o' {
				e.write()
			} else if e.dirty = false; !e.reload() { // your edits stay one ^Z away
				e.setMsg("reloaded %s (unchanged)", filepath.Base(e.path))
			} else {
				e.setMsg("reloaded %s  (^Z brings your version back; ^S writes it)", filepath.Base(e.path))
			}
		}}
		return false
	}
	return e.write()
}

// write replaces the file atomically and durably, through any symlink.
func (e *Editor) write() bool { return e.writeFile(false) }

type saveJob struct {
	path, target string
	data         []byte
	mode         os.FileMode
	full         bool // F_FULLFSYNC on macOS: through the drive cache, for explicit saves
	gid, ver     int
	inPlace      bool // hard-linked: rewrite the file itself so every link sees it
	uid, ogid    int
}

type saveResult struct {
	job   *saveJob
	err   error
	mtime stamp
}

func (e *Editor) saveJobFor(full bool) *saveJob {
	target := e.path
	if t, err := filepath.EvalSymlinks(target); err == nil {
		target = t
	}
	mode := os.FileMode(0o644)
	j := &saveJob{path: e.path, target: target, mode: mode, full: full, uid: -1, ogid: -1}
	if st, err := os.Stat(target); err == nil {
		j.mode = st.Mode().Perm()
		if sys, ok := st.Sys().(*syscall.Stat_t); ok {
			j.inPlace = sys.Nlink > 1
			j.uid, j.ogid = int(sys.Uid), int(sys.Gid)
		}
	}
	e.brk = true // what is typed next is a new undo step, so savedID stays exact
	j.data, j.gid, j.ver = e.bytes(), e.topGroup(), e.version
	return j
}

// The save worker writes its snapshot independently of the editor.
func (j *saveJob) run() saveResult {
	dir := filepath.Dir(j.target)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return saveResult{job: j, err: err}
	}
	sync := func(f *os.File) error {
		if j.full {
			return f.Sync()
		}
		return syscall.Fsync(int(f.Fd()))
	}
	if j.inPlace { // hard-linked: a renamed file would split the links, so rewrite in place,
		// with a synced copy beside it until that is done, so a crash or full disk loses nothing
		bak, err := os.CreateTemp(dir, "."+filepath.Base(j.target)+".*.typy-tmp")
		if err != nil {
			return saveResult{job: j, err: err}
		}
		_, err = bak.Write(j.data)
		if err == nil {
			err = sync(bak)
		}
		bak.Close()
		if err != nil {
			os.Remove(bak.Name())
			return saveResult{job: j, err: err}
		}
		f, err := os.OpenFile(j.target, os.O_WRONLY|os.O_TRUNC, 0)
		if err != nil {
			os.Remove(bak.Name())
			return saveResult{job: j, err: err}
		}
		_, err = f.Write(j.data)
		if err == nil {
			err = sync(f)
		}
		if err == nil {
			defer os.Remove(bak.Name())
		} else {
			err = fmt.Errorf("%w (your text is safe in %s)", err, bak.Name())
		}
		var st stamp
		if fi, serr := f.Stat(); serr == nil {
			st = stampOf(fi)
		}
		if cerr := f.Close(); err == nil {
			err = cerr
		}
		return saveResult{job: j, err: err, mtime: st}
	}
	f, err := os.CreateTemp(dir, "."+filepath.Base(j.target)+".*.typy-tmp")
	if err != nil {
		return saveResult{job: j, err: err}
	}
	tmp := f.Name()
	err = f.Chmod(j.mode)
	if j.uid >= 0 && j.uid != os.Getuid() {
		f.Chown(j.uid, j.ogid) // best effort: keep someone else's file theirs
	}
	if err == nil {
		_, err = f.Write(j.data)
	}
	if err == nil {
		err = sync(f)
	}
	var st stamp                           // the temp file's identity is the target's after the rename,
	if fi, serr := f.Stat(); serr == nil { // with no window for another writer
		st = stampOf(fi)
	}
	if cerr := f.Close(); err == nil {
		err = cerr
	}
	if err == nil {
		err = os.Rename(tmp, j.target)
	}
	if err != nil {
		os.Remove(tmp)
		return saveResult{job: j, err: err}
	}
	if d, err := os.Open(dir); err == nil { // make the rename itself durable
		d.Sync()
		d.Close()
	}
	if j.target != j.path { // through a symlink: stat the link's view
		st = modTime(j.path)
	}
	return saveResult{job: j, mtime: st}
}

// awaitSave finishes an autosave in flight, so writes never land out of order.
func (e *Editor) awaitSave() {
	if e.saving {
		e.finishSave(<-e.saveRes, true)
	}
}

// writeFile saves synchronously; quiet (autosave) keeps the footer still.
func (e *Editor) writeFile(quiet bool) bool {
	e.awaitSave()
	return e.finishSave(e.saveJobFor(!quiet).run(), quiet)
}

func (e *Editor) finishSave(r saveResult, quiet bool) bool {
	e.saving = false
	j := r.job
	if j.path != e.path {
		return r.err == nil // another file was opened meanwhile; this one is done
	}
	if r.err != nil {
		if msg := fmt.Sprintf("save failed: %v", r.err); !quiet || msg != e.autoErr {
			e.setMsg("%s", msg)
			if quiet {
				e.autoErr = msg
			}
		}
		return false
	}
	isNew := e.mtime.IsZero()
	e.savedID, e.autoErr = j.gid, ""
	e.dirty = e.topGroup() != e.savedID
	e.mtime, e.warned = r.mtime, false
	if !e.dirty {
		e.dirtyAt = time.Time{}
		if e.saveTimer != nil {
			e.saveTimer.Stop()
		}
	} else {
		e.scheduleSave() // typed while it was being written
	}
	if !quiet {
		e.setMsg("saved %s", filepath.Base(e.path))
		e.reloadID = 0 // the user chose this version
	}
	if root := e.root; root != "" && (!quiet || isNew) {
		go func() { e.wikiRes <- scanWiki(root) }()
	}
	if !quiet {
		e.scheduleCheck()
	}
	return true
}

const (
	autoIdle = 700 * time.Millisecond
	autoMax  = 4 * time.Second
)

func (e *Editor) scheduleSave() {
	if !e.autosave || !e.dirty || e.path == "" {
		return
	}
	if e.dirtyAt.IsZero() {
		e.dirtyAt = time.Now()
	}
	d := min(autoIdle, max(autoMax-time.Since(e.dirtyAt), 0))
	if e.saveTimer != nil {
		e.saveTimer.Stop()
	}
	e.saveTimer = time.AfterFunc(d, func() {
		select {
		case e.saveTick <- struct{}{}:
		default:
		}
	})
}

func (e *Editor) autoSave() bool {
	e.awaitSave()
	if !e.canAutoSave() {
		return !e.dirty
	}
	return e.writeFile(true)
}

func (e *Editor) canAutoSave() bool {
	if !e.dirty || !e.autosave || !e.touched || e.path == "" || e.ro {
		return false
	}
	if e.reloadID != 0 && !slices.ContainsFunc(e.undo, func(g group) bool { return g.id == e.reloadID }) {
		if !e.warned {
			e.warned = true
			e.setMsg("undid a change made outside typy — ^S writes this version back, ^Y redoes it")
		}
		return false // undoing someone else's change must be a decision, not a side effect
	}
	return modTime(e.path).Equal(e.mtime) // changed (or vanished) on disk: the user decides, via ^S
}

// Only the editor loop applies a completed background save.
func (e *Editor) autoSaveBg() {
	if e.saving || !e.canAutoSave() {
		return
	}
	j := e.saveJobFor(false)
	e.saving = true
	go func() { e.saveRes <- j.run() }()
}

func (e *Editor) topGroup() int {
	if len(e.undo) == 0 {
		return 0
	}
	return e.undo[len(e.undo)-1].id
}

func (e *Editor) text(a, z Pos) string {
	if a.L == z.L {
		return string(e.lines[a.L].r[a.C:z.C])
	}
	var b strings.Builder
	b.WriteString(string(e.lines[a.L].r[a.C:]))
	for l := a.L + 1; l < z.L; l++ {
		b.WriteByte('\n')
		b.WriteString(string(e.lines[l].r))
	}
	b.WriteByte('\n')
	b.WriteString(string(e.lines[z.L].r[:z.C]))
	return b.String()
}

// apply replaces [a,z) with s without recording undo; returns the end of s.
func (e *Editor) apply(a, z Pos, s string) Pos {
	e.version++
	e.diagOK = false
	e.valid = min(e.valid, a.L)
	if e.lang == 'm' && a.L > 0 { // the line above may be a heading or a table's header by what is under it
		e.lines[a.L-1].lexEp, e.valid = 0, min(e.valid, a.L-1)
	}
	d := strings.Count(s, "\n") - (z.L - a.L)
	for i := range e.diags {
		if e.diags[i].L > z.L {
			e.diags[i].L += d
		}
	}
	// prose findings on the edited lines are about words that may be gone
	e.prose = slices.DeleteFunc(e.prose, func(g diag) bool { return g.L >= a.L && g.L <= z.L })
	for i := range e.prose {
		if e.prose[i].L > z.L {
			e.prose[i].L += d
		}
	}
	if a.L == z.L && !strings.Contains(s, "\n") {
		l := e.lines[a.L]
		pr := []rune(s)
		l.r = slices.Replace(l.r, a.C, z.C, pr...)
		l.wrap, l.wc, l.defOK, l.defSty, l.lexEp, l.refs = nil, -1, false, false, 0, nil
		return Pos{a.L, a.C + len(pr)}
	}
	parts := strings.Split(s, "\n")
	head := slices.Clone(e.lines[a.L].r[:a.C])
	tail := slices.Clone(e.lines[z.L].r[z.C:])
	nl := make([]*Line, len(parts))
	for i, p := range parts {
		r := []rune(p)
		if i == 0 {
			r = append(head, r...)
		}
		if i == len(parts)-1 {
			r = append(r, tail...)
		}
		nl[i] = newLine(r)
	}
	last := parts[len(parts)-1]
	e.lines = slices.Replace(e.lines, a.L, z.L+1, nl...)
	if len(parts) == 1 {
		return Pos{a.L, a.C + utf8.RuneCountInString(last)}
	}
	return Pos{a.L + len(parts) - 1, utf8.RuneCountInString(last)}
}

func (e *Editor) edit(a, z Pos, s string, kind byte) Pos {
	old := e.text(a, z)
	end := e.apply(a, z, s)
	op := edOp{at: a, delEnd: z, end: end, del: old, ins: s}
	now := time.Now()
	if kind != 'g' && (len(e.undo) == 0 || e.brk || kind == 'x' || kind != e.lastKind || now.Sub(e.lastEdit) > 900*time.Millisecond) {
		e.gid++
		e.undo = append(e.undo, group{id: e.gid, before: e.cur})
	}
	g := &e.undo[len(e.undo)-1]
	g.ops = append(g.ops, op)
	e.lastEdit, e.lastKind, e.brk = now, kind, false
	e.redo = e.redo[:0]
	e.dirty, e.touched = true, true
	e.scheduleCheck()
	e.scheduleSave()
	return end
}

func (e *Editor) undoOnce() {
	if len(e.undo) == 0 {
		e.setMsg("nothing to undo")
		return
	}
	g := e.undo[len(e.undo)-1]
	e.undo = e.undo[:len(e.undo)-1]
	for i := len(g.ops) - 1; i >= 0; i-- {
		o := g.ops[i]
		e.apply(o.at, o.end, o.del)
	}
	e.redo = append(e.redo, g)
	e.cur, e.hasSel, e.brk, e.want = g.before, false, true, -1
	e.dirty = e.topGroup() != e.savedID
	e.scheduleCheck()
	e.scheduleSave()
}

func (e *Editor) redoOnce() {
	if len(e.redo) == 0 {
		e.setMsg("nothing to redo")
		return
	}
	g := e.redo[len(e.redo)-1]
	e.redo = e.redo[:len(e.redo)-1]
	var end Pos
	for _, o := range g.ops {
		end = e.apply(o.at, o.delEnd, o.ins)
	}
	e.undo = append(e.undo, g)
	e.cur, e.hasSel, e.brk, e.want = end, false, true, -1
	e.dirty = e.topGroup() != e.savedID
	e.scheduleCheck()
	e.scheduleSave()
}

func (e *Editor) selRange() (Pos, Pos, bool) {
	visual := e.vim && (e.vi.mode == 'v' || e.vi.mode == 'V')
	if !e.hasSel || e.anchor == e.cur && !visual {
		return e.cur, e.cur, false
	}
	a, z := e.anchor, e.cur
	if z.less(a) {
		a, z = z, a
	}
	if visual { // vim selects the character under the cursor too, or whole lines
		if z.C = min(z.C+1, e.lineLen(z.L)); e.vi.mode == 'V' {
			a.C, z.C = 0, e.lineLen(z.L)
		}
	}
	return a, z, true
}

func (e *Editor) selText() string {
	a, z, ok := e.selRange()
	if !ok {
		return ""
	}
	return e.text(a, z)
}

func (e *Editor) deleteSel() bool {
	a, z, ok := e.selRange()
	if !ok {
		e.hasSel = false
		return false
	}
	e.edit(a, z, "", 'x')
	e.cur, e.hasSel = a, false
	return true
}

func (e *Editor) insert(s string, kind byte) {
	a, z, ok := e.selRange()
	if !ok {
		a, z = e.cur, e.cur
	} else {
		kind = 'x'
	}
	e.cur = e.edit(a, z, s, kind)
	e.hasSel, e.want = false, -1
}

func (e *Editor) lineLen(l int) int { return len(e.lines[l].r) }

func (e *Editor) rowsOf(L int) []int {
	l := e.lines[L]
	if l.wrap == nil || l.wrapW != e.colW {
		l.wrap, l.wrapW = wrapLine(l.r, e.colW), e.colW
	}
	return l.wrap
}

func (e *Editor) rowIndex(p Pos) int {
	br := e.rowsOf(p.L)
	k := 0
	for k+1 < len(br) && br[k+1] <= p.C {
		k++
	}
	return k
}

func (e *Editor) colOf(p Pos) int {
	br := e.rowsOf(p.L)
	k := e.rowIndex(p)
	col := 0
	for _, r := range e.lines[p.L].r[br[k]:p.C] {
		col += cellW(r, col)
	}
	return col
}

func (e *Editor) indexAtCol(L, k, col int) int {
	br := e.rowsOf(L)
	r := e.lines[L].r
	end := len(r)
	if k+1 < len(br) {
		end = br[k+1] - 1
		if end < br[k] {
			end = br[k]
		}
	}
	acc := 0
	for i := br[k]; i < end; i++ {
		w := cellW(r[i], acc)
		if acc+w > col {
			if col-acc > w/2 {
				return i + 1
			}
			return i
		}
		acc += w
	}
	return end
}

func (e *Editor) nextRow(L, R int) (int, int, bool) {
	if R+1 < len(e.rowsOf(L)) {
		return L, R + 1, true
	}
	if L+1 < len(e.lines) {
		return L + 1, 0, true
	}
	return L, R, false
}

func (e *Editor) prevRow(L, R int) (int, int, bool) {
	if R > 0 {
		return L, R - 1, true
	}
	if L > 0 {
		return L - 1, len(e.rowsOf(L-1)) - 1, true
	}
	return L, R, false
}

func (e *Editor) back(L, R, n int) (int, int) {
	for ; n > 0; n-- {
		var ok bool
		if L, R, ok = e.prevRow(L, R); !ok {
			break
		}
	}
	return L, R
}

func (e *Editor) textRows() int { return max(e.H-2, 1) }

func (e *Editor) relayout() {
	pad := 4
	if e.edW = e.W; e.viewMode() == vSplit { // the source keeps the left half
		e.edW, pad = e.W/2, 2
	}
	maxw := e.edW - 2*pad
	e.gutter = 0
	if e.numbers {
		e.gutter = len(strconv.Itoa(len(e.lines))) + 2
	}
	e.colW = max(min(e.width, maxw-e.gutter), 12)
	e.left = max((e.edW-e.colW-e.gutter)/2, 0)
}

func (e *Editor) fixScroll() {
	e.relayout()
	h := e.textRows()
	cl, ck := e.cur.L, e.rowIndex(e.cur)
	e.topL = min(e.topL, len(e.lines)-1)
	e.topR = min(e.topR, len(e.rowsOf(e.topL))-1)
	if !e.follow {
		return
	}
	if e.focus {
		e.topL, e.topR = e.back(cl, ck, h/2)
		return
	}
	if e.topL > cl || (e.topL == cl && e.topR > ck) {
		e.topL, e.topR = cl, ck
		return
	}
	L, R := e.topL, e.topR
	for i := 0; i < h; i++ {
		if L == cl && R == ck {
			return
		}
		var ok bool
		if L, R, ok = e.nextRow(L, R); !ok {
			break
		}
	}
	e.topL, e.topR = e.back(cl, ck, h-1)
}

func (e *Editor) scrollBy(d int) {
	L, R := e.topL, e.topR
	for ; d > 0; d-- {
		var ok bool
		if L, R, ok = e.nextRow(L, R); !ok {
			break
		}
	}
	for ; d < 0; d++ {
		var ok bool
		if L, R, ok = e.prevRow(L, R); !ok {
			break
		}
	}
	e.topL, e.topR = L, R
	e.follow = false
}

func (e *Editor) lexTo(n int) {
	if n >= len(e.lines) {
		n = len(e.lines) - 1
	}
	if len(e.states) < len(e.lines)+1 {
		e.states = append(e.states, make([]string, len(e.lines)+1-len(e.states))...)
	}
	e.states = e.states[:len(e.lines)+1]
	e.states[0] = "^"
	if e.lang != 't' {
		for ; e.valid <= n; e.valid++ {
			l, in := e.lines[e.valid], e.states[e.valid]
			if l.lexEp != e.lexEp+1 || l.in != in {
				l.in, l.out, l.lexEp = in, e.lexLine(e.valid, l, in), e.lexEp+1
			}
			e.states[e.valid+1] = l.out
		}
		e.restyle(n, n)
		return
	}
	e.syncSyms()
	redef := false
	for ; e.valid <= n; e.valid++ {
		l, in := e.lines[e.valid], e.states[e.valid]
		var above *Line
		if e.valid > 0 {
			above = e.lines[e.valid-1]
		}
		if l.lexEp != e.lexEp+1 || l.in != in || above != nil && above.code != nil && l.codeIn != above.codeOut { // else an unedited line entered as before: its styles hold
			l.in, l.out, l.lexEp = in, lexLineS(l, in, e.wiki, e.syms), e.lexEp+1
			rawCode(l, above)
			old, ob, op := l.defs, l.binds, l.parOpen
			l.defSty = false // new styles: a #let may now be inside a comment, or out of one
			redef = redef || !slices.Equal(old, l.lineDefs()) || !slices.Equal(ob, l.binds) || op != l.parOpen
		}
		e.states[e.valid+1] = l.out
	}
	if redef {
		e.symVer = -1
		e.syncSyms()
	}
	e.restyle(n, n)
}

// relex forgets all styling, for when something other than the text changed.
func (e *Editor) relex() { e.valid, e.lexEp = 0, e.lexEp+1 }
