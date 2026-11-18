package main

import (
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
)

func configPath() string {
	h, _ := os.UserHomeDir()
	return filepath.Join(h, ".config", "typy", "config")
}

func (e *Editor) saveConfig() {
	p := configPath()
	os.MkdirAll(filepath.Dir(p), 0o755)
	s := fmt.Sprintf("theme=%s\nwidth=%d\nfocus=%v\nnumbers=%v\nhelp=%v\nprose=%v\nautosave=%v\n", palettes[e.themeIdx].name, e.width, e.focus, e.numbers, e.help, e.proseOn, e.autosave)
	if e.dialect != "" {
		s += "dialect=" + e.dialect + "\n"
	}
	if wpedia.off {
		s += "wikipedia=false\n"
	}
	if e.mdSpec != "" {
		s += "markdown=" + e.mdSpec + "\n"
	}
	if e.view == vSplit || e.helpBack == vSplit {
		s += "view=split\n"
	}
	if e.vim {
		s += "keys=vim\n"
	}
	os.WriteFile(p, []byte(s), 0o644)
}

func (e *Editor) loadConfig() {
	idx := 0
	if data, err := os.ReadFile(configPath()); err == nil {
		for _, ln := range strings.Split(string(data), "\n") {
			k, v, ok := strings.Cut(ln, "=")
			if !ok {
				continue
			}
			switch k {
			case "theme":
				for i, p := range palettes {
					if p.name == v {
						idx = i
					}
				}
			case "width":
				if n, err := strconv.Atoi(v); err == nil && n >= 30 && n <= 200 {
					e.width = n
				}
			case "focus":
				e.focus = v == "true"
			case "numbers":
				e.numbers = v == "true"
			case "help":
				e.help = v != "false"
			case "autosave":
				e.autosave = v != "false"
			case "prose":
				e.proseOn = v != "false"
			case "dialect": // american, british, canadian, australian, indian
				e.dialect = strings.TrimSpace(v)
			case "wikipedia": // false: #wikipedia("…") titles are never looked up online
				wpedia.off = strings.TrimSpace(v) == "false"
			case "markdown": // a flavour and changes to it: gfm, obsidian +emoji, pandoc -math…
				e.mdSpec = strings.TrimSpace(v)
			case "keys": // vim: modal keys in front of the usual ones
				e.vim = strings.TrimSpace(v) == "vim"
			case "view": // split: Markdown opens with its rendering beside it
				if strings.TrimSpace(v) == "split" {
					e.view = vSplit
				}
			}
		}
	}
	e.setTheme(idx)
}

// recent files live beside the config: one "line<TAB>col<TAB>path" per row
type recentEntry struct {
	path string
	cur  Pos
}

func recentPath() string { return filepath.Join(filepath.Dir(configPath()), "recent") }

func (e *Editor) loadRecent() {
	data, _ := os.ReadFile(recentPath())
	for _, ln := range strings.Split(string(data), "\n") {
		if f := strings.SplitN(ln, "\t", 3); len(f) == 3 {
			l, _ := strconv.Atoi(f[0])
			c, _ := strconv.Atoi(f[1])
			e.recent = append(e.recent, recentEntry{f[2], Pos{l, c}})
		}
	}
}

func (e *Editor) saveRecent() {
	var b strings.Builder
	for _, r := range e.recent {
		fmt.Fprintf(&b, "%d\t%d\t%s\n", r.cur.L, r.cur.C, r.path)
	}
	os.MkdirAll(filepath.Dir(recentPath()), 0o755)
	os.WriteFile(recentPath(), []byte(b.String()), 0o644)
}

// remember puts path at the front of the recent list.
func (e *Editor) remember(path string, cur Pos) {
	if path == "" {
		return
	}
	e.recent = slices.DeleteFunc(e.recent, func(r recentEntry) bool { return r.path == path })
	e.recent = slices.Insert(e.recent, 0, recentEntry{path, cur})
	e.recent = e.recent[:min(len(e.recent), 100)]
}

func (e *Editor) restoreCursor() {
	for _, r := range e.recent {
		if r.path == e.path {
			e.cur = e.clampPos(r.cur)
			return
		}
	}
}
