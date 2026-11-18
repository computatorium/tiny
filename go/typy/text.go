package main

import (
	"strings"
	"unicode"
)

func runeWidth(r rune) int {
	switch {
	case r < 0x300:
		return 1
	case r >= 0x300 && r <= 0x36f, r >= 0x200b && r <= 0x200f, r >= 0xfe00 && r <= 0xfe0f, r == 0x20e3:
		return 0
	case r >= 0x1100 && r <= 0x115f, r >= 0x2e80 && r <= 0xa4cf, r >= 0xac00 && r <= 0xd7a3, r >= 0xf900 && r <= 0xfaff,
		r >= 0xfe30 && r <= 0xfe6f, r >= 0xff00 && r <= 0xff60, r >= 0xffe0 && r <= 0xffe6, r >= 0x1f300 && r <= 0x1f64f,
		r >= 0x1f900 && r <= 0x1f9ff, r >= 0x20000 && r <= 0x3fffd:
		return 2
	}
	return 1
}

const tabW = 4

func cellW(r rune, col int) int {
	if r == '\t' {
		return tabW - col%tabW
	}
	if r < 32 {
		return 1
	}
	return runeWidth(r)
}

// isCtl reports runes that must never reach the terminal verbatim.
func isCtl(r rune) bool { return r < 32 || (r >= 0x7f && r < 0xa0) }

func strWidth(s string) int {
	w := 0
	for _, r := range s {
		w += runeWidth(r)
	}
	return w
}

// clean makes text from the outside world safe to print on one row.
func clean(s string) string {
	return strings.Map(func(r rune) rune {
		if isCtl(r) {
			return '·'
		}
		return r
	}, s)
}

// fitHead keeps the start of s within w cells, fitTail the end.
func fitHead(s string, w int) string {
	if strWidth(s) <= w {
		return s
	}
	var b strings.Builder
	n := 0
	for _, r := range s {
		if n+runeWidth(r) > w-1 {
			break
		}
		n += runeWidth(r)
		b.WriteRune(r)
	}
	if w > 0 {
		b.WriteRune('…')
	}
	return b.String()
}

func fitTail(s string, w int) string {
	if strWidth(s) <= w {
		return s
	}
	r := []rune(s)
	i, n := len(r), 0
	for i > 0 && n+runeWidth(r[i-1]) <= w-1 {
		n += runeWidth(r[i-1])
		i--
	}
	if w <= 0 {
		return ""
	}
	return "…" + string(r[i:])
}

func wrapLine(r []rune, w int) []int {
	rows := []int{0}
	if w < 2 {
		return rows
	}
	start, col, lastBreak := 0, 0, -1
	for i, c := range r {
		cw := cellW(c, col)
		if c != ' ' && col+cw > w && i > start {
			b := i
			if lastBreak > start {
				b = lastBreak
			}
			rows = append(rows, b)
			start, lastBreak, col = b, -1, 0
			for _, q := range r[b:i] {
				col += cellW(q, col)
			}
			cw = cellW(c, col)
		}
		col += cw
		if c == ' ' {
			lastBreak = i + 1
		}
	}
	return rows
}

func wordCount(r []rune) int {
	n, in := 0, false
	for _, c := range r {
		if unicode.IsLetter(c) || unicode.IsDigit(c) {
			if !in {
				n++
			}
			in = true
		} else if c != '\'' && c != '-' {
			in = false
		}
	}
	return n
}

func isWordRune(r rune) bool { return isIdCont(r) || r == '-' || r == '\'' }
