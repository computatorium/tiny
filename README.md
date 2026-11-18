# tiny

This repository contains a variety of small projects in various languages, written to explore those languages or a computing concept.
Some of these projects utilized LLM assistance. They probably contain bugs, and test capabilites of frontier models more than demonstrate
best practices.

# Projects

## C

### imtools

- `pst` captures screens, windows, and regions, and picks colors.
- `pstray` runs `pst` from the menu bar or system tray.
- `im` converts, resizes, edits, and compares images. It also displays images in a window or terminal.
  Run `im help` for topics or `im help crop` for syntax and examples.

Build all three with `make -C c imtools`. Install them with
`python3 c/imtools/desktop/package.py install`. Run `pst @ im` to open a capture
in the editor, `im help desktop` for default viewer setup, or `im config` to find
the shared settings file.

## Go

`typy` is a terminal editor for Typst and Markdown. Build it on macOS or Linux
with `cd go/typy && go build -o typy *.go`.
