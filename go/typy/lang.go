package main

import (
	"maps"
	"path/filepath"
	"regexp"
	"strings"
	"unicode"
)

type langDef struct {
	name       string
	names      []string // what a ```fence may call it
	line       []string // line comment starters
	blkA, blkZ string   // block comment
	quotes     string   // string delimiters
	multi      []string // delimiters of strings that run over lines
	kw         map[string]bool
	typ, con   map[string]bool
	mode       byte // 0 this tokenizer, else a lexer of its own: y yaml, t toml, T typst, d diff, x tags
	// flags
	caps, nocase, dash, sigil, prep, tick, shell, lisp, deco, tex, css, json, hashWord bool
}

const langTable = `go golang|.go|// /*,*/|"' ` + "`" + `|C|break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var|any bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 uint32 uint64 uintptr|true false nil iota append cap clear close copy delete len make max min new panic print println recover
rust rs|.rs|// /*,*/|"|C'|as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return self Self static struct super trait type unsafe use where while macro_rules|bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize String Vec Option Result Box|true false None Some Ok Err
c h|.c .h|// /*,*/|"'|#|auto break case const continue default do else enum extern for goto if inline register restrict return sizeof static struct switch typedef union volatile while|char double float int long short signed unsigned void size_t ssize_t uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t bool FILE|NULL true false EOF
cpp c++ cc cxx hpp|.cpp .cc .cxx .hpp .hh .hxx .ino|// /*,*/|"'|#C|=c alignas alignof and catch class concept consteval constexpr constinit const_cast co_await co_return co_yield decltype delete dynamic_cast explicit export friend mutable namespace new noexcept not operator or private protected public reinterpret_cast requires static_assert static_cast template this thread_local throw try typeid typename using virtual xor override final|=c auto wchar_t char8_t char16_t char32_t string vector map set|nullptr true false NULL
java|.java|// /*,*/|"' """|C@|abstract assert break case catch class const continue default do else enum extends final finally for goto if implements import instanceof interface native new package permits private protected public record return sealed static strictfp super switch synchronized this throw throws transient try var volatile while yield|boolean byte char double float int long short void String Object Integer Long Double List Map Set|true false null
kotlin kt kts|.kt .kts|// /*,*/|"' """|C@|abstract actual annotation as break by catch class companion const constructor continue crossinline data do else enum expect external final finally for fun get if import in infix init inline inner interface internal is lateinit noinline object open operator out override package private protected public reified return sealed set super suspend tailrec this throw try typealias val var vararg when where while|Any Boolean Byte Char Double Float Int Long Nothing Short String Unit|true false null
scala sc|.scala .sc .sbt|// /*,*/|"' """|C@|abstract case catch class def do else enum extends final finally for given if implicit import lazy match new object override package private protected return sealed super then this throw trait try type using val var while with yield|Any AnyRef Boolean Byte Char Double Float Int Long Nothing Short String Unit|true false null None Some Nil
swift|.swift|// /*,*/|" """|C@|actor any as associatedtype async await break case catch class continue convenience default defer deinit didSet do dynamic else enum extension fallthrough fileprivate final for func get guard if import in indirect infix init inout internal is lazy let mutating nonisolated nonmutating open operator optional override postfix prefix private protocol public repeat required rethrows return set some static struct subscript super switch throw throws try typealias unowned var weak where while willSet|Any AnyObject Bool Character Double Float Int Int8 Int16 Int32 Int64 String UInt Void Array Dictionary Set Optional|true false nil self Self
csharp cs c#|.cs .csx|// /*,*/|"'|C|abstract as async await base break case catch checked class const continue default delegate do else enum event explicit extern finally fixed for foreach get goto if implicit in init interface internal is lock namespace new operator out override params partial private protected public readonly record ref required return sealed set sizeof stackalloc static struct switch this throw try typeof unchecked unsafe using var virtual volatile when where while yield|bool byte char decimal double dynamic float int long nint nuint object sbyte short string uint ulong ushort void|true false null
fsharp fs f#|.fs .fsx .fsi|// (*,*)|" """|C'|abstract and as assert base begin class default delegate do done downcast downto elif else end exception extern finally for fun function global if in inherit inline interface internal lazy let match member module mutable namespace new not of open or override private public rec return select static struct then to try type upcast use val void when while with yield|bool byte char decimal double float int int64 obj sbyte string uint unit|true false null None Some
javascript js jsx mjs cjs node|.js .jsx .mjs .cjs|// /*,*/|"' ` + "`" + `|C@|as async await break case catch class const continue debugger default delete do else export extends finally for from function get if import in instanceof let new of return set static super switch this throw try typeof var void while with yield|Array Boolean Date Error Function JSON Map Math Number Object Promise RegExp Set String Symbol WeakMap WeakSet BigInt|true false null undefined NaN Infinity console window document globalThis
typescript ts tsx mts cts|.ts .tsx .mts .cts|// /*,*/|"' ` + "`" + `|C@|=javascript abstract asserts declare enum implements infer interface is keyof module namespace override private protected public readonly satisfies type unique|=javascript any bigint boolean never number object string symbol unknown void|=javascript
python py python3 py3|.py .pyi .pyw|#|"' """ '''|C@|and as assert async await break case class continue def del elif else except finally for from global if import in is lambda match nonlocal not or pass raise return try while with yield|bool bytes bytearray complex dict float frozenset int list object set str tuple|True False None self cls print len range open super isinstance enumerate zip map filter sorted
ruby rb crystal cr|.rb .rake .gemspec .cr Rakefile Gemfile|# =begin,=end|"'|C$|alias and begin break case class def do else elsif end ensure for if in module next not or redo rescue retry return self super then undef unless until when while yield require require_relative include extend attr_accessor attr_reader attr_writer private public protected raise lambda proc puts|Array Hash Integer Float String Symbol|true false nil
php|.php|// # /*,*/|"'|C$|abstract and array as break callable case catch class clone const continue declare default do echo else elseif empty enum extends final finally fn for foreach function global goto if implements include include_once instanceof interface isset list match namespace new or print private protected public readonly require require_once return static switch throw trait try unset use var while xor yield|bool float int iterable mixed never object string void self parent|true false null TRUE FALSE NULL
perl pl|.pl .pm|#|"'|$|chomp chop close continue defined delete die do each else elsif eq eval exists exit for foreach ge gt if keys last le local lt my ne next no open our package pop print printf push redo ref require return say shift sort splice split sub unless unshift until use values while||undef
lua|.lua|-- --[[,]]|"'|C|and break do else elseif end for function goto if in local not or repeat return then until while||true false nil self
r|.r .rmd|#|"'||break else for function if in next repeat return while library require|numeric character logical integer list|TRUE FALSE NULL NA Inf NaN
julia jl|.jl|# #=,=#|" """|C'@|abstract baremodule begin break catch const continue do else elseif end export finally for function global if import in isa let local macro module mutable primitive quote return struct try type using where while|Any Bool Char Float32 Float64 Int Int8 Int16 Int32 Int64 String Symbol UInt Vector Matrix Dict Tuple Nothing|true false nothing missing pi Inf NaN
matlab octave|.m|% %{,%}|"|'|break case catch classdef continue else elseif end for function global if otherwise parfor persistent return switch try while properties methods events enumeration||true false pi inf nan eps
dart|.dart|// /*,*/|"' """ '''|C@|abstract as assert async await base break case catch class const continue covariant default deferred do else enum export extends extension external factory final finally for get hide if implements import in interface is late library mixin new on operator part required rethrow return sealed set show static super switch sync this throw try typedef var when while with yield|bool double int num void dynamic String List Map Set Future Stream Object|true false null
zig|.zig .zon|//|"'|C@|addrspace align allowzero and anyframe anytype asm break callconv catch comptime const continue defer else enum errdefer error export extern fn for if inline linksection noalias noinline nosuspend opaque or orelse packed pub resume return struct suspend switch test threadlocal try union unreachable var volatile while|bool f16 f32 f64 f128 i8 i16 i32 i64 i128 isize u8 u16 u32 u64 u128 usize void noreturn type anyerror anyopaque comptime_int comptime_float|true false null undefined
nim|.nim .nims|# #[,]#|"' """|C|addr and as asm bind block break case cast concept const continue converter defer discard distinct div do elif else end enum except export finally for from func if import in include is isnot iterator let macro method mixin mod not notin object of or out proc ptr raise ref return shl shr static template try tuple type using var when while xor yield|bool char float int string seq array void auto|true false nil
elixir ex exs|.ex .exs|#|"' """|C@|after and case catch cond def defdelegate defexception defguard defimpl defmacro defmacrop defmodule defp defprotocol defstruct do else end fn for if import in not or quote raise receive require rescue try unless unquote use when with||true false nil
erlang erl|.erl .hrl|%|"||after and andalso band begin bnot bor bsl bsr bxor case catch cond div end fun if let not of or orelse receive rem try when xor||true false undefined
haskell hs|.hs .lhs|-- {-,-}|"|C'|as case class data default deriving do else family forall foreign hiding if import in infix infixl infixr instance let module newtype of qualified then type where|Bool Char Double Float Int Integer IO Maybe Either String Ordering|True False Nothing Just Left Right otherwise
ocaml ml|.ml .mli|(*,*)|"|C'|and as assert begin class constraint do done downto else end exception external for fun function functor if in include inherit initializer lazy let match method module mutable new nonrec object of open or private rec sig struct then to try type val virtual when while with|bool char float int list option string unit array|true false None Some
elm|.elm|-- {-,-}|"' """|C|alias as case else exposing if import in let module of port then type where|Bool Char Float Int List Maybe String|True False Nothing Just
clojure clj cljs edn|.clj .cljs .cljc .edn|;|"|l-|def defn defn- defmacro defmulti defmethod defprotocol defrecord deftype defonce fn let letfn loop recur if if-let if-not when when-let when-not cond condp case do doseq dotimes for try catch finally throw ns require import use quote var binding||true false nil
scheme scm racket rkt lisp elisp el common-lisp cl|.scm .ss .rkt .lisp .el .cl|;|"|l-|define define-syntax defun defmacro defvar defparameter defconst defcustom lambda let let* letrec if cond case when unless do begin progn set! setq setf quote and or not else provide require loop return||#t #f nil t
sh bash zsh shell console ksh|.sh .bash .zsh .ksh .bashrc .zshrc .profile .bash_profile .zprofile .zshenv .envrc|#|"'|s$h-|if then else elif fi case esac for select while until do done in function time return exit break continue local export readonly declare typeset unset alias source eval exec set shift trap||true false
fish|.fish|#|"'|s$h-|and begin break builtin case command continue else end exec for function if in not or return set switch test while||true false
nu nushell|.nu|#|"'|s$h-|def let mut if else for in while loop match return break continue use export module alias source||true false null
powershell ps1 pwsh|.ps1 .psm1 .psd1|# <#,#>|"'|i$-|begin break catch class continue data do else elseif end enum exit filter finally for foreach function if in param process return switch throw trap try until using while||
bat cmd|.bat .cmd|::|"|i|echo set if else for in do goto call exit not exist defined setlocal endlocal pause rem||
sql mysql postgres postgresql sqlite plsql|.sql|-- /*,*/|"'|i|add all alter and as asc begin between by case check column commit constraint create cross database default delete desc distinct drop else end exists foreign from full function group having if in index inner insert intersect into is join key left like limit not offset on or order outer over partition primary procedure references returning returns right rollback select set table then trigger truncate union unique update using values view when where window with|bigint blob boolean char date datetime decimal double float int integer json jsonb numeric real serial smallint text time timestamp uuid varchar|true false null
html htm xhtml vue svelte|.html .htm .xhtml .vue .svelte|||x|||
xml svg xsl plist rss|.xml .svg .xsl .xslt .plist .rss .xsd|||x|||
css|.css|/*,*/|"'|-:@|||
scss sass less|.scss .sass .less|// /*,*/|"'|-:@$|||
json jsonc json5 jsonl geojson|.json .jsonc .json5 .jsonl .ndjson .geojson .webmanifest|// /*,*/|"'|j|||true false null
yaml yml|.yaml .yml|||y|||
toml|.toml Cargo.lock|||t|||
typst typ||||T|||
diff patch|.diff .patch|||d|||
ini conf cfg dosini properties desktop editorconfig env dotenv gitignore|.ini .conf .cfg .properties .desktop .editorconfig .env .gitconfig .gitignore .gitattributes .gitmodules|# ;|"'|h-|||true false yes no on off
dockerfile docker|.dockerfile Dockerfile Containerfile|#|"'|s$h-|FROM RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD STOPSIGNAL HEALTHCHECK SHELL AS||
makefile make mk|.mk Makefile makefile GNUmakefile|#|"'|$h-|include ifeq ifneq ifdef ifndef else endif define endef export unexport override vpath||
cmake|.cmake CMakeLists.txt|#|"|i$|if elseif else endif foreach endforeach while endwhile function endfunction macro endmacro return break continue set unset option project add_executable add_library target_link_libraries include find_package message install||ON OFF TRUE FALSE
nix|.nix|# /*,*/|" ''|-|assert else if in inherit let or rec then with import||true false null
terraform hcl tf|.tf .hcl .tfvars|# // /*,*/|"|-|resource data variable output locals module provider terraform for in if else dynamic content||true false null
graphql gql|.graphql .gql|#|" """|C@|query mutation subscription fragment on type interface union enum input scalar schema extend directive implements|ID String Int Float Boolean|true false null
protobuf proto|.proto|// /*,*/|"'|C|syntax package import option message enum service rpc returns oneof map repeated optional required reserved extend stream extensions to|double float int32 int64 uint32 uint64 sint32 sint64 fixed32 fixed64 sfixed32 sfixed64 bool string bytes|true false
latex tex sty cls bibtex bib|.tex .sty .cls .bib .ltx|%||\|||
asm nasm s|.asm .s|; #|"'|i|mov add sub mul div imul idiv inc dec push pop call ret jmp je jne jz jnz jg jge jl jle ja jae jb jbe cmp test and or xor not neg shl shr sar lea nop int syscall leave enter loop section global extern db dw dd dq resb resw resd resq equ times|byte word dword qword ptr|rax rbx rcx rdx rsi rdi rbp rsp eax ebx ecx edx esi edi ebp esp ax bx cx dx al bl cl dl r8 r9 r10 r11 r12 r13 r14 r15
fortran f90 f95 f03|.f90 .f95 .f03 .f .for|!|"'|i|program end subroutine function module use implicit none integer real double precision complex logical character parameter dimension allocatable intent in out inout if then else elseif endif do enddo while select case default call return stop contains type interface public private allocate deallocate print write read||
pascal delphi pas|.pas .pp .dpr|// {,}|'|i|and array begin case class const constructor destructor div do downto else end except file finally for function goto if implementation in inherited interface label mod not object of or packed procedure program property raise record repeat set shl shr then to try type unit until uses var while with xor|boolean byte char integer real string word cardinal|true false nil
odin|.odin|// /*,*/|"' ` + "`" + `|C|package import proc struct enum union map bit_set distinct using defer when if else for in switch case return break continue fallthrough foreign dynamic cast transmute auto_cast or_else or_return where|int uint i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 bool string rune rawptr byte uintptr cstring any typeid|true false nil
gleam|.gleam|//|"|C|as assert case const fn if import let opaque panic pub todo type use|Int Float String Bool List Result Option Nil|True False Ok Error
solidity sol|.sol|// /*,*/|"'|C|abstract anonymous as assembly break calldata catch constant constructor continue contract delete do else emit enum error event external fallback for function if immutable import indexed interface internal is library mapping memory modifier new override payable pragma private public pure receive return returns revert storage struct try type unchecked using view virtual while|address bool bytes bytes32 int int256 string uint uint8 uint256|true false
glsl wgsl hlsl shader|.glsl .vert .frag .wgsl .hlsl|// /*,*/|"|#C|attribute break case const continue default discard do else flat for if in inout layout out precision return struct switch uniform varying while fn let var|bool float int uint void vec2 vec3 vec4 ivec2 ivec3 ivec4 mat2 mat3 mat4 sampler2D samplerCube f32 i32 u32|true false
verilog sv systemverilog|.v .sv .svh|// /*,*/|"||always always_comb always_ff assign begin case default else end endcase endfunction endmodule endtask for forever function generate if initial inout input localparam logic module negedge output parameter posedge reg signed task while wire typedef enum struct|bit byte int integer real time|
vhdl|.vhd .vhdl|--|"|i'|architecture begin case component constant downto else elsif end entity for function generic if in is library loop map of others out package port process signal then to type use variable when while|std_logic std_logic_vector integer boolean bit natural positive unsigned signed|true false
tcl|.tcl|#|"|$h|proc set if else elseif for foreach while return break continue switch expr puts global variable namespace package require source catch error upvar uplevel incr append list lappend||
groovy gradle|.groovy .gradle Jenkinsfile|// /*,*/|"' """ '''|C@|=java def in as trait|=java|=java
awk|.awk|#|"|$|BEGIN END function if else while for do break continue next exit return delete in getline print printf||NR NF FS OFS RS ORS FILENAME
dot graphviz gv|.dot .gv|// # /*,*/|"|i|graph digraph subgraph node edge strict||
mermaid|.mmd .mermaid|%%|"|-|graph flowchart sequenceDiagram classDiagram stateDiagram erDiagram gantt pie journey gitGraph mindmap timeline subgraph end participant actor note loop alt else opt par and rect activate deactivate class state direction title section||TD TB BT LR RL
wat wasm wast|.wat .wast|;; (;,;)|"|l-$|module func param result local global memory table type import export start data elem block loop if then else end br br_if call return||i32 i64 f32 f64`

