package main

import (
	"os"
	"path/filepath"
	"strings"
)

// ´ stands for a backtick
const manualText = `# typy

A quiet editor for **Typst** and **Markdown**, with colours for some sixty other languages. One column of text, and everything else a key away. You are reading this in typy's reading view: ↑ ↓ and Space scroll, ´/´ searches, ´q´ goes back to your text.

> [!tip] Three keys to remember
> **F1** lists every command and every chapter of this manual: type to filter, ↵ runs it.
> **F2** is the reference for the language you are writing, with examples. ↵ inserts.
> **M-k** explains whatever the cursor is on.

´^S´ means Ctrl+S and ´M-x´ means Alt+X. On a Mac that is Option: set it to act as Meta (or Esc+) in the terminal's settings, or use F1 instead.

## The basics

´´´sh
typy notes.md        # open a file (it need not exist yet)
typy +120 paper.typ  # … at a line
typy ~/notes         # a folder opens the file browser
´´´

Just type. The text wraps at a comfortable column, and the file saves itself whenever you pause (´M-w´ switches that off; ´^S´ saves now). ´^Z´ undoes, ´^Y´ redoes, ´^Q´ quits. If typy is ever killed with unsaved work, it leaves the text beside the file as ´name.typy-rescue´.

The bottom row is all the interface there is. On the left: a hint, an explanation of what the cursor is on, or the problem on this line. On the right: problems (✗), spelling and grammar findings (✎), the line and column, and the word count.

## Files and moving around

- ´^P´ finds a file anywhere in the project by a few letters of its name. Tab switches to the folder browser; there, a name that does not exist yet creates the file.
- ´^O´ follows the link under the cursor, and browses folders when there is none. ´M-o´ goes back to the file before.
- ´^G´ lists the headings (in code, the definitions); a number typed there goes to that line.
- typy remembers where you were in every file.

## Selecting and editing

Hold Shift with any movement to select; ´M-l´ grows the selection from word to line to paragraph to everything; the mouse clicks, drags, double- and triple-clicks. Brackets and quotes close themselves, and typing one over a selection wraps it. ´Tab´ and ´S-Tab´ indent, ´M-↑´ ´M-↓´ move lines, ´^D´ duplicates, ´^/´ comments out in the language's own way.

Completion opens by itself where it has something to say, and ´^Space´ asks for it anywhere. Tab or ↵ accepts.

## Text tools

For what one does to text rather than types. They act on the selection, or else on the paragraph, word or document the cursor is in, and each is one undo step. Find them under F1 (type ´text´); with vim keys they are ´:´ commands too.

{{tools}}

## Finding and replacing

´^F´ finds as you type: lower case matches any case, a capital makes it exact. ↓ ↑ step through the matches, ↵ stays, Esc goes back. ´F3´ and ´S-F3´ (or ´M-g´ ´M-G´) repeat the search later. ´^R´ replaces, asking for each match: ´y´ yes, ´n´ no, ´a´ all the rest.

## Markdown

Everything is coloured as what it is, code blocks in their own language, and the source stays plain Markdown: typy never rewrites what you did not touch.

### Flavours

Markdown is a family. ´M-m´ chooses the flavour and switches single extensions; the choice is kept for all documents. On *auto* typy looks where the file lives: a folder with ´.obsidian´ is a vault, a Zola or Hugo site gets shortcodes and TOML front matter, anything else is GitHub's Markdown.

{{flavours}}

The extensions: {{extensions}}.

### Writing

- **↵** continues a list, a numbered list (and renumbers what follows), a task list or a quote; on an empty item it steps out. After an opening code fence it adds the closing one.
- **^B** bold, **M-i** italic, **M-c** code: around the selection or the word, and off again the same way. **M-1** to **M-6** make the line a heading; **M-x** ticks a task or makes one.
- **Tab in a table** lines its columns up and goes to the next cell; after the last cell it adds a row. ´:--´ ´:-:´ ´--:´ in the second row align a column.
- **Paste a web address over selected words** and they become a link to it.
- **Completion** knows notes after ´[[´, headings after ´[[Note#´ and ´](#´, files after ´](´, footnotes after ´[^´, languages after a fence, tags, emoji, callouts and front matter keys. ´^Space´ on an empty line lists the building blocks.

### The rendered view

´M-p´ steps through three views:

| View | What you see |
| :-- | :-- |
| edit | the source, centred |
| split | the source on the left, the rendering on the right, following the cursor |
| read | the rendering alone, centred, for reading and checking |

In the rendering, a click on a link follows it, a click on a task's box ticks it, and (in the split view) a click anywhere goes to that line of the source. Tables are drawn with their columns measured and their cells wrapped, quotes and callouts get their bars and colours, simple LaTeX maths becomes symbols, and images are drawn where the terminal can draw them.

### Links, notes and images

´^O´ on a link goes where it leads: a note for ´[[Note]]´ (a note that does not exist is made when you type in it), a heading for ´[[Note#Heading]]´ and ´[text](#heading)´, another file for ´[text](other.md)´, the note for a footnote and back, the browser for the web. Notes are found by name, title or alias anywhere in the vault: the folder holding ´.obsidian´, the site, or the git repository.

### Checks

typy reads the document the way a renderer will and marks what would go wrong silently: links to notes, files, headings, footnotes and definitions that do not exist, and blocks that are never closed. ´F8´ goes to the next problem, ´M-e´ lists them all.

## Typst

typy knows Typst the way it knows Markdown, and then checks it with the compiler.

- **Colours that mean something**: your own functions and variables are told from the standard library's, parameters from values, maths from text, and a ´@reference´ with no label is struck out.
- **Completion** for functions and their parameters, the values a parameter takes, methods by the type before the dot, labels and citation keys after ´@´, files inside ´image("…")´, installed fonts, and every symbol.
- **The reference** (´F2´) documents the whole standard library: every function and element with its parameters and an example, every type with its methods, the maths functions, all of ´sym.´ and ´emoji.´, the syntax of markup, maths and code, and recipes for the things people ask first. ´M-k´ opens it at what the cursor is on.
- **Checks**: after a pause the document is compiled; errors and warnings are underlined and counted at the bottom right (´✗´, or ´✓´ when it is clean). ´^B´ checks now.
- **Sites**: in a Zola site with Typst pages, ´[[wikilinks]]´ are checked against the pages, new pages get their front matter, and ´#wikipedia("Title")´ is checked against Wikipedia.

## Other languages

Any other file is coloured by its language: {{languages}}. ´^/´ comments in that language's syntax, ´^G´ lists what the file defines, and spelling is checked in comments.

## Vim keys

´M-v´ puts vim's keys in front of typy's own (and takes them away again); ´keys=vim´ in the settings makes that the default. Insert mode *is* the usual editor, so lists, pairs and completion work the same. The bottom right shows the mode.

| | |
| :-- | :-- |
| modes | ´i a I A o O´ insert · ´v´ visual · ´V´ visual line · Esc normal |
| motions | ´h j k l´ · ´w b e W B E ge´ · ´0 ^ $ _´ · ´gg G´ · ´{ }´ · ´f F t T ; ,´ · ´%´ · ´H M L´ · ´n N * #´ · ´+ -´ · counts |
| operators | ´d c y´ · ´> <´ · ´gu gU g~´ · ´gc´ comment · ´gq´ reflow; doubled for lines (´dd´ ´yy´ ´>>´ ´gcc´) |
| text objects | ´iw aw´ · ´ip ap´ · ´i( a(´ ´i[´ ´i{´ ´i<´ · ´i" a"´ and the same for ´'´ ´*´ ´_´ ´$´ and backticks |
| changes | ´x X s S D C Y´ · ´r´ · ´J´ · ´~´ · ´p P´ · ´u´ ´^R´ · ´.´ repeats |
| the rest | ´/´ ´?´ search · ´m´ and ´'´ marks · ´q´ and ´@´ macros · ´zz zt zb´ · ´gv´ · ´gf´ follows a link · ´gh´ headings · ´K´ explains · ´ZZ´ ´ZQ´ |
| : commands | ´:w´ ´:q´ ´:wq´ ´:x´ ´:q!´ · ´:e file´ · ´:42´ · ´:s/old/new/g´ and ´:%s/…´ (regular expressions) · ´:noh´ · ´:set nu´ · ´:sort´ and every text tool · ´:split´ ´:read´ · ´:theme name´ · ´:help topic´ |

´j´ and ´k´ move by rows of the screen, because a paragraph here is one long line; under an operator (´dj´) they count lines, as vim does. All of typy's Ctrl and Alt keys keep working in every mode.

## Spelling and grammar

[Harper](https://writewithharper.com) checks spelling and grammar as you write, on your own machine (´brew install harper´, or ´typy --install´). Findings are underlined: ´F7´ offers fixes, ´F8´ goes to the next, ´M-s´ switches it off. typy keeps Harper to the prose: code, links, names the document defines, quotations in other languages and text Typst sets in another language are left alone. For British spelling put ´dialect=british´ in the settings.

## Looks

´^T´ and ´M-t´ step through the themes (´typy --themes´ lists them). ´^L´ is focus mode: all but the paragraph you are in fades. ´M-n´ shows line numbers, ´M--´ and ´M-=´ make the column narrower and wider, ´M-h´ hides the hints.

## Terminals

typy uses what the terminal has and falls back quietly where it has not.

| | Where the terminal can | Elsewhere |
| :-- | :-- | :-- |
| colour | 24-bit | the 256-colour palette |
| problems | curly underlines in the colour of their kind | plain underlines |
| links in the rendering | real hyperlinks | underlined text; ´^O´ follows |
| images in the rendering | drawn in place: iTerm2, Ghostty, kitty, WezTerm | a line naming the image |

It can be told otherwise: ´TYPY_COLORS=256´ or ´rgb´, ´TYPY_IMAGES=kitty´, ´iterm´ or ´off´. Inside tmux images and links are off.

## Settings

´~/.config/typy/config´ holds one ´key=value´ a line. The keys in the editor write it for you; these are all of them:

| Key | Values |
| :-- | :-- |
| ´theme´ | a theme's name |
| ´width´ | the column width, 30 to 200 |
| ´keys´ | ´vim´ for vim keys |
| ´markdown´ | a flavour and changes to it: ´gfm´, ´obsidian +emoji´, ´pandoc -math´ |
| ´view´ | ´split´ to open Markdown with its rendering beside it |
| ´focus´ ´numbers´ ´help´ ´autosave´ ´prose´ | ´true´ or ´false´ |
| ´dialect´ | ´american´, ´british´, ´canadian´, ´australian´, ´indian´ |
| ´wikipedia´ | ´false´: never look titles up online |

## Every key

{{keys}}
`

