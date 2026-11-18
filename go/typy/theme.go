package main

import (
	"fmt"
	"math"
	"strconv"
	"strings"
)

const (
	sText uint8 = iota
	sHead1
	sHead2
	sMarker
	sStrong
	sEmph
	sStrongEmph
	sComment
	sRaw
	sRawDelim
	sRawLang
	sMath
	sMathD
	sMathOp
	sMathFn
	sMathSym
	sMathVar
	sHash
	sKeyword
	sFunc
	sIdent
	sParam
	sString
	sNumber
	sConst
	sType
	sOp
	sPunct
	sLabel
	sRef
	sLink
	sWiki
	sWikiBad
	sWikiText
	sEsc
	sDef
	sField
	sTKey
	sTKeyU
	sTStr
	sTNum
	sTDate
	sTBool
	sTDelim
	sTPunct
	sTComment
	sUserFn // a function the document defines or imports
	sCtl    // control flow: if else for while return break continue, and/or/not/in
	sModule // a namespace: calc.…, sys.…, an imported module
	sUnit   // the pt of 12pt
	sParDef // a parameter where it is declared: let f(a, b: 1), (x) => …, it => …
	sPath   // the file of an import or include
	sHead3  // === and deeper
	sRefBad // @ref to a label this document does not define
	sCite   // @key from the bibliography
	sCText  // prose inside a [content block], e.g. #footnote[…]
	sCBrk   // the brackets of a content block
	// Markdown, and other languages
	sStrike   // ~~struck~~
	sMark     // ==highlighted==
	sQuote    // the text of a > quote
	sQuoteBar // its > markers
	sTask     // [ ] of a task
	sTaskDone // [x]
	sTag      // #tag
	sHTML     // <tags>
	sFoot     // [^note]
	sLinkText // [text](…)
	sImage    // ![alt](…)
	sRule     // --- and table rules
	sCallout  // [!note]
	sAdd      // + of a diff
	sDel      // - of a diff
	sBad
)

const nStyles = int(sBad) + 1

type rgb [3]uint8

func hx(s string) rgb {
	v, _ := strconv.ParseUint(strings.TrimPrefix(s, "#"), 16, 32)
	return rgb{uint8(v >> 16), uint8(v >> 8), uint8(v)}
}

func mix(a, b rgb, t float64) rgb {
	var o rgb
	for i := range o {
		o[i] = uint8(math.Round(float64(a[i])*(1-t) + float64(b[i])*t))
	}
	return o
}

type palette struct {
	name                                                     string
	bg, fg, com, red, org, yel, grn, cyn, blu, pur, pnk, sel rgb
}

func pal(name, bg, fg, com, red, org, yel, grn, cyn, blu, pur, pnk, sel string) palette {
	p := palette{name: name, bg: hx(bg), fg: hx(fg), com: hx(com), red: hx(red), org: hx(org), yel: hx(yel),
		grn: hx(grn), cyn: hx(cyn), blu: hx(blu), pur: hx(pur), pnk: hx(pnk), sel: hx(sel)}
	return p
}