var cmdAfter = set("if", "then", "else", "elif", "do", "while", "until", "time", "exec", "eval", "and", "or", "not", "begin", "RUN")

var (
	langs    []*langDef
	langName = map[string]*langDef{} // by fence name
	langFile = map[string]*langDef{} // by extension or file name
	// keywords that steer the flow, and those that name what follows
	ctlWords = set("if", "else", "elif", "elsif", "elseif", "for", "foreach", "while", "do", "loop", "until", "unless", "switch", "case", "default",
		"match", "when", "break", "continue", "return", "yield", "goto", "try", "catch", "except", "finally", "throw", "raise", "rescue", "ensure",
		"await", "defer", "then", "fi", "done", "esac", "end", "in", "of", "cond", "recur", "fallthrough", "guard", "repeat", "next", "exit", "select")
	defWords = set("func", "fn", "def", "function", "fun", "class", "struct", "interface", "trait", "enum", "type", "impl", "module", "namespace",
		"package", "object", "protocol", "extension", "union", "record", "sub", "proc", "macro", "defn", "defun", "define", "defmacro", "defmodule",
		"defp", "let", "const", "var", "val", "local", "typedef", "typealias", "mod", "contract", "message", "service", "resource", "label", "alias",
		"defn-", "defvar", "defstruct", "defprotocol", "actor", "subroutine", "program", "procedure", "unit", "library", "entity", "task", "newtype", "data")
)