// manual is the manual, with its tables written out from the editor's own.
func manual() string {
	var tools, flav, keys strings.Builder
	tools.WriteString("| Tool | What it does |\n| :-- | :-- |\n")
	for _, o := range textOpList {
		tools.WriteString("| `" + o[0] + "` | " + o[1] + " |\n")
	}
	flav.WriteString("| Flavour | For |\n| :-- | :-- |\n")
	for _, p := range mdPresets {
		flav.WriteString("| `" + p.name + "` | " + p.doc + " |\n")
	}
	var exts, names []string
	for _, x := range mdExts {
		exts = append(exts, "`"+x[0]+"`")
	}
	for _, d := range langs {
		names = append(names, d.name)
	}
	cat := ""
	for _, k := range keyHelp {
		if k.cat != cat {
			cat = k.cat
			keys.WriteString("\n### " + cat + "\n\n| Key | What it does |\n| :-- | :-- |\n")
		}
		keys.WriteString("| `" + strings.ReplaceAll(k.key, "|", `\|`) + "` | " + k.label + " |\n")
	}
	return strings.NewReplacer("´", "`", "{{tools}}", tools.String(), "{{flavours}}", flav.String(), "{{extensions}}", strings.Join(exts, ", "),
		"{{languages}}", strings.Join(names, ", "), "{{keys}}", keys.String()).Replace(manualText)
}