var palettes = []palette{
	pal("zen", "1b1b1d", "c9c5bd", "6b6a68", "d4776b", "d49a6a", "d8c07a", "9db88a", "7fb5b0", "7ea1c4", "a58fc0", "c48aa8", "33363c"),
	pal("paper", "f6f3ec", "3b3a38", "a09b92", "b5483c", "b8742e", "9a7b1c", "5a7d3f", "2f7f7a", "3d6a9b", "7a5aa0", "a04f7c", "ddd6c6"),
	pal("sepia", "f4ecd8", "5b4636", "a89984", "a1432e", "b5651d", "9a7b0a", "5f7a3a", "3f7d73", "3c6e91", "7a5c8e", "9a4f6f", "e0d3b4"),
	pal("gruvbox", "282828", "ebdbb2", "928374", "fb4934", "fe8019", "fabd2f", "b8bb26", "8ec07c", "83a598", "d3869b", "d3869b", "504945"),
	pal("gruvbox-light", "fbf1c7", "3c3836", "928374", "9d0006", "af3a03", "b57614", "79740e", "427b58", "076678", "8f3f71", "8f3f71", "d5c4a1"),
	pal("nord", "2e3440", "d8dee9", "616e88", "bf616a", "d08770", "ebcb8b", "a3be8c", "88c0d0", "81a1c1", "b48ead", "b48ead", "434c5e"),
	pal("solarized", "002b36", "93a1a1", "586e75", "dc322f", "cb4b16", "b58900", "859900", "2aa198", "268bd2", "6c71c4", "d33682", "073642"),
	pal("solarized-light", "fdf6e3", "586e75", "93a1a1", "dc322f", "cb4b16", "b58900", "859900", "2aa198", "268bd2", "6c71c4", "d33682", "eee8d5"),
	pal("dracula", "282a36", "f8f8f2", "6272a4", "ff5555", "ffb86c", "f1fa8c", "50fa7b", "8be9fd", "8be9fd", "bd93f9", "ff79c6", "44475a"),
	pal("tokyo-night", "1a1b26", "c0caf5", "565f89", "f7768e", "ff9e64", "e0af68", "9ece6a", "7dcfff", "7aa2f7", "bb9af7", "bb9af7", "283457"),
	pal("tokyo-day", "e1e2e7", "3760bf", "848cb5", "f52a65", "b15c00", "8c6c3e", "587539", "007197", "2e7de9", "9854f1", "9854f1", "b7c1e3"),
	pal("mocha", "1e1e2e", "cdd6f4", "6c7086", "f38ba8", "fab387", "f9e2af", "a6e3a1", "94e2d5", "89b4fa", "cba6f7", "f5c2e7", "45475a"),
	pal("latte", "eff1f5", "4c4f69", "9ca0b0", "d20f39", "fe640b", "df8e1d", "40a02b", "179299", "1e66f5", "8839ef", "ea76cb", "ccd0da"),
	pal("rose-pine", "191724", "e0def4", "6e6a86", "eb6f92", "f6c177", "f6c177", "31748f", "9ccfd8", "9ccfd8", "c4a7e7", "ebbcba", "403d52"),
	pal("rose-pine-dawn", "faf4ed", "575279", "9893a5", "b4637a", "ea9d34", "ea9d34", "286983", "56949f", "286983", "907aa9", "d7827e", "dfdad9"),
	pal("everforest", "2d353b", "d3c6aa", "859289", "e67e80", "e69875", "dbbc7f", "a7c080", "83c092", "7fbbb3", "d699b6", "d699b6", "475258"),
	pal("one-dark", "282c34", "abb2bf", "5c6370", "e06c75", "d19a66", "e5c07b", "98c379", "56b6c2", "61afef", "c678dd", "c678dd", "3e4451"),
	pal("one-light", "fafafa", "383a42", "a0a1a7", "e45649", "986801", "c18401", "50a14f", "0184bc", "4078f2", "a626a4", "a626a4", "e5e5e6"),
	pal("monokai", "272822", "f8f8f2", "75715e", "f92672", "fd971f", "e6db74", "a6e22e", "66d9ef", "66d9ef", "ae81ff", "f92672", "49483e"),
	pal("ayu-mirage", "1f2430", "cccac2", "707a8c", "f28779", "ffa759", "ffd173", "d5ff80", "95e6cb", "73d0ff", "dfbfff", "dfbfff", "33415e"),
	pal("ayu-light", "fcfcfc", "5c6166", "abb0b6", "f07171", "fa8d3e", "c99a3c", "6c9a00", "4cbf99", "399ee6", "a37acc", "a37acc", "e7eaed"),
	pal("kanagawa", "1f1f28", "dcd7ba", "727169", "c34043", "ffa066", "c0a36e", "76946a", "7aa89f", "7e9cd8", "957fb8", "d27e99", "2d4f67"),
	pal("github-dark", "0d1117", "c9d1d9", "8b949e", "ff7b72", "ffa657", "e3b341", "7ee787", "a5d6ff", "79c0ff", "d2a8ff", "d2a8ff", "1f3a5f"),
	pal("github-light", "ffffff", "24292f", "6e7781", "cf222e", "953800", "9a6700", "116329", "0a3069", "0550ae", "8250df", "8250df", "b6e3ff"),
	pal("midnight", "000000", "d0d0d0", "5a5a5a", "ff6b6b", "ffa45c", "ffd866", "a9dc76", "78dce8", "6cb6ff", "ab9df2", "ff6ac1", "262626"),
	pal("mono", "121212", "dcdcdc", "6a6a6a", "b8b8b8", "c4c4c4", "d0d0d0", "a8a8a8", "b0b0b0", "bcbcbc", "9c9c9c", "c8c8c8", "333333"),
	pal("mono-light", "f2f2f2", "222222", "9a9a9a", "505050", "444444", "3a3a3a", "5a5a5a", "4a4a4a", "404040", "606060", "383838", "d6d6d6"),
}