func init() {
	for _, row := range strings.Split(langTable, "\n") {
		f := strings.Split(row, "|")
		d := &langDef{names: strings.Fields(f[0])}
		d.name = d.names[0]
		for _, c := range strings.Fields(f[2]) {
			if a, z, ok := strings.Cut(c, ","); ok {
				d.blkA, d.blkZ = a, z
			} else {
				d.line = append(d.line, c)
			}
		}
		if q := strings.Fields(f[3]); len(q) > 0 {
			d.quotes, d.multi = q[0], q[1:]
			if len(q[0]) > 1 && q[0][0] == q[0][1] { // only multi-line delimiters given
				d.quotes, d.multi = "", q
			}
		}
		for _, c := range f[4] {
			switch c {
			case 'C':
				d.caps = true
			case 'i':
				d.nocase = true
			case '-':
				d.dash = true
			case '$':
				d.sigil = true
			case '#':
				d.prep = true
			case '\'':
				d.tick = true
			case 's':
				d.shell = true
			case 'l':
				d.lisp = true
			case '@':
				d.deco = true
			case '\\':
				d.tex = true
			case ':':
				d.css = true
			case 'j':
				d.json = true
			case 'h':
				d.hashWord = true
			case 'x', 'y', 't', 'T', 'd':
				d.mode = byte(c)
			}
		}
		words := func(i int, s string) map[string]bool {
			m := map[string]bool{}
			for _, w := range strings.Fields(s) {
				if o := langName[strings.TrimPrefix(w, "=")]; w[0] == '=' && o != nil {
					for k := range []map[string]bool{o.kw, o.typ, o.con}[i] {
						m[k] = true
					}
				} else if d.nocase {
					m[strings.ToLower(w)] = true
				} else {
					m[w] = true
				}
			}
			return m
		}
		d.kw, d.typ, d.con = words(0, f[5]), words(1, f[6]), words(2, f[7])
		for _, n := range d.names {
			langName[n] = d
		}
		for _, x := range strings.Fields(f[1]) {
			langFile[x] = d
		}
		langs = append(langs, d)
	}
}

