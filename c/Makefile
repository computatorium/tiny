# One program per directory: name/name.c or name/src/main.c, also one level
# below a group such as imtools/. Names must be unique. Run make from c/.
.DEFAULT_GOAL := all
CFLAGS ?= -Wall -Wextra -O2
PKG_CONFIG ?= pkg-config
SYSTEM := $(if $(filter Windows_NT,$(OS)),Windows,$(shell uname -s))
EXEEXT := $(if $(filter Windows,$(SYSTEM)),.exe)

CANDIDATES := $(patsubst %/,%,$(wildcard */ */*/))
DIRS := $(foreach d,$(CANDIDATES),$(if $(wildcard $d/$(notdir $d).c $d/src/main.c),$d))
PROGRAMS := $(notdir $(DIRS))
ifneq ($(words $(PROGRAMS)),$(words $(sort $(PROGRAMS))))
$(error Program directory names must be unique: $(DIRS))
endif
TOOLS ?= $(PROGRAMS)
SELECTED := $(filter-out $(SKIP),$(TOOLS))
ifneq ($(filter-out $(PROGRAMS),$(TOOLS) $(SKIP)),)
$(error Unknown tool in TOOLS or SKIP: $(filter-out $(PROGRAMS),$(TOOLS) $(SKIP)))
endif
sources = $(wildcard $1/*.c $1/src/*.c $1/src/*/*.c)
headers = $(wildcard $1/*.h $1/src/*.h $1/src/*/*.h $1/include/*.h $(dir $1)common/*.h)
have = $(shell $(PKG_CONFIG) --exists $1 2>/dev/null && echo 1)

# Optional dependencies: program, feature macro, pkg-config modules.
define optional
ifeq ($$(call have,$3),1)
$1_CFLAGS += -D$2
$1_MODULES += $3
endif
endef

module_flags = $(if $($1_MODULES),$(shell $(PKG_CONFIG) $2 $($1_MODULES)))
im_CFLAGS += $(call module_flags,im,--cflags)
im_LDLIBS += $(call module_flags,im,--libs)
pst_CFLAGS += $(call module_flags,pst,--cflags)
pst_LDLIBS += $(call module_flags,pst,--libs)

kv_CFLAGS += $(shell $(PKG_CONFIG) --cflags libedit 2>/dev/null)
kv_LDLIBS += $(if $(call have,libedit),$(shell $(PKG_CONFIG) --libs libedit),-ledit)
im_CFLAGS += -std=c11 -Iimtools/im/src
im_SOURCES := $(filter-out %/imageio.c %/wic.c %/x11.c %/wayland.c %/win32.c,$(call sources,imtools/im))
$(eval $(call optional,im,HAVE_TURBOJPEG,libturbojpeg))
$(eval $(call optional,im,HAVE_OPENJPEG,'libopenjp2 >= 2.5'))
$(eval $(call optional,im,HAVE_POPPLER,'poppler-glib >= 0.82' cairo))
$(eval $(call optional,im,HAVE_LIBRAW,'libraw_r >= 0.21'))
$(eval $(call optional,im,HAVE_TIFF,'libtiff-4 >= 4.5'))
$(eval $(call optional,im,HAVE_HEIF,'libheif >= 1.15'))
# giflib ships without pkg-config metadata on several platforms.
ifneq ($(PKG_CONFIG),false)
GIF_PREFIX ?= $(if $(filter Darwin,$(SYSTEM)),$(shell command -v brew >/dev/null && brew --prefix giflib 2>/dev/null))
GIF_CFLAGS := $(if $(GIF_PREFIX),-I$(GIF_PREFIX)/include)
GIF_LIBS := $(if $(GIF_PREFIX),-L$(GIF_PREFIX)/lib) -lgif
ifneq ($(shell printf '%s\n' 'int main(void){return EGifOpen(0,0,0)!=0;}' | $(CC) $(CPPFLAGS) $(GIF_CFLAGS) -include gif_lib.h -x c - $(LDFLAGS) $(GIF_LIBS) -o /dev/null >/dev/null 2>&1 && echo yes),)
im_CFLAGS += -DHAVE_GIFLIB $(GIF_CFLAGS)
im_LDLIBS += $(GIF_LIBS)
endif
endif
$(eval $(call optional,im,HAVE_WEBP,libwebp))
ifeq ($(call have,libwebp),1)
$(eval $(call optional,im,HAVE_WEBP_DEMUX,libwebpdemux))
endif
$(eval $(call optional,im,HAVE_AVIF,libavif))
$(eval $(call optional,im,HAVE_JXL,libjxl))
$(eval $(call optional,im,HAVE_RSVG,'librsvg-2.0 >= 2.52' cairo))
$(eval $(call optional,im,HAVE_OPENEXR,'OpenEXR >= 3.1'))
ifeq ($(call have,libjxl),1)
$(eval $(call optional,im,HAVE_JXL_THREADS,libjxl_threads))
endif
ifeq ($(call have,libdeflate),1)
$(eval $(call optional,im,HAVE_LIBDEFLATE,libdeflate))
else
$(eval $(call optional,im,HAVE_ZLIB,zlib))
endif
$(eval $(call optional,pst,HAVE_ZLIB,zlib))
$(eval $(call optional,pst,HAVE_TURBOJPEG,libturbojpeg))
$(eval $(call optional,pst,HAVE_JXL,libjxl libjxl_threads))
$(eval $(call optional,pst,HAVE_AVIF,libavif))

ifeq ($(SYSTEM),Windows)
BACKEND ?= win32
im_SOURCES += imtools/im/src/codec/wic.c imtools/im/src/view/win32.c
im_LDLIBS += -lwindowscodecs -lole32 -loleaut32 -luser32 -lgdi32 -lcomdlg32 -lhid
pst_LDLIBS += -lgdi32 -ldwmapi -lole32 -loleaut32 -lwindowscodecs -lshcore
pstray_LDLIBS += -Wl,--subsystem,windows -lshell32 -lgdi32 -ladvapi32
else ifeq ($(SYSTEM),Darwin)
BACKEND ?= cocoa
im_SOURCES += imtools/im/src/codec/imageio.c imtools/im/src/view/cocoa.m
im_CFLAGS += -fobjc-arc
im_LDLIBS += -framework Cocoa -framework ImageIO -weak_framework UniformTypeIdentifiers
pst_CFLAGS += -x objective-c -fobjc-arc
pst_LDLIBS += -framework AppKit -framework ImageIO -framework ScreenCaptureKit -framework AVFoundation -framework CoreMedia -framework CoreVideo
pstray_CFLAGS += -x objective-c -fobjc-arc
pstray_LDLIBS += -framework AppKit
else
BACKEND ?= $(shell if test -n "$$WAYLAND_DISPLAY" && $(PKG_CONFIG) --exists wayland-client xkbcommon; then echo wayland; elif $(PKG_CONFIG) --exists xcb; then echo x11; elif $(PKG_CONFIG) --exists wayland-client xkbcommon; then echo wayland; else echo terminal; fi 2>/dev/null)
X11 ?= $(call have,x11)
im_WAYLAND_PACKAGES := wayland-client xkbcommon
WAYLAND ?= $(call have,$(im_WAYLAND_PACKAGES))
ifeq ($(X11),1)
im_SOURCES += imtools/im/src/view/x11.c
im_CFLAGS += -DHAVE_X11 $(shell $(PKG_CONFIG) --cflags x11)
im_LDLIBS += $(shell $(PKG_CONFIG) --libs x11)
$(eval $(call optional,im,HAVE_XINPUT2,'xi >= 1.8'))
endif
ifeq ($(WAYLAND),1)
im_SOURCES += imtools/im/src/view/wayland.c
im_CFLAGS += -DHAVE_WAYLAND $(shell $(PKG_CONFIG) --cflags $(im_WAYLAND_PACKAGES) 2>/dev/null)
im_LDLIBS += $(if $(call have,$(im_WAYLAND_PACKAGES)),$(shell $(PKG_CONFIG) --libs $(im_WAYLAND_PACKAGES)),-lwayland-client -lxkbcommon)
endif
ifneq ($(filter 1,$(X11) $(WAYLAND)),)
$(eval $(call optional,im,HAVE_PANGOCAIRO,pangocairo))
endif
im_LDLIBS += -lpthread -lm
pst_LDLIBS += -lm
$(eval $(call optional,pst,HAVE_WAYLAND,'wayland-client >= 1.20'))
$(eval $(call optional,pst,HAVE_X11,x11 xrandr xfixes))
$(eval $(call optional,pst,HAVE_DBUS,dbus-1))
$(eval $(call optional,pst,HAVE_GSTREAMER,gstreamer-1.0))
pstray_CFLAGS += $(shell $(PKG_CONFIG) --cflags dbus-1)
pstray_LDLIBS += $(shell $(PKG_CONFIG) --libs dbus-1)
imtools/pstray/pstray$(EXEEXT): | check-pstray
check-pstray:
	@$(PKG_CONFIG) --exists dbus-1 || { echo 'pstray requires dbus-1 development files; use SKIP=pstray' >&2; exit 1; }
endif

BACKEND := $(BACKEND)
clock_CFLAGS += -std=c11
clock_LDLIBS += -lm
ifeq ($(BACKEND),cocoa)
MACOS ?= 11.0
ARCHS ?= $(shell uname -m)
clock_CFLAGS += -x objective-c -fobjc-arc -mmacosx-version-min=$(MACOS) $(addprefix -arch ,$(ARCHS))
clock_LDLIBS += -framework Cocoa -Wl,-dead_strip
else ifeq ($(BACKEND),win32)
clock_LDLIBS += -Wl,--subsystem,windows -luser32 -lgdi32
else ifeq ($(BACKEND),x11)
clock_PACKAGES := xcb
clock_CFLAGS += -DCLOCK_X11 $(shell $(PKG_CONFIG) --cflags xcb)
clock_LDLIBS += $(shell $(PKG_CONFIG) --libs xcb)
else ifeq ($(BACKEND),wayland)
clock_PACKAGES := wayland-client xkbcommon
clock_CFLAGS += -DCLOCK_WAYLAND $(shell $(PKG_CONFIG) --cflags wayland-client xkbcommon)
clock_LDLIBS += $(shell $(PKG_CONFIG) --libs wayland-client xkbcommon)
else ifeq ($(BACKEND),terminal)
clock_CFLAGS += -DCLOCK_TERMINAL
endif
check-clock:
	@case '$(BACKEND)' in cocoa|win32|x11|wayland|terminal) ;; *) echo 'Unknown BACKEND: $(BACKEND)' >&2; exit 1;; esac
ifneq ($(clock_PACKAGES),)
	@$(PKG_CONFIG) --exists $(clock_PACKAGES) || { echo 'Missing $(clock_PACKAGES); use BACKEND=terminal' >&2; exit 1; }
endif

PYTHON ?= python3
icon_dir := imtools/desktop/icons
ifeq ($(SYSTEM),Windows)
ifneq ($(findstring zig,$(CC)),)
ICON_RC ?= $(firstword $(CC)) rc
icon_ext := res
rc_define := /d
icon_compile = $(ICON_RC) /fo "$@" $(resource_defines) "$<"
else
ICON_RC ?= $(if $(filter %gcc,$(firstword $(CC))),$(patsubst %gcc,%windres,$(firstword $(CC))),windres)
icon_ext := o
rc_define := -D
icon_compile = $(ICON_RC) $(resource_defines) -O coff -i "$<" -o "$@"
endif
resource_defines = $(rc_define) ICON_FILE=$(word 2,$^) $(if $1,$(rc_define) APP_MANIFEST=$1) $(if $2,$(rc_define) TRAY_TEMPLATE=$2)
define windows_icon
imtools/$1/build/icon.$(icon_ext): imtools/desktop/app.rc $(icon_dir)/$1.ico imtools/desktop/icon_resource.h $2 $3
	@mkdir -p $$(@D)
	$$(call icon_compile,$2,$3)
imtools/$1/$1.exe: imtools/$1/build/icon.$(icon_ext)
$1_LDLIBS += imtools/$1/build/icon.$(icon_ext)
endef
imtools/%/build/app.manifest: imtools/desktop/app.manifest.in
	@mkdir -p "$(@D)"
	@sed 's/@APP@/$*/g' "$<" > "$@"
$(foreach tool,im pst,$(eval $(call windows_icon,$(tool),imtools/$(tool)/build/app.manifest)))
$(eval $(call windows_icon,pstray,imtools/pstray/build/app.manifest,$(icon_dir)/pstray-template.ico))
else
define native_icon
imtools/$1/build/$(SYSTEM)/$1_icon.h: $(icon_dir)/$2 Makefile
	@mkdir -p $$(@D)
	@{ echo 'static const unsigned char imtools_icon[] = {'; od -An -v -tu1 "$$<" | awk '{ for (i = 1; i <= NF; i++) printf "%s,", $$$$i; print "" }'; echo '};'; } > "$$@"
imtools/$1/$1: imtools/$1/build/$(SYSTEM)/$1_icon.h
$1_CFLAGS += -Iimtools/$1/build/$(SYSTEM)
endef
ifeq ($(SYSTEM),Darwin)
$(eval $(call native_icon,im,im.icns))
$(eval $(call native_icon,pst,pst.ico))
$(eval $(call native_icon,pstray,pstray-template.ico))
else
$(eval $(call native_icon,pstray,pstray.ico))
ifneq ($(filter 1,$(X11) $(WAYLAND)),)
$(eval $(call native_icon,im,im.ico))
endif
endif
endif

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
MANDIR ?= $(DATADIR)/man
INSTALL ?= install

all: $(SELECTED)
install: $(SELECTED:%=install-%)
uninstall: $(SELECTED:%=uninstall-%)
clean: $(SELECTED:%=clean-%)
list:
	@printf '%s\n' $(PROGRAMS)

# Compile/link once per program; local/shared headers invalidate its executable.
define program
$1_SOURCES ?= $(call sources,$2)
$2/$1$(EXEEXT): $$($1_SOURCES) $(call headers,$2) Makefile
	$$(CC) $$(CPPFLAGS) $$(CFLAGS) $(addprefix -I,$(wildcard $2/include)) $$($1_CFLAGS) $$(LDFLAGS) -o $$@ $$($1_SOURCES) $$($1_LDLIBS) $$(LDLIBS)
$1: $2/$1$(EXEEXT)
run-$1: $1
	./$2/$1$(EXEEXT) $$(ARGS)
clean-$1:
	rm -rf $2/$1 $2/$1.exe $2/$1.pdb $2/$1.dSYM $2/build
install-$1:: $1
	$$(INSTALL) -d "$$(DESTDIR)$$(BINDIR)"
	$$(INSTALL) -m 755 "$2/$1$(EXEEXT)" "$$(DESTDIR)$$(BINDIR)/$1$(EXEEXT)"
uninstall-$1::
	rm -f "$$(DESTDIR)$$(BINDIR)/$1$(EXEEXT)"
.PHONY: $1 run-$1 clean-$1 install-$1 uninstall-$1
endef

# Double-colon rules append metadata actions without replacing binary recipes.
define data
install-$1::
	$$(INSTALL) -d "$$(DESTDIR)$3"
	$$(INSTALL) -m 644 "$2" "$$(DESTDIR)$3/$4"
uninstall-$1::
	rm -f "$$(DESTDIR)$3/$4"
endef

$(foreach d,$(DIRS),$(eval $(call program,$(notdir $d),$d)))
$(foreach d,$(DIRS),$(foreach f,$(wildcard $d/*.1),$(eval $(call data,$(notdir $d),$f,$$(MANDIR)/man1,$(notdir $f)))))
$(foreach d,$(DIRS),$(foreach f,$(wildcard $d/completions/*.bash),$(eval $(call data,$(notdir $d),$f,$$(DATADIR)/bash-completion/completions,$(basename $(notdir $f))))))
$(foreach d,$(DIRS),$(foreach f,$(wildcard $d/completions/_*),$(eval $(call data,$(notdir $d),$f,$$(DATADIR)/zsh/site-functions,$(notdir $f)))))
$(foreach d,$(DIRS),$(foreach f,$(wildcard $d/completions/*.fish),$(eval $(call data,$(notdir $d),$f,$$(DATADIR)/fish/vendor_completions.d,$(notdir $f)))))
$(foreach d,$(DIRS),$(foreach f,$(wildcard $d/completions/*.ps1),$(eval $(call data,$(notdir $d),$f,$$(DATADIR)/powershell/completions,$(notdir $f)))))

# The clock historically rebuilds when selecting a different backend.
clock/clock$(EXEEXT): check-clock
imtools: im pst pstray
run-pstray: im pst
clean-imtools: clean-im clean-pst clean-pstray
run-imtools: help

APPDIR ?= $(HOME)/Applications
APP_BUILD_DIR ?= desktop/build
export INSTALL BINDIR DATADIR APPDIR APP_BUILD_DIR DESTDIR
ifeq ($(SYSTEM),Darwin)
app: im $(icon_dir)/im.icns
	cd imtools && $(INSTALL) -d "$$APP_BUILD_DIR"
	cd imtools && $(CC) $(CPPFLAGS) $(CFLAGS) -Wall -Wextra -fobjc-arc $(LDFLAGS) -framework Cocoa desktop/launcher.m -o "$$APP_BUILD_DIR/im-launcher"
	cd imtools && $(PYTHON) -B desktop/package.py app
else
app:
	@echo 'app requires macOS and the Cocoa SDK' >&2; exit 1
endif
install-app: app
	cd imtools && $(PYTHON) -B desktop/package.py install-app
ifeq ($(SYSTEM),Linux)
install-desktop: im
endif
uninstall-app install-desktop uninstall-desktop:
	cd imtools && $(PYTHON) -B desktop/package.py $@

help:
	@printf '%s\n' 'Run from c/: make [-j] [TOOLS="im pst"] [SKIP=kv]' \
	  'make NAME | run-NAME ARGS="..." | clean-NAME' \
	  'make install | uninstall [PREFIX="$$HOME/.local"] [DESTDIR=/stage]' \
	  'make install-NAME | uninstall-NAME; make list' \
	  'make imtools | run-pstray | app | install-app | uninstall-app' \
	  'make install-desktop | uninstall-desktop (CLI installed separately)' \
	  'After changing flags/libraries: make clean && make'
.PHONY: all install uninstall clean list help check-clock check-pstray imtools run-imtools clean-imtools app install-app uninstall-app install-desktop uninstall-desktop