// helpTopics are the chapters of the manual.
func helpTopics() []string {
	var out []string
	for _, ln := range strings.Split(manualText, "\n") {
		if t := strings.TrimLeft(ln, "#"); len(t) < len(ln) && len(ln)-len(t) <= 3 && strings.HasPrefix(t, " ") {
			out = append(out, strings.TrimSpace(t))
		}
	}
	return out
}

func (e *Editor) helpOpen(topic string) {
	p := filepath.Join(filepath.Dir(configPath()), "help.md")
	if old, _ := os.ReadFile(p); string(old) != manual() {
		os.MkdirAll(filepath.Dir(p), 0o755)
		os.Remove(p)
		if err := os.WriteFile(p, []byte(manual()), 0o444); err != nil {
			e.setMsg("%v", err)
			return
		}
	}
	back := e.view
	if e.helpBack >= 0 {
		back = e.helpBack
	}
	e.openPath(p)
	if e.path != p {
		return // unsaved changes are being asked about
	}
	e.helpBack, e.view, e.prev = back, vRead, nil
	e.cur, e.hasSel = Pos{}, false
	for _, h := range e.headings() {
		if topic != "" && strings.Contains(strings.ToLower(h.text), strings.ToLower(topic)) {
			e.cur = Pos{h.L, 0}
			break
		}
	}
	e.pvL, e.pvK, e.pvCur = e.cur.L, 0, e.cur
	e.setMsg("the manual · ↑↓ space scroll · / search · q back · F1 chapters")
}