// langOf finds the language of a fence's info string: rust, {.python}, c++.
func langOf(info string) *langDef {
	info = strings.ToLower(strings.TrimLeft(info, "{. "))
	if i := strings.IndexAny(info, " ,}:{"); i >= 0 {
		info = info[:i]
	}
	return langName[info]
}

// langFor finds the language of a file by its name, extension or #! line.
func langFor(path string, first []rune) *langDef {
	base := filepath.Base(path)
	if d := langFile[base]; d != nil {
		return d
	}
	if d := langFile[strings.ToLower(filepath.Ext(base))]; d != nil && d.mode != 'T' {
		return d
	}
	if len(first) > 2 && first[0] == '#' && first[1] == '!' {
		f := strings.Fields(string(first[2:]))
		for len(f) > 1 && (strings.HasSuffix(f[0], "env") || strings.HasPrefix(f[1], "-")) {
			f = f[1:]
		}
		if len(f) > 0 {
			return langName[strings.TrimRight(filepath.Base(f[0]), "0123456789.")]
		}
	}
	return nil
}

func fill(sty []uint8, a, z int, s uint8) {
	for ; a < z && a < len(sty); a++ {
		sty[a] = s
	}
}

// runesAt reports whether r holds the ASCII string s at i.
func runesAt(r []rune, i int, s string) bool {
	if s == "" || i+len(s) > len(r) {
		return false
	}
	for j := 0; j < len(s); j++ {
		if r[i+j] != rune(s[j]) {
			return false
		}
	}
	return true
}