const (
	aBold = 1 << iota
	aItal
	aUl
	aStrike
)

type attr struct {
	fg    rgb
	flags uint8
	bg    rgb // when hasBg: its own background, as a highlighter's
	hasBg bool
}

type theme struct {
	p     palette
	sty   [nStyles]attr
	dim   rgb
	ui    rgb
	cache [nStyles * nMods]string
	pvc   map[int]string // the same for the cells of the rendered view
}

func buildTheme(p palette) *theme {
	t := &theme{p: p}
	fg, bg := p.fg, p.bg
	op := mix(fg, bg, .38)
	pu := mix(fg, bg, .5)
	t.dim = mix(fg, bg, .55)
	t.ui = mix(fg, bg, .25)
	s := &t.sty
	set := func(i uint8, c rgb, f uint8) { s[i] = attr{fg: c, flags: f} }
	set(sText, fg, 0)
	set(sHead1, p.blu, aBold)
	set(sHead2, p.cyn, aBold)
	set(sMarker, p.org, 0)
	set(sStrong, fg, aBold)
	set(sEmph, fg, aItal)
	set(sStrongEmph, fg, aBold|aItal)
	set(sComment, p.com, aItal)
	set(sRaw, p.grn, 0)
	set(sRawDelim, p.com, 0)
	set(sRawLang, p.cyn, 0)
	set(sMath, p.pnk, 0)
	set(sMathD, p.pur, aBold)
	set(sMathOp, p.org, 0)
	set(sMathFn, p.blu, 0)
	set(sMathSym, p.cyn, 0)
	set(sMathVar, p.pnk, aItal)
	set(sHash, p.org, 0)
	set(sKeyword, p.pur, 0)
	set(sFunc, p.blu, 0)
	set(sIdent, fg, 0)
	set(sParam, p.org, 0)
	set(sString, p.grn, 0)
	set(sNumber, p.org, 0)
	set(sConst, p.cyn, 0)
	set(sType, p.yel, aItal)
	set(sOp, op, 0)
	set(sPunct, pu, 0)
	set(sLabel, p.yel, 0)
	set(sRef, p.cyn, 0)
	set(sLink, p.blu, aUl)
	set(sWiki, p.blu, aUl)
	set(sWikiBad, p.com, aUl)
	set(sWikiText, p.cyn, 0)
	set(sEsc, p.org, 0)
	set(sDef, p.yel, aBold)
	set(sField, p.cyn, 0)
	set(sTKey, p.blu, aBold)
	set(sTKeyU, fg, 0)
	set(sTStr, p.grn, 0)
	set(sTNum, p.org, 0)
	set(sTDate, p.cyn, 0)
	set(sTBool, p.pur, 0)
	set(sTDelim, p.com, aBold)
	set(sTPunct, pu, 0)
	set(sTComment, p.com, aItal)
	set(sUserFn, p.yel, 0)
	set(sCtl, p.pnk, 0)
	set(sModule, p.cyn, aItal)
	set(sUnit, mix(p.org, fg, .45), 0) // towards the text, not the page: orange is faint enough on light themes
	set(sParDef, p.org, aItal)
	set(sPath, p.grn, aItal)
	set(sHead3, mix(p.cyn, fg, .45), aBold)
	set(sRefBad, p.com, aUl)
	set(sCite, p.grn, 0)
	set(sCText, mix(fg, p.blu, .3), 0)
	set(sCBrk, mix(p.blu, bg, .3), 0)
	set(sStrike, mix(fg, bg, .45), aStrike)
	s[sMark] = attr{fg: fg, bg: mix(p.yel, bg, .68), hasBg: true}
	set(sQuote, mix(fg, p.cyn, .35), aItal)
	set(sQuoteBar, p.com, aBold)
	set(sTask, p.org, 0)
	set(sTaskDone, p.grn, 0)
	set(sTag, p.pur, 0)
	set(sHTML, mix(p.pur, bg, .25), 0)
	set(sFoot, p.yel, 0)
	set(sLinkText, p.blu, 0)
	set(sImage, p.cyn, aItal)
	set(sRule, p.com, 0)
	set(sCallout, p.org, aBold)
	set(sAdd, p.grn, 0)
	set(sDel, p.red, 0)
	set(sBad, p.red, aUl)
	return t
}

