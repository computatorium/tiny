package main

import (
	"encoding/json"
	"fmt"
	"io"
	"io/fs"
	"maps"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

var accentFold = strings.NewReplacer("à", "a", "á", "a", "â", "a", "ã", "a", "ä", "a", "å", "a", "ç", "c", "è", "e", "é", "e",
	"ê", "e", "ë", "e", "ì", "i", "í", "i", "î", "i", "ï", "i", "ñ", "n", "ò", "o", "ó", "o", "ô", "o", "õ", "o", "ö", "o",
	"ù", "u", "ú", "u", "û", "u", "ü", "u", "ý", "y", "ÿ", "y", "ß", "ss")

func normKey(s string) string {
	s = accentFold.Replace(strings.ToLower(s))
	var b strings.Builder
	for _, r := range s {
		if unicode.IsLetter(r) || unicode.IsDigit(r) {
			b.WriteRune(r)
		}
	}
	return b.String()
}

type wikiIndex struct {
	root string
	keys map[string]string
	list [][2]string // the notes by name, made when first asked for
}

var titleRe = regexp.MustCompile(`^\s*(title|slug)\s*=\s*"(.*)"\s*$`)

func scanWiki(root string) *wikiIndex {
	w := &wikiIndex{root: root, keys: map[string]string{}}
	content := filepath.Join(root, "content")
	site := findRoot(root) == root
	if !site {
		content = root
	}
	n := 0
	add := func(k, p string) {
		if k = normKey(k); k != "" {
			if _, ok := w.keys[k]; !ok {
				w.keys[k] = p
			}
		}
	}
	filepath.WalkDir(content, func(p string, d fs.DirEntry, err error) error {
		if err != nil {
			return nil
		}
		if d.IsDir() {
			if name := d.Name(); p != content && (strings.HasPrefix(name, ".") || skipDir[name]) {
				return filepath.SkipDir
			}
			return nil
		}
		ext := strings.ToLower(filepath.Ext(p))
		if slices.Contains(imageExts, ext) && !site { // attachments, found by name wherever they are
			if k := "file:" + strings.ToLower(d.Name()); w.keys[k] == "" {
				w.keys[k] = p
			}
			return nil
		}
		if !(ext == ".typ" && site) && !mdFileExts[ext] {
			return nil
		}
		if n++; n > 50_000 {
			return filepath.SkipAll
		}
		rel, _ := filepath.Rel(content, p)
		rel = rel[:len(rel)-len(ext)]
		stem := filepath.Base(rel)
		if stem == "_index" {
			return nil
		}
		add(rel, p)
		add(stem, p)
		aliases := false
		for i, ln := range strings.SplitN(string(readHead(p, 4096)), "\n", 40) {
			t := strings.TrimSpace(ln)
			if i == 0 && t != "+++" && t != "---" || i > 0 && (t == "+++" || t == "---") {
				break
			}
			if m := titleRe.FindStringSubmatch(ln); m != nil {
				add(m[2], p)
			} else if k, v, ok := strings.Cut(t, ":"); ok && (k == "title" || k == "aliases") { // YAML
				aliases = k == "aliases"
				for _, a := range strings.Split(strings.Trim(strings.TrimSpace(v), "[]"), ",") {
					add(strings.Trim(strings.TrimSpace(a), `"'`), p)
				}
			} else if aliases = aliases && strings.HasPrefix(t, "- "); aliases {
				add(strings.Trim(t[2:], `"' `), p)
			}
		}
		return nil
	})
	return w
}

// readHead returns at most n bytes from the start of a file.
func readHead(p string, n int) []byte {
	f, err := os.Open(p)
	if err != nil {
		return nil
	}
	defer f.Close()
	b := make([]byte, n)
	m, _ := io.ReadFull(f, b)
	return b[:m]
}

func (w *wikiIndex) has(name string) bool {
	if w == nil || len(w.keys) == 0 {
		return true
	}
	k := normKey(name)
	if k == "" {
		return true
	}
	_, ok := w.keys[k]
	return ok
}

func (w *wikiIndex) path(name string) string {
	if w == nil {
		return ""
	}
	return w.keys[normKey(name)]
}

const (
	wpUnknown byte = iota
	wpOK
	wpRedirect
	wpDisambig
	wpMissing
)

type wpEntry struct {
	S  byte   `json:"s"`
	To string `json:"to,omitempty"` // where a redirect leads
	At int64  `json:"at"`
}

type wpCall struct {
	a, z  int    // the quotes around the title
	lang  string // "en" unless lang: "xx" is given
	title string // normalised, without #section
}

type wpCache struct {
	m      map[string]wpEntry // "lang:Title"
	path   string
	loaded bool
	busy   bool
	off    bool      // wikipedia=false in the config: never ask
	ver    int       // the editor version last looked through
	retry  time.Time // after a failed fetch
	res    chan map[string]wpEntry
	fetch  func(lang string, titles []string) (map[string]wpEntry, error)
}

var wpedia = &wpCache{m: map[string]wpEntry{}, ver: -1, res: make(chan map[string]wpEntry, 1), fetch: wpFetch}

const wpTTL, wpTTLMissing = 30 * 24 * time.Hour, 24 * time.Hour

var wpFn = []rune("wikipedia(")

var wpLangRe = regexp.MustCompile(`^[a-z][a-z-]{1,11}$`)

func wpNorm(s string) string {
	s, _, _ = strings.Cut(s, "#")
	s = strings.Join(strings.Fields(strings.ReplaceAll(s, "_", " ")), " ")
	r, n := utf8.DecodeRuneInString(s)
	if n == 0 {
		return ""
	}
	return string(unicode.ToUpper(r)) + s[n:]
}

func wpStr(r []rune, i int) (string, int) {
	var b strings.Builder
	for j := i + 1; j < len(r); j++ {
		switch c := r[j]; {
		case c == '"':
			return b.String(), j
		case c == '\\' && j+1 < len(r):
			j++
			switch r[j] {
			case 'n', 'r', 't':
				b.WriteByte(' ')
			case 'u':
				if k := slices.Index(r[j:], '}'); j+1 < len(r) && r[j+1] == '{' && k > 0 {
					if v, err := strconv.ParseUint(string(r[j+2:j+k]), 16, 32); err == nil {
						b.WriteRune(rune(v))
					}
					j += k
				}
			default:
				b.WriteRune(r[j])
			}
		default:
			b.WriteRune(c)
		}
	}
	return "", -1
}

// wpCalls finds the wikipedia("…") calls on a line whose title is a literal.
func wpCalls(r []rune) []wpCall {
	var out []wpCall
	fn := wpFn
	for i := 0; i+len(fn) < len(r); i++ {
		if r[i] != 'w' || (i > 0 && isIdCont(r[i-1])) || !slices.Equal(r[i:i+len(fn)], fn) {
			continue
		}
		a := i + len(fn)
		for a < len(r) && r[a] == ' ' {
			a++
		}
		if a >= len(r) || r[a] != '"' {
			continue
		}
		t, z := wpStr(r, a)
		if z < 0 {
			continue
		}
		c := wpCall{a: a, z: z, lang: "en", title: wpNorm(t)}
		for j, d := z+1, 1; j < len(r) && d > 0; j++ { // the rest of the arguments, for lang:
			switch r[j] {
			case '(', '[', '{':
				d++
			case ')', ']', '}':
				d--
			case '"':
				_, e := wpStr(r, j)
				if e < 0 {
					j = len(r)
					break
				}
				if k := strings.TrimRight(string(r[z+1:j]), " "); strings.HasSuffix(k, "lang:") && d == 1 {
					c.lang, _ = wpStr(r, j)
				}
				j = e
			}
		}
		if c.title != "" && wpLangRe.MatchString(c.lang) {
			out = append(out, c)
		}
		i = z
	}
	return out
}

func (c wpCall) key() string { return c.lang + ":" + c.title }

// wpMark colours the titles of wikipedia() calls the lexer saw as code strings.
func wpMark(r []rune, sty []uint8) {
	for _, c := range wpCalls(r) {
		if sty[c.a] != sString {
			continue
		}
		st := sWiki
		switch wpedia.m[c.key()].S {
		case wpUnknown:
			continue
		case wpMissing:
			st = sWikiBad
		}
		z := c.z
		if h := slices.Index(r[c.a:c.z], '#'); h > 0 {
			z = c.a + h
			for i := z; i < c.z; i++ {
				sty[i] = sMarker
			}
		}
		for i := c.a + 1; i < z; i++ {
			sty[i] = st
		}
	}
}

func (w *wpCache) load() {
	w.loaded = true
	if w.path == "" {
		w.path = filepath.Join(filepath.Dir(configPath()), "wikipedia.json")
	}
	w.m = w.read()
}

// read is the cache on disk; a missing or broken file is an empty cache.
func (w *wpCache) read() map[string]wpEntry {
	m := map[string]wpEntry{}
	if data, err := os.ReadFile(w.path); err != nil || json.Unmarshal(data, &m) != nil || m == nil {
		return map[string]wpEntry{}
	}
	return m
}

func (w *wpCache) save() {
	now := time.Now().Unix()
	for k, v := range w.read() {
		if v.At > w.m[k].At {
			w.m[k] = v
		}
	}
	for k, v := range w.m {
		if now-v.At > int64(wpTTL/time.Second) {
			delete(w.m, k)
		}
	}
	data, err := json.Marshal(w.m)
	if err != nil {
		return
	}
	os.MkdirAll(filepath.Dir(w.path), 0o755)
	tmp := fmt.Sprintf("%s.%d", w.path, os.Getpid())
	if os.WriteFile(tmp, data, 0o644) != nil || os.Rename(tmp, w.path) != nil {
		os.Remove(tmp)
	}
}

func (w *wpCache) stale(k string) bool {
	v, ok := w.m[k]
	ttl := wpTTL
	if v.S == wpMissing || v.S == wpUnknown { // unknown: asked, and Wikipedia said nothing about it
		ttl = wpTTLMissing
	}
	return !ok || time.Since(time.Unix(v.At, 0)) > ttl
}

func (e *Editor) wpScan() {
	w := wpedia
	if w.off || e.path != "" && !strings.HasSuffix(e.path, ".typ") {
		return
	}
	if !w.loaded {
		w.load()
		if len(w.m) > 0 {
			e.relex()
		}
	}
	if w.busy || w.ver == e.version || time.Since(e.lastEdit) < 1500*time.Millisecond || time.Now().Before(w.retry) {
		return
	}
	w.ver = e.version
	ask := map[string][]string{}
	seen := map[string]bool{}
	for _, l := range e.lines {
		for _, c := range wpCalls(l.r) {
			if k := c.key(); !seen[k] && w.stale(k) && len(ask[c.lang]) < 200 && !strings.Contains(c.title, "|") {
				seen[k] = true
				ask[c.lang] = append(ask[c.lang], c.title)
			}
		}
	}
	if len(ask) == 0 {
		return
	}
	w.busy = true
	go func() {
		out := map[string]wpEntry{}
		for lang, ts := range ask {
			for len(ts) > 0 {
				n := min(len(ts), 50)
				got, err := w.fetch(lang, ts[:n])
				if err != nil {
					w.res <- nil
					return
				}
				for _, t := range ts[:n] { // no answer is an answer too: not asked again today
					out[lang+":"+t] = wpEntry{At: time.Now().Unix()}
				}
				for t, v := range got {
					out[lang+":"+t] = v
				}
				ts = ts[n:]
			}
		}
		w.res <- out
	}()
}

// wpDone takes in what wpScan's fetch found; nil means it failed (offline).
func (e *Editor) wpDone(got map[string]wpEntry) {
	w := wpedia
	w.busy = false
	if got == nil {
		w.ver, w.retry = -1, time.Now().Add(2*time.Minute)
		return
	}
	maps.Copy(w.m, got)
	w.save()
	w.ver = -1 // look again: there may have been more titles than one round asks
	e.relex()
}

// wpFetch asks one Wikipedia edition about up to 50 titles.
func wpFetch(lang string, titles []string) (map[string]wpEntry, error) {
	q := url.Values{"action": {"query"}, "titles": {strings.Join(titles, "|")}, "redirects": {"1"}, "prop": {"pageprops"},
		"ppprop": {"disambiguation"}, "format": {"json"}, "formatversion": {"2"}}
	req, err := http.NewRequest("GET", "https://"+lang+".wikipedia.org/w/api.php?"+q.Encode(), nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", "typy-editor/"+version)
	resp, err := (&http.Client{Timeout: 8 * time.Second}).Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("wikipedia: %s", resp.Status)
	}
	data, err := io.ReadAll(io.LimitReader(resp.Body, 4<<20))
	if err != nil {
		return nil, err
	}
	return wpParse(titles, data, time.Now())
}

// wpParse reads an action=query answer (formatversion=2) for the titles asked.
func wpParse(titles []string, data []byte, now time.Time) (map[string]wpEntry, error) {
	var v struct {
		Query struct {
			Normalized, Redirects []struct{ From, To string }
			Pages                 []struct {
				Title            string
				Missing, Invalid bool
				Pageprops        map[string]any
			}
		}
	}
	if err := json.Unmarshal(data, &v); err != nil {
		return nil, err
	}
	norm, redir := map[string]string{}, map[string]string{}
	for _, n := range v.Query.Normalized {
		norm[n.From] = n.To
	}
	for _, n := range v.Query.Redirects {
		redir[n.From] = n.To
	}
	pages := map[string]wpEntry{}
	for _, p := range v.Query.Pages {
		s := wpOK
		if p.Missing || p.Invalid {
			s = wpMissing
		} else if _, ok := p.Pageprops["disambiguation"]; ok {
			s = wpDisambig
		}
		pages[p.Title] = wpEntry{S: s}
	}
	out := map[string]wpEntry{}
	for _, t := range titles {
		n := t
		if m, ok := norm[n]; ok {
			n = m
		}
		to := redir[n]
		for i := 0; i < 4 && redir[to] != ""; i++ { // a redirect to a redirect
			to = redir[to]
		}
		p, ok := pages[n]
		if to != "" {
			p, ok = pages[to]
		}
		if !ok {
			continue
		}
		if to != "" && p.S == wpOK {
			p.S, p.To = wpRedirect, to
		}
		p.At = now.Unix()
		out[t] = p
	}
	return out, nil
}

// wpInfo says what Wikipedia has for the wikipedia() title under the cursor.
func (e *Editor) wpInfo() (string, byte) {
	for _, c := range wpCalls(e.lines[e.cur.L].r) {
		if e.cur.C <= c.a || e.cur.C > c.z {
			continue
		}
		v := wpedia.m[c.key()]
		switch v.S {
		case wpOK:
			return "Wikipedia: " + c.title + " exists", v.S
		case wpRedirect:
			return "Wikipedia: redirect → " + v.To, v.S
		case wpDisambig:
			return "Wikipedia: " + c.title + " is a disambiguation page", v.S
		case wpMissing:
			return "Wikipedia: no article " + c.title, v.S
		}
		if wpedia.busy {
			return "Wikipedia: checking…", v.S
		}
	}
	return "", 0
}

// findUp returns the nearest ancestor of start holding one of the names.
func findUp(start string, names ...string) string {
	for d := start; ; d = filepath.Dir(d) {
		for _, n := range names {
			if _, err := os.Stat(filepath.Join(d, n)); err == nil {
				return d
			}
		}
		if d == filepath.Dir(d) {
			return ""
		}
	}
}

func findRoot(start string) string {
	d := start
	for i := 0; i < 12; i++ {
		if st, err := os.Stat(filepath.Join(d, "content")); err == nil && st.IsDir() {
			if _, err := os.Stat(filepath.Join(d, "config.toml")); err == nil {
				return d
			}
		}
		p := filepath.Dir(d)
		if p == d {
			break
		}
		d = p
	}
	return ""
}