// findRunes is where the ASCII string s next occurs in r at or after i, or -1.
func findRunes(r []rune, i int, s string) int {
	for ; i+len(s) <= len(r); i++ {
		if runesAt(r, i, s) {
			return i
		}
	}
	return -1
}

func (d *langDef) lex(r []rune, sty []uint8, in string) string {
	switch d.mode {
	case 'y':
		return yamlLex(r, sty, in)
	case 't':
		x := &lexer{r: r, sty: sty, n: len(r), st: []byte(in)}
		if len(x.st) == 0 {
			x.st = []byte("t")
		}
		x.toml()
		return string(x.st)
	case 'T':
		return lexLineS(&Line{r: r, sty: sty}, in, nil, nil)
	case 'd':
		diffLex(r, sty)
		return ""
	case 'x':
		return tagLex(r, sty, in)
	}
	n, i := len(r), 0
	if in != "" { // still inside a comment or string from above
		end, st := d.blkZ, sComment
		if in[0] == 's' && len(in) > 1 && int(in[1]-'0') < len(d.multi) {
			end, st = d.multi[in[1]-'0'], sString
		}
		k := findRunes(r, 0, end)
		if k < 0 {
			fill(sty, 0, n, st)
			return in
		}
		i = k + len(end)
		fill(sty, 0, i, st)
	}
	def, hold, cmd := false, 0, d.shell // the next name is being defined (after a receiver's parentheses); the next word is a command
	prev, prevAt := rune(0), -1         // the last significant character
	for i < n {
		c := r[i]
		if c == ' ' || c == '\t' {
			i++
			continue
		}
		start, wasCmd := i, cmd
		cmd = false
		switch {
		case d.prep && c == '#' && prev == 0:
			j := i + 1
			for j < n && (r[j] == ' ' || isIdCont(r[j])) {
				j++
			}
			fill(sty, i, j, sKeyword)
			if k := j; k < n && r[k] == '<' { // #include <stdio.h>
				for k < n && r[k] != '>' {
					k++
				}
				fill(sty, j, min(k+1, n), sString)
				j = min(k+1, n)
			}
			i = j
		case d.isComment(r, i, prev):
			fill(sty, i, n, sComment)
			return ""
		case runesAt(r, i, d.blkA):
			k := findRunes(r, i+len(d.blkA), d.blkZ)
			if k < 0 {
				fill(sty, i, n, sComment)
				return "c"
			}
			fill(sty, i, k+len(d.blkZ), sComment)
			i = k + len(d.blkZ)
		case d.multiAt(r, i) >= 0:
			m := d.multiAt(r, i)
			k := findRunes(r, i+len(d.multi[m]), d.multi[m])
			if k < 0 {
				fill(sty, i, n, sString)
				return "s" + string(rune('0'+m))
			}
			fill(sty, i, k+len(d.multi[m]), sString)
			i = k + len(d.multi[m])
		case strings.ContainsRune(d.quotes, c) || d.tick && c == '\'':
			if d.tick && c == '\'' && !(i+2 < n && r[i+2] == '\'' || i+3 < n && r[i+1] == '\\' && r[i+3] == '\'') {
				sty[i] = sOp // a lifetime, a prime, a transpose
				i++
				break
			}
			j := i + 1
			for j < n && r[j] != c {
				if r[j] == '\\' && j+1 < n {
					j++
				}
				j++
			}
			j = min(j+1, n)
			fill(sty, i, j, sString)
			for k := i + 1; k+1 < j; k++ {
				if r[k] == '\\' {
					fill(sty, k, k+2, sEsc)
					k++
				}
			}
			if d.json {
				if k := j; k < n && r[k] == ':' || k+1 < n && r[k] == ' ' && r[k+1] == ':' {
					fill(sty, i, j, sField)
				}
			}
			i = j
		case isDigit(c) || c == '.' && i+1 < n && isDigit(r[i+1]) && !isIdCont(prev):
			j := i + 1
			for j < n && (isIdCont(r[j]) || r[j] == '.' && j+1 < n && isDigit(r[j+1]) || (r[j] == '+' || r[j] == '-') && (r[j-1] == 'e' || r[j-1] == 'E') && !runesAt(r, i, "0x")) {
				j++
			}
			fill(sty, i, j, sNumber)
			i = j
		case d.css && c == '#' && i+1 < n && isIdCont(r[i+1]):
			j := i + 1
			for j < n && (isIdCont(r[j]) || r[j] == '-') {
				j++
			}
			fill(sty, i, j, sConst)
			i = j
		case d.sigil && (c == '$' || c == '@') && i+1 < n && (isIdCont(r[i+1]) || strings.ContainsRune("{@?#*!", r[i+1])):
			j := i + 2
			if r[i+1] == '{' {
				for j < n && r[j] != '}' {
					j++
				}
				j = min(j+1, n)
			} else if isIdCont(r[i+1]) {
				for j < n && isIdCont(r[j]) {
					j++
				}
			}
			fill(sty, i, j, sField)
			i = j
		case d.tex && c == '\\':
			j := i + 1
			for j < n && unicode.IsLetter(r[j]) {
				j++
			}
			j = max(j, min(i+2, n))
			fill(sty, i, j, sFunc)
			i = j
		case d.tex && c == '$':
			sty[i] = sMathD
			i++
		case d.identStart(c) || d.deco && c == '@' && i+1 < n && isIdStart(r[i+1]):
			j := i + 1
			for j < n && d.identCont(r, j) {
				j++
			}
			w := string(r[i:j])
			if d.nocase {
				w = strings.ToLower(w)
			}
			s := sText
			switch {
			case c == '@':
				s = sLabel
			case d.kw[w]:
				s = sKeyword
				if ctlWords[w] {
					s = sCtl
				}
			case d.con[w]:
				s = sConst
			case d.typ[w]:
				s = sType
			case prev == '.' && prevAt == i-1:
				s = sField
				if j < n && r[j] == '(' {
					s = sFunc
				}
			case def, d.name == "makefile" && i == 0 && j < n && r[j] == ':':
				s = sDef
			case wasCmd, d.lisp && prev == '(' && prevAt == i-1:
				s = sFunc
			case d.css && j < n && r[j] == ':' && (prev == '{' || prev == ';' || prev == 0 && i > 0):
				s = sParam
			case j < n && r[j] == '(':
				s = sFunc
			case d.caps && unicode.IsUpper(c):
				s = sType
				if len(w) > 1 && w == strings.ToUpper(w) {
					s = sConst
				}
			}
			def = d.kw[w] && (defWords[w] || def)
			cmd = d.shell && d.kw[w] && cmdAfter[w]
			fill(sty, i, j, s)
			i = j
		default:
			sty[i] = sOp
			if strings.ContainsRune("()[]{},;", c) {
				sty[i] = sPunct
			}
			if d.shell {
				cmd = c == '|' || c == ';' || c == '(' || c == '&' && prev == '&'
			}
			switch { // func (recv) name: the name comes after the parentheses
			case c == '(' && (def || hold > 0):
				def, hold = false, hold+1
			case c == ')' && hold > 0:
				hold--
				def = hold == 0
			case c != '*' && c != '&' && hold == 0:
				def = false
			}
			i++
		}
		i = max(i, start+1)
		prev, prevAt = r[i-1], i-1
	}
	return ""
}

