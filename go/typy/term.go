package main

import (
	"fmt"
	"os"
	"runtime"
	"strconv"
	"strings"
	"syscall"
	"unsafe"
)

type winsize struct{ Row, Col, X, Y uint16 }

var tcget, tcset, tiocgwinsz uintptr
var origTermios syscall.Termios

func init() {
	if runtime.GOOS == "darwin" {
		tcget, tcset, tiocgwinsz = 0x40487413, 0x80487414, 0x40087468
	} else {
		tcget, tcset, tiocgwinsz = 0x5401, 0x5402, 0x5413
	}
}

func ioctl(fd, req uintptr, p unsafe.Pointer) error {
	if _, _, en := syscall.Syscall(syscall.SYS_IOCTL, fd, req, uintptr(p)); en != 0 {
		return en
	}
	return nil
}

func makeRaw() error {
	fd := os.Stdin.Fd()
	if err := ioctl(fd, tcget, unsafe.Pointer(&origTermios)); err != nil {
		return err
	}
	t := origTermios
	t.Iflag &^= syscall.IGNBRK | syscall.BRKINT | syscall.PARMRK | syscall.ISTRIP | syscall.INLCR | syscall.IGNCR | syscall.ICRNL | syscall.IXON
	t.Oflag &^= syscall.OPOST
	t.Lflag &^= syscall.ECHO | syscall.ECHONL | syscall.ICANON | syscall.ISIG | syscall.IEXTEN
	t.Cflag &^= syscall.CSIZE | syscall.PARENB
	t.Cflag |= syscall.CS8
	t.Cc[syscall.VMIN] = 1
	t.Cc[syscall.VTIME] = 0
	return ioctl(fd, tcset, unsafe.Pointer(&t))
}

func restoreTerm() { ioctl(os.Stdin.Fd(), tcset, unsafe.Pointer(&origTermios)) }

func termSize() (int, int) {
	var ws winsize
	if ioctl(os.Stdout.Fd(), tiocgwinsz, unsafe.Pointer(&ws)) != nil || ws.Col == 0 {
		return 80, 24
	}
	if ws.X > 0 && ws.Y > 0 { // the size of a cell, for images
		cellPx = [2]int{max(int(ws.X)/int(ws.Col), 1), max(int(ws.Y)/int(ws.Row), 1)}
	}
	return max(int(ws.Col), 20), max(int(ws.Row), 5) // the layout needs a little room
}

const termOn = "\x1b[?1049h\x1b[?7l\x1b[r\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[?2004h\x1b[?1004h\x1b[5 q"
const termOff = "\x1b[?1004l\x1b[?7h\x1b[?2004l\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[0 q\x1b[0m\x1b[?25h\x1b[?1049l"

// Environment hints avoid a terminal round trip during startup.
type termCaps struct {
	rgb   bool // 24-bit colour; else the 256-colour cube
	curly bool // coloured curly underlines; else a plain underline
	link  bool // OSC 8 hyperlinks
	img   byte // inline images: 'k' kitty graphics (Ghostty, kitty), 'i' iTerm2's (iTerm2, WezTerm), 0 none
}

var caps = detectCaps(os.Getenv)

func detectCaps(env func(string) string) termCaps {
	tp, term, ct := env("TERM_PROGRAM"), env("TERM"), env("COLORTERM")
	has := func(names ...string) bool {
		for _, n := range names {
			if strings.Contains(term, n) {
				return true
			}
		}
		return false
	}
	var c termCaps
	c.rgb = ct == "truecolor" || ct == "24bit" || has("direct", "truecolor")
	switch {
	case tp == "ghostty" || has("ghostty") || env("GHOSTTY_RESOURCES_DIR") != "", has("kitty") || env("KITTY_WINDOW_ID") != "":
		c = termCaps{true, true, true, 'k'}
	case tp == "iTerm.app" || env("LC_TERMINAL") == "iTerm2" || env("ITERM_SESSION_ID") != "", tp == "WezTerm" || has("wezterm"):
		c = termCaps{true, true, true, 'i'}
	case tp == "vscode", has("foot", "alacritty", "contour", "rio"):
		c = termCaps{true, true, true, 0}
	case env("KONSOLE_VERSION") != "":
		c = termCaps{true, false, true, 0}
	default:
		if v, _ := strconv.Atoi(env("VTE_VERSION")); v >= 5102 {
			c = termCaps{true, true, true, 0}
		}
	}
	if env("TMUX") != "" || has("screen", "tmux") { // a multiplexer passes neither images nor, surely, links
		c.img, c.link = 0, false
	}
	switch env("TYPY_COLORS") {
	case "256":
		c.rgb = false
	case "rgb":
		c.rgb = true
	}
	switch env("TYPY_IMAGES") {
	case "kitty":
		c.img = 'k'
	case "iterm":
		c.img = 'i'
	case "off", "none":
		c.img = 0
	}
	return c
}

// colors is the SGR tail that sets a foreground and a background.
func colors(fg, bg rgb) string {
	if caps.rgb {
		return fmt.Sprintf(";38;2;%d;%d;%d;48;2;%d;%d;%d", fg[0], fg[1], fg[2], bg[0], bg[1], bg[2])
	}
	return fmt.Sprintf(";38;5;%d;48;5;%d", xterm256(fg), xterm256(bg))
}

func xterm256(c rgb) int {
	lv := [6]int{0, 95, 135, 175, 215, 255}
	near := func(v uint8) int {
		best := 0
		for i, l := range lv {
			if abs(l-int(v)) < abs(lv[best]-int(v)) {
				best = i
			}
		}
		return best
	}
	r, g, b := near(c[0]), near(c[1]), near(c[2])
	dist := func(x, y, z int) int {
		return (x-int(c[0]))*(x-int(c[0])) + (y-int(c[1]))*(y-int(c[1])) + (z-int(c[2]))*(z-int(c[2]))
	}
	grey := min(max((int(c[0])+int(c[1])+int(c[2]))/3-8+5, 0)/10, 23)
	if gv := 8 + 10*grey; dist(gv, gv, gv) < dist(lv[r], lv[g], lv[b]) {
		return 232 + grey
	}
	return 16 + 36*r + 6*g + b
}
