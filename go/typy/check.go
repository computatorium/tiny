package main

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

type checkResult struct {
	version int
	diags   []diag
	msg     string
}

func (e *Editor) scheduleCheck() {
	e.scheduleProse()
	if e.lang != 'm' && (e.typst == "" || e.path == "" || e.lang != 't') {
		return
	}
	if e.checkTimer != nil {
		e.checkTimer.Stop()
	}
	e.checkTimer = time.AfterFunc(650*time.Millisecond, func() {
		select {
		case e.checkTick <- struct{}{}:
		default:
		}
	})
}

var diagRe = regexp.MustCompile(`^(.*?):(\d+):(\d+): (error|warning): (.*)$`)

func (e *Editor) startCheck() {
	if e.checking || e.lang != 'm' && (e.typst == "" || e.path == "" || e.lang != 't') {
		return
	}
	lines := make([]string, len(e.lines))
	for i, l := range e.lines {
		lines[i] = string(l.r)
	}
	if e.lang == 'm' {
		ver, path, vault, c := e.version, e.path, e.vault, e.mdContext()
		e.checking, e.checkStop = true, func() {}
		go func() { e.checkRes <- checkResult{ver, mdLint(lines, path, vault, c), ""} }()
		return
	}
	ver, path, root, typst := e.version, e.path, e.root, e.typst
	ctx, stop := context.WithTimeout(context.Background(), 30*time.Second)
	e.checking, e.checkStop = true, stop
	go func() {
		d, m := runCheck(ctx, typst, path, root, lines)
		e.checkRes <- checkResult{ver, d, m}
	}()
}

// stopCheck ends a running check, so its temp files are gone before we exit.
func (e *Editor) stopCheck() {
	if e.checking {
		e.checkStop()
		select {
		case <-e.checkRes:
		case <-time.After(2 * time.Second):
		}
	}
}

func runCheck(ctx context.Context, typst, path, root string, lines []string) ([]diag, string) {
	var diags []diag
	body := slices.Clone(lines)
	// front matter → blank lines, so line numbers stay true
	fmEnd := -1
	first := 0
	for first < len(body) && strings.TrimSpace(body[first]) == "" {
		first++
	}
	if first < len(body) && strings.TrimSpace(body[first]) == "+++" {
		for i := first + 1; i < len(body); i++ {
			if strings.TrimSpace(body[i]) == "+++" {
				fmEnd = i
				break
			}
		}
		if fmEnd < 0 {
			diags = append(diags, diag{L: first, C0: 0, C1: 3, msg: "front matter is not closed with +++"})
		}
	}
	site := root != "" && strings.HasPrefix(path, filepath.Join(root, "content")+string(filepath.Separator))
	if site {
		has := map[string]bool{}
		if fmEnd > 0 {
			for _, ln := range body[first+1 : fmEnd] {
				if k, _, ok := strings.Cut(ln, "="); ok {
					has[strings.TrimSpace(k)] = true
				}
			}
		}
		if fmEnd < 0 && first >= len(body) || (fmEnd < 0 && !(first < len(body) && strings.TrimSpace(body[first]) == "+++")) {
			diags = append(diags, diag{L: 0, msg: "page has no +++ front matter"})
		} else if fmEnd > 0 && !strings.HasSuffix(path, "_index.typ") {
			for _, k := range []string{"title", "date"} {
				if !has[k] {
					diags = append(diags, diag{L: first, C0: 0, C1: 3, msg: "front matter needs " + k})
				}
			}
		}
	}
	if fmEnd > 0 {
		for i := 0; i <= fmEnd; i++ {
			body[i] = ""
		}
	}
	shift := 0
	if site && !strings.Contains(strings.Join(lines, "\n"), "/typst/post.typ") {
		hdr := `#import "/typst/post.typ": post, wikilink, wikipedia; #show: post`
		if fmEnd > 0 {
			body[0] = hdr
		} else {
			body = append([]string{hdr}, body...)
			shift = 1
		}
	}
	// Keep relative imports valid when compiling an unsaved buffer.
	dir := filepath.Dir(path)
	cwd := dir
	if up := findUp(dir, "typst.toml", ".git"); up != "" {
		cwd = up
	}
	if site {
		dir = filepath.Join(root, "typst", "part")
		os.MkdirAll(dir, 0o755)
		cwd = root
	}
	tmp := filepath.Join(dir, fmt.Sprintf(".typy-%d.typ", os.Getpid()))
	if err := os.WriteFile(tmp, []byte(strings.Join(body, "\n")), 0o644); err != nil {
		return diags, ""
	}
	defer os.Remove(tmp)
	args := []string{"compile", "--root", cwd, "--diagnostic-format", "short"}
	out := tmp + ".pdf"
	if site {
		out = tmp + ".html"
		args = append(args, "--format", "html", "--features", "html")
	}
	defer os.Remove(out)
	cmd := exec.CommandContext(ctx, typst, append(args, tmp, out)...)
	cmd.Dir = cwd
	b, _ := cmd.CombinedOutput()
	if ctx.Err() != nil {
		return diags, "check timed out"
	}
	self := filepath.Base(tmp)
	msg := ""
	for _, ln := range strings.Split(string(b), "\n") {
		m := diagRe.FindStringSubmatch(ln)
		if m == nil {
			if strings.HasPrefix(ln, "error:") && msg == "" {
				msg = strings.TrimPrefix(ln, "error: ")
			}
			continue
		}
		if !strings.HasSuffix(m[1], self) { // in a file this one uses: its numbers mean nothing here
			if m[4] == "error" {
				other := filepath.Base(m[1])
				at := max(slices.IndexFunc(lines, func(s string) bool { return strings.Contains(s, other) }), 0)
				diags = append(diags, diag{L: at, C1: -1, msg: fmt.Sprintf("%s:%s: %s", other, m[2], m[5])})
			}
			continue
		}
		l, _ := strconv.Atoi(m[2])
		c, _ := strconv.Atoi(m[3])
		l = l - 1 - shift
		if l < 0 {
			continue
		}
		d := diag{L: l, C0: c - 1, C1: -1, msg: m[5], warn: m[4] == "warning"}
		if l < len(lines) {
			r := []rune(lines[l])
			c0 := min(max(d.C0, 0), len(r))
			// cover the token
			c1 := c0
			for c1 < len(r) && (isIdCont(r[c1]) || r[c1] == '-') {
				c1++
			}
			if c1 == c0 {
				c1 = min(c0+1, len(r))
			}
			d.C0, d.C1 = c0, c1
		}
		diags = append(diags, d)
		if len(diags) > 60 {
			break
		}
	}
	return diags, msg
}