func (d *langDef) isComment(r []rune, i int, prev rune) bool {
	for _, c := range d.line {
		if runesAt(r, i, c) && !(d.hashWord && c == "#" && i > 0 && r[i-1] != ' ' && r[i-1] != '\t') {
			return true
		}
	}
	return false
}

func (d *langDef) multiAt(r []rune, i int) int {
	for m, s := range d.multi {
		if runesAt(r, i, s) {
			return m
		}
	}
	return -1
}

func (d *langDef) identStart(c rune) bool {
	if d.lisp {
		return c > ' ' && !strings.ContainsRune("()[]{}\"';,`", c)
	}
	return isIdStart(c)
}

func (d *langDef) identCont(r []rune, j int) bool {
	c := r[j]
	switch {
	case d.lisp:
		return c > ' ' && !strings.ContainsRune("()[]{}\"';,`", c)
	case isIdCont(c):
		return true
	case c == '-' && d.dash, c == '?' && d.sigil, c == '!' && d.tick:
		return j+1 < len(r) && isIdCont(r[j+1]) || c != '-'
	}
	return false
}

// comment is how a line is commented out in this language.
func (d *langDef) comment() (string, string) {
	if d != nil && len(d.line) > 0 {
		return d.line[0] + " ", ""
	}
	if d != nil && d.blkA != "" {
		return d.blkA + " ", " " + d.blkZ
	}
	if d != nil && d.mode == 'x' {
		return "<!-- ", " -->"
	}
	if d != nil && d.mode == 'T' {
		return "// ", ""
	}
	return "# ", ""
}