// style modifiers
const (
	mSel = 1 << iota
	mMatch
	mDim
	mErr
	mWarn
	mSpell
	mGram
	nMods = 1 << iota
)

func (t *theme) sgr(st uint8, mod int) string {
	k := int(st)*nMods + mod
	if c := t.cache[k]; c != "" {
		return c
	}
	a := t.sty[st]
	fg, bg := a.fg, t.p.bg
	fl := a.flags
	if a.hasBg {
		bg = a.bg
	}
	if mod&mDim != 0 {
		fg, fl = mix(t.p.fg, t.p.bg, .72), 0
	}
	if mod&mSel != 0 {
		bg = t.p.sel
	}
	if mod&mMatch != 0 {
		bg, fg = mix(t.p.yel, t.p.bg, .25), t.p.fg
	}
	uc := t.p.blu // grammar
	switch {
	case mod&mErr != 0:
		uc = t.p.red
	case mod&mWarn != 0:
		uc = t.p.yel
	case mod&mSpell != 0:
		uc = t.p.org
	}
	if mod&(mErr|mWarn|mSpell|mGram) != 0 {
		fl |= aUl
		if !caps.curly { // one plain underline for all: let the text say which kind
			fg = mix(fg, uc, .65)
		}
	}
	var b strings.Builder
	b.WriteString("\x1b[0")
	if fl&aBold != 0 {
		b.WriteString(";1")
	}
	if fl&aItal != 0 {
		b.WriteString(";3")
	}
	if fl&aUl != 0 {
		b.WriteString(";4")
	}
	if fl&aStrike != 0 {
		b.WriteString(";9")
	}
	b.WriteString(colors(fg, bg) + "m")
	if mod&(mErr|mWarn|mSpell|mGram) != 0 && caps.curly {
		fmt.Fprintf(&b, "\x1b[4:3m\x1b[58:2::%d:%d:%dm", uc[0], uc[1], uc[2])
	}
	t.cache[k] = b.String()
	return t.cache[k]
}

func (t *theme) plain(fg rgb, bold bool) string { return paint(fg, t.p.bg, bold) }

func paint(fg, bg rgb, bold bool) string {
	b := ""
	if bold {
		b = ";1"
	}
	return "\x1b[0" + b + colors(fg, bg) + "m"
}
