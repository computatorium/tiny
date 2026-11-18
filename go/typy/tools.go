package main

import (
	"fmt"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

var textOpList = [][2]string{
	{"sort", "sort the selected lines, or the paragraph"},
	{"sort reverse", "sort them the other way"},
	{"reverse", "turn the order of the lines around"},
	{"unique", "drop the lines that repeat an earlier one"},
	{"join", "join the lines into one"},
	{"reflow", "wrap the paragraph at the column width with real line breaks"},
	{"unwrap", "make each paragraph one long line again"},
	{"upper", "UPPER CASE the selection, or the word"},
	{"lower", "lower case the selection, or the word"},
	{"title", "Title Case the selection, or the word"},
	{"trim", "remove the spaces at the ends of lines"},
	{"squeeze", "make every run of blank lines a single one"},
	{"increment", "add one to the number at the cursor"},
	{"decrement", "take one from the number at the cursor"},
	{"date", "insert today's date"},
	{"count", "count words, characters and reading time"},
}

var textOps = func() map[string]string {
	m := map[string]string{}
	for _, o := range textOpList {
		m[o[0]] = o[1]
	}
	return m
}()

var (
	leadRe = regexp.MustCompile(`^(\s*(?:>\s*)*)((?:[-*+]|\d+[.)])\s+(?:\[.\]\s+)?)?`)
	numRe2 = regexp.MustCompile(`-?\d+`)
)

// lessNatural orders lines the way people do: case aside, and 9 before 10.
func lessNatural(a, b string) int {
	na, nb := numRe2.FindString(strings.TrimSpace(a)), numRe2.FindString(strings.TrimSpace(b))
	if na != "" && nb != "" && strings.HasPrefix(strings.TrimSpace(a), na) && strings.HasPrefix(strings.TrimSpace(b), nb) {
		x, _ := strconv.Atoi(na)
		y, _ := strconv.Atoi(nb)
		if x != y {
			return x - y
		}
	}
	if c := strings.Compare(strings.ToLower(a), strings.ToLower(b)); c != 0 {
		return c
	}
	return strings.Compare(a, b)
}

// wrapWords breaks text into lines at most w cells wide.
func wrapWords(text string, w int) []string {
	var out []string
	line := ""
	for _, word := range strings.Fields(text) {
		if line != "" && strWidth(line)+1+strWidth(word) > w {
			out = append(out, line)
			line = ""
		}
		if line != "" {
			line += " "
		}
		line += word
	}
	return append(out, line)
}

func refill(lines []string, w int) []string {
	var out []string
	for i := 0; i < len(lines); {
		if strings.TrimSpace(lines[i]) == "" {
			out = append(out, lines[i])
			i++
			continue
		}
		m := leadRe.FindStringSubmatch(lines[i])
		first := m[0]
		hang := m[1] + strings.Repeat(" ", strWidth(m[2]))
		text := lines[i][len(first):]
		for i++; i < len(lines) && strings.TrimSpace(lines[i]) != "" && leadRe.FindStringSubmatch(lines[i])[2] == ""; i++ {
			text += " " + strings.TrimSpace(strings.TrimPrefix(lines[i], leadRe.FindStringSubmatch(lines[i])[1]))
		}
		if w == 0 {
			out = append(out, first+strings.Join(strings.Fields(text), " "))
			continue
		}
		for k, ln := range wrapWords(text, max(w-strWidth(first), 20)) {
			if k == 0 {
				out = append(out, first+ln)
			} else {
				out = append(out, hang+ln)
			}
		}
	}
	return out
}

func titleCase(s string) string {
	small := set("a", "an", "and", "as", "at", "but", "by", "for", "in", "nor", "of", "on", "or", "the", "to", "up", "via", "with")
	start := true
	return regexp.MustCompile(`[\pL\pN'’]+`).ReplaceAllStringFunc(s, func(w string) string {
		l := strings.ToLower(w)
		if small[l] && !start {
			return l
		}
		start = false
		r, n := utf8.DecodeRuneInString(l)
		return string(unicode.ToUpper(r)) + l[n:]
	})
}

// textOp runs a text tool by name.
func (e *Editor) textOp(name string) {
	a, z, sel := e.selRange()
	first, last := e.selLines()
	para := func() {
		if !sel {
			first, last = e.paragraphAround(e.cur.L, e.cur.L)
		}
	}
	all := func() {
		if !sel {
			first, last = 0, len(e.lines)-1
		}
	}
	lines := func(f func([]string) []string) {
		in := make([]string, 0, last-first+1)
		for L := first; L <= last; L++ {
			in = append(in, string(e.lines[L].r))
		}
		old := strings.Join(in, "\n")
		if out := strings.Join(f(in), "\n"); out != old {
			e.brk = true
			end := e.edit(Pos{first, 0}, Pos{last, e.lineLen(last)}, out, 'x')
			e.anchor, e.cur, e.hasSel, e.want = Pos{first, 0}, end, sel, -1
			if !sel {
				e.cur = e.clampPos(Pos{min(e.cur.L, end.L), e.cur.C})
			}
		}
		e.brk = true
	}
	chars := func(f func(string) string) {
		if !sel {
			a, z = e.wordAt(e.cur)
		}
		if s := e.text(a, z); f(s) != s {
			e.brk = true
			end := e.edit(a, z, f(s), 'x')
			if sel {
				e.anchor, e.cur = a, end
			}
		}
		e.brk = true
	}
	switch name {
	case "sort", "sort reverse":
		para()
		lines(func(s []string) []string {
			slices.SortStableFunc(s, lessNatural)
			if name != "sort" {
				slices.Reverse(s)
			}
			return s
		})
	case "reverse":
		para()
		lines(func(s []string) []string { slices.Reverse(s); return s })
	case "unique":
		para()
		lines(func(s []string) []string {
			seen := map[string]bool{}
			return slices.DeleteFunc(s, func(l string) bool {
				dup := seen[l] && strings.TrimSpace(l) != ""
				seen[l] = true
				return dup
			})
		})
	case "join":
		para()
		lines(func(s []string) []string {
			for i := range s[1:] {
				s[i+1] = strings.TrimSpace(s[i+1])
			}
			return []string{strings.Join(slices.DeleteFunc(s, func(l string) bool { return l == "" }), " ")}
		})
	case "reflow":
		para()
		lines(func(s []string) []string { return refill(s, e.width) })
	case "unwrap":
		para()
		lines(func(s []string) []string { return refill(s, 0) })
	case "upper":
		chars(strings.ToUpper)
	case "lower":
		chars(strings.ToLower)
	case "title":
		chars(titleCase)
	case "trim":
		all()
		lines(func(s []string) []string {
			for i := range s {
				s[i] = strings.TrimRight(s[i], " \t")
			}
			return s
		})
	case "squeeze":
		all()
		lines(func(s []string) []string {
			out := s[:0]
			for i, l := range s {
				if strings.TrimSpace(l) != "" || i == 0 || strings.TrimSpace(s[i-1]) != "" {
					out = append(out, l)
				}
			}
			return out
		})
	case "increment", "decrement":
		s := string(e.lines[e.cur.L].r)
		at := len(string(e.lines[e.cur.L].r[:e.cur.C]))
		for _, m := range numRe2.FindAllStringIndex(s, -1) {
			if m[1] <= at {
				continue
			}
			n, _ := strconv.Atoi(s[m[0]:m[1]])
			if n++; name == "decrement" {
				n -= 2
			}
			t := strconv.Itoa(n)
			if d := strings.TrimPrefix(s[m[0]:m[1]], "-"); len(d) > 1 && d[0] == '0' && n >= 0 { // 007 stays three digits wide
				t = fmt.Sprintf("%0*d", len(d), n)
			}
			c := utf8.RuneCountInString(s[:m[0]])
			e.brk = true
			e.edit(Pos{e.cur.L, c}, Pos{e.cur.L, c + m[1] - m[0]}, t, 'x')
			e.cur, e.hasSel, e.brk = Pos{e.cur.L, c + len(t) - 1}, false, true
			return
		}
		e.setMsg("no number at or after the cursor")
	case "date":
		e.insert(time.Now().Format("2006-01-02"), 'x')
	case "count":
		text, what := string(e.bytesLF()), "document"
		if sel {
			text, what = e.text(a, z), "selection"
		}
		words := wordCount([]rune(text))
		e.setMsg("%s: %d words · %d characters · %d lines · about %d min to read", what, words, utf8.RuneCountInString(text),
			strings.Count(text, "\n")+1, max((words+115)/230, 1))
	default:
		e.setMsg("no text tool called %q", name)
	}
}