func tagLex(r []rune, sty []uint8, in string) string {
	n, i := len(r), 0
	st := in
	for i < n {
		switch st {
		case "c":
			k := findRunes(r, i, "-->")
			if k < 0 {
				fill(sty, i, n, sComment)
				return "c"
			}
			fill(sty, i, k+3, sComment)
			i, st = k+3, ""
		case "g":
			switch c := r[i]; {
			case c == '>' || c == '/' && i+1 < n && r[i+1] == '>' || c == '?' && i+1 < n && r[i+1] == '>':
				j := i + 1
				if c != '>' {
					j++
				}
				fill(sty, i, j, sHTML)
				i, st = j, ""
			case c == '"' || c == '\'':
				j := i + 1
				for j < n && r[j] != c {
					j++
				}
				j = min(j+1, n)
				fill(sty, i, j, sString)
				i = j
			case isIdStart(c) || c == '@' || c == ':':
				j := i + 1
				for j < n && (isIdCont(r[j]) || strings.ContainsRune("-:.@", r[j])) {
					j++
				}
				fill(sty, i, j, sParam)
				i = j
			default:
				if c != ' ' && c != '\t' {
					sty[i] = sOp
				}
				i++
			}
		default:
			switch c := r[i]; {
			case runesAt(r, i, "<!--"):
				fill(sty, i, i+4, sComment)
				i, st = i+4, "c"
			case c == '<' && i+1 < n && (isIdStart(r[i+1]) || strings.ContainsRune("/!?", r[i+1])):
				j := i + 1
				if !isIdStart(r[j]) {
					j++
				}
				fill(sty, i, j, sHTML)
				k := j
				for k < n && (isIdCont(r[k]) || r[k] == '-' || r[k] == ':' || r[k] == '.') {
					k++
				}
				fill(sty, j, k, sKeyword)
				i, st = k, "g"
			case c == '&':
				j := i + 1
				for j < n && j < i+12 && (isIdCont(r[j]) || r[j] == '#') {
					j++
				}
				if j < n && r[j] == ';' && j > i+1 {
					fill(sty, i, j+1, sEsc)
					i = j + 1
				} else {
					i++
				}
			default:
				i++
			}
		}
	}
	return st
}

// diffLex colours a unified diff by the first character of each line.
func diffLex(r []rune, sty []uint8) {
	s := sText
	switch {
	case runesAt(r, 0, "+++") || runesAt(r, 0, "---") || runesAt(r, 0, "diff ") || runesAt(r, 0, "index "):
		s = sHead3
	case runesAt(r, 0, "@@"):
		s = sLabel
	case runesAt(r, 0, "+"):
		s = sAdd
	case runesAt(r, 0, "-"):
		s = sDel
	}
	fill(sty, 0, len(r), s)
}

func yamlLex(r []rune, sty []uint8, in string) string {
	n, i := len(r), 0
	for i < n && r[i] == ' ' {
		i++
	}
	if in != "" && in[0] == 'b' {
		if i == n || i > int(in[1]-'0') {
			fill(sty, 0, n, sTStr)
			return in
		}
	}
	if i == 0 && (runesAt(r, 0, "---") || runesAt(r, 0, "...")) && strings.TrimSpace(string(r[3:])) == "" {
		fill(sty, 0, n, sTDelim)
		return ""
	}
	indent := i
	for i < n && r[i] == '-' && (i+1 == n || r[i+1] == ' ') { // - item, - - nested
		sty[i] = sMarker
		for i++; i < n && r[i] == ' '; i++ {
		}
	}
	out := ""
	key, flow := true, 0 // a key may start here; depth of [ ] and { }
	for i < n {
		c := r[i]
		switch {
		case c == ' ' || c == '\t':
			i++
		case c == '#' && (i == 0 || r[i-1] == ' '):
			fill(sty, i, n, sTComment)
			return out
		case c == '"' || c == '\'':
			j := i + 1
			for j < n && r[j] != c {
				if c == '"' && r[j] == '\\' {
					j++
				}
				j++
			}
			j = min(j+1, n)
			s := sTStr
			if k := j; key && k < n && r[k] == ':' && (k+1 == n || r[k+1] == ' ') {
				s = sTKey
			}
			fill(sty, i, j, s)
			i, key = j, false
		case strings.ContainsRune("[]{},", c):
			sty[i] = sTPunct
			if c == '[' || c == '{' {
				flow++
			} else if c != ',' {
				flow--
			}
			key = true
			i++
		case c == ':' && (i+1 == n || r[i+1] == ' '):
			sty[i] = sTPunct
			i++
		case (c == '|' || c == '>') && strings.Trim(string(r[i+1:]), "+-0123456789 ") == "":
			fill(sty, i, n, sTPunct)
			return "b" + string(rune('0'+min(indent, 70)))
		case (c == '&' || c == '*') && i+1 < n && isIdStart(r[i+1]), c == '!':
			j := i + 1
			for j < n && r[j] != ' ' && r[j] != ',' {
				j++
			}
			fill(sty, i, j, sLabel)
			i = j
		default: // a plain scalar, up to a ": " (then it was a key), a comment or a flow separator
			j := i
			isKey := false
			for j < n {
				if r[j] == ':' && (j+1 == n || r[j+1] == ' ') {
					isKey = key
					break
				}
				if r[j] == '#' && r[j-1] == ' ' || flow > 0 && strings.ContainsRune(",]}", r[j]) {
					break
				}
				j++
			}
			e := j
			for e > i && r[e-1] == ' ' {
				e--
			}
			w := string(r[i:e])
			s := sTStr
			switch {
			case isKey:
				s = sTKey
			case w == "true" || w == "false" || w == "null" || w == "~" || w == "yes" || w == "no":
				s = sTBool
			case dateRe.MatchString(w):
				s = sTDate
			case numRe.MatchString(w):
				s = sTNum
			}
			fill(sty, i, e, s)
			i, key = max(j, i+1), false
		}
	}
	return out
}

var mdFileExts = set(".md", ".markdown", ".mdown", ".mkd", ".mdx", ".qmd", ".rmd")

