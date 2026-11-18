package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

func installDir() string {
	if d := os.Getenv("TYPY_PREFIX"); d != "" {
		return d
	}
	h, _ := os.UserHomeDir()
	return filepath.Join(h, ".local", "bin")
}

func ask(q string, def bool) bool {
	d := "Y/n"
	if !def {
		d = "y/N"
	}
	fmt.Printf("%s [%s] ", q, d)
	var s string
	fmt.Scanln(&s)
	s = strings.ToLower(strings.TrimSpace(s))
	if s == "" {
		return def
	}
	return s[0] == 'y'
}

func install() error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	dir := installDir()
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	dst := filepath.Join(dir, "typy")
	data, err := os.ReadFile(exe)
	if err != nil {
		return err
	}
	tmp := dst + ".new"
	if err := os.WriteFile(tmp, data, 0o755); err != nil {
		return err
	}
	if err := os.Rename(tmp, dst); err != nil {
		return err
	}
	fmt.Println("installed", dst)
	onPath := false
	for _, p := range filepath.SplitList(os.Getenv("PATH")) {
		if p == dir {
			onPath = true
		}
	}
	if !onPath {
		if strings.HasSuffix(os.Getenv("SHELL"), "fish") {
			fmt.Printf("add to PATH:  fish_add_path %s\n", dir)
		} else {
			fmt.Printf("add to PATH:  echo 'export PATH=\"%s:$PATH\"' >> ~/.zshrc   (or ~/.bashrc)\n", dir)
		}
	}
	if !have("harper-ls") {
		fmt.Println("harper is not installed (needed for spelling and grammar).")
		var cmd *exec.Cmd
		switch {
		case have("brew"):
			cmd = exec.Command("brew", "install", "harper")
		case have("cargo"):
			cmd = exec.Command("cargo", "install", "--locked", "harper-ls")
		}
		if cmd == nil {
			fmt.Println("install it from https://writewithharper.com")
		} else if ask("install it with "+strings.Join(cmd.Args, " ")+"?", true) {
			cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
			if err := cmd.Run(); err != nil {
				fmt.Println("harper install failed:", err)
			}
		}
	}
	if !have("typst") {
		fmt.Println("typst is not installed (needed for live error checking).")
		var cmd *exec.Cmd
		switch {
		case have("brew"):
			cmd = exec.Command("brew", "install", "typst")
		case have("cargo"):
			cmd = exec.Command("cargo", "install", "--locked", "typst-cli")
		}
		if cmd == nil {
			fmt.Println("install it from https://github.com/typst/typst/releases")
		} else if ask("install it with "+strings.Join(cmd.Args, " ")+"?", true) {
			cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
			if err := cmd.Run(); err != nil {
				fmt.Println("typst install failed:", err)
			}
		}
	}
	return nil
}

// uninstall removes the installed binary and typy's config. Notes are never touched.
func uninstall() []string {
	var gone []string
	rm := func(p string, all bool) {
		var err error
		if all {
			if _, e := os.Stat(p); e != nil {
				return
			}
			err = os.RemoveAll(p)
		} else {
			err = os.Remove(p)
		}
		if err == nil {
			gone = append(gone, p)
		}
	}
	rm(filepath.Join(installDir(), "typy"), false)
	if exe, err := os.Executable(); err == nil && !strings.Contains(exe, "go-build") && !strings.Contains(exe, "go-run") {
		if exe != filepath.Join(installDir(), "typy") {
			rm(exe, false)
		}
	}
	rm(filepath.Dir(configPath()), true)
	return gone
}

var (
	exitNote    string
	uninstalled bool
)

const rescueExt = ".typy-rescue"

func (e *Editor) rescue() string {
	if !e.dirty {
		return ""
	}
	p := e.path
	if p == "" {
		h, _ := os.UserHomeDir()
		p = filepath.Join(h, "untitled.typ")
	}
	data := e.bytes()
	dirs := []string{filepath.Dir(p)}
	if c, err := os.UserCacheDir(); err == nil {
		dirs = append(dirs, filepath.Join(c, "typy"))
	}
	dirs = append(dirs, os.TempDir())
	for _, d := range dirs {
		q := filepath.Join(d, filepath.Base(p)+rescueExt)
		if _, err := os.Stat(q); err == nil { // never overwrite an earlier rescue nobody looked at
			q = filepath.Join(d, fmt.Sprintf("%s.%s%s", filepath.Base(p), time.Now().Format("20060102-150405"), rescueExt))
		}
		os.MkdirAll(d, 0o700)
		if f, err := os.OpenFile(q, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600); err == nil {
			_, err = f.Write(data)
			if err == nil {
				err = f.Sync()
			}
			if f.Close() == nil && err == nil {
				return q
			}
			os.Remove(q)
		}
	}
	return ""
}

func (e *Editor) askUninstall() {
	if e.dirty {
		e.setMsg("unsaved changes: ^S first")
		return
	}
	e.prompt = &prompt{label: "Uninstall typy and its settings? Type yes", onEnter: func(s string) {
		if strings.ToLower(strings.TrimSpace(s)) != "yes" {
			e.setMsg("uninstall cancelled")
			return
		}
		gone := uninstall()
		uninstalled = true
		exitNote = "typy uninstalled (your notes and typst were left alone):\n  " + strings.Join(gone, "\n  ")
		if len(gone) == 0 {
			exitNote = "typy: nothing to remove (it was running from go run)"
		}
		e.quit = true
	}}
}

// offerInstall runs once when started through `go run` and no install exists.
func offerInstall() {
	exe, _ := os.Executable()
	if !strings.Contains(exe, "go-build") && !strings.Contains(exe, "go-run") {
		return
	}
	if _, err := os.Stat(filepath.Join(installDir(), "typy")); err == nil {
		return
	}
	marker := filepath.Join(filepath.Dir(configPath()), "asked")
	if _, err := os.Stat(marker); err == nil {
		return
	}
	os.MkdirAll(filepath.Dir(marker), 0o755)
	os.WriteFile(marker, nil, 0o644)
	if ask("typy isn't installed. Install it to "+installDir()+"?", true) {
		if err := install(); err != nil {
			fmt.Println("install failed:", err)
		}
		fmt.Println()
	}
}