// setLang decides how the buffer is read, from its file name.
func (e *Editor) setLang() {
	e.lang, e.code, e.vault = 't', nil, ""
	ext := strings.ToLower(filepath.Ext(e.path))
	switch {
	case e.path == "" || ext == ".typ":
	case mdFileExts[ext]:
		e.lang = 'm'
		dir := filepath.Dir(e.path)
		auto := "gfm"
		e.vault = findUp(dir, ".obsidian")
		switch {
		case e.vault != "":
			auto = "obsidian"
		case e.root != "" || findUp(dir, "hugo.toml", "hugo.yaml", "zola.toml") != "":
			auto, e.vault = "zola", e.root
		}
		if e.vault == "" {
			if e.vault = findUp(dir, ".git"); e.vault == "" {
				e.vault = dir
			}
		}
		e.mdX, e.mdName = mdParse(auto+" "+e.mdSpec, 0)
		if e.wiki == nil || e.wiki.root != e.vault {
			e.wiki = nil
			go func(root string) { e.wikiRes <- scanWiki(root) }(e.vault)
		}
	default:
		e.lang = 'c'
		e.code = langFor(e.path, e.lines[0].r)
	}
	for _, l := range e.lines {
		l.refs = nil
	}
	e.mdc = nil
	e.relex()
}

// lexLine styles line L of anything but Typst, and returns the state it leaves.
func (e *Editor) lexLine(L int, l *Line, in string) string {
	if e.lang == 'm' {
		var next []rune
		if L+1 < len(e.lines) {
			next = e.lines[L+1].r
		}
		c := e.mdContext()
		l.symGen = e.mdGen
		return mdLexLine(l, in, next, c)
	}
	n := len(l.r)
	if cap(l.sty) < n {
		l.sty = make([]uint8, n, n+16)
	}
	l.sty = l.sty[:n]
	clear(l.sty)
	if e.code == nil {
		return ""
	}
	if in == "^" {
		in = ""
	}
	return e.code.lex(l.r, l.sty, in)
}

var mdDefRe = regexp.MustCompile(`^ {0,3}\[([^\]\[^][^\]\[]*)\]:\s*(\S+)`)

func (l *Line) mdDef() (string, string) {
	if l.refs == nil {
		l.refs = noRefs
		if hasRunes(l.r, "]:") {
			if m := mdDefRe.FindStringSubmatch(string(mdUnquote(l.r))); m != nil {
				l.refs = &lineRefs{labels: []string{mdLabel(m[1]), strings.Trim(m[2], "<>")}}
			}
		}
	}
	if len(l.refs.labels) == 2 {
		return l.refs.labels[0], l.refs.labels[1]
	}
	return "", ""
}

func (e *Editor) mdContext() *mdCtx {
	if e.mdc != nil && e.mdcVer == e.version && e.mdc.wiki == e.wiki && e.mdc.x == e.mdX {
		return e.mdc
	}
	refs := map[string]string{}
	for _, l := range e.lines {
		if k, dest := l.mdDef(); k != "" {
			if _, dup := refs[k]; !dup {
				refs[k] = dest
			}
		}
	}
	if e.mdc == nil || !maps.Equal(refs, e.mdc.refs) || e.mdc.wiki != e.wiki || e.mdc.x != e.mdX {
		e.mdGen++
	}
	e.mdc, e.mdcVer = &mdCtx{x: e.mdX, wiki: e.wiki, refs: refs}, e.version
	return e.mdc
}

func lexerFor(path, first string, e *Editor) func(l *Line, state, next string) string {
	ext := strings.ToLower(filepath.Ext(path))
	switch {
	case ext == ".typ":
		return func(l *Line, state, _ string) string { return lexLine(l, state, e.wiki) }
	case mdFileExts[ext]:
		c := &mdCtx{x: e.mdX, wiki: e.wiki}
		if e.lang != 'm' {
			c.x, _ = mdParse(e.mdSpec, xGFM)
		}
		return func(l *Line, state, next string) string { return mdLexLine(l, state, []rune(next), c) }
	}
	d := langFor(path, []rune(first))
	return func(l *Line, state, _ string) string {
		l.sty = make([]uint8, len(l.r))
		if d == nil {
			return ""
		}
		if state == "^" {
			state = ""
		}
		return d.lex(l.r, l.sty, state)
	}
}

func (e *Editor) newExt() string {
	if e.lang == 'm' {
		return ".md"
	}
	return ".typ"
}

// refDocs is the reference for the language being written.
func (e *Editor) refDocs() []*tyDoc {
	if e.lang == 'm' {
		return mdDocs()
	}
	return tyDocs
}

func rawCode(l, above *Line) {
	fence := func(st string) bool { return st != "" && st[len(st)-1] >= 0x80+3 }
	l.code, l.codeIn, l.codeOut = nil, "", ""
	switch {
	case !fence(l.in) && fence(l.out): // the opening line
		if i := strings.LastIndex(string(l.r), "```"); i >= 0 {
			l.code = langOf(strings.TrimLeft(string(l.r)[i:], "`"))
		}
	case fence(l.in) && l.in == l.out && above != nil && above.code != nil:
		l.code, l.codeIn = above.code, above.codeOut
		clear(l.sty)
		l.codeOut = l.code.lex(l.r, l.sty, l.codeIn)
		for i, s := range l.sty {
			if s == sText {
				l.sty[i] = sRaw
			}
		}
	}
}
