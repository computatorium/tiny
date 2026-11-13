CFLAGS ?= -Wall -Wextra -O2
PKG_CONFIG ?= pkg-config

mkfile = $(firstword $(wildcard $1/GNUmakefile $1/makefile $1/Makefile))
srcs   = $(wildcard $1/*.c $1/src/*.c)
hdrs   = $(wildcard $1/*.h $1/src/*.h $1/include/*.h)
incs   = $(addprefix -I,$(wildcard $1/include))
uses   = $(shell grep -lE 'include *<($2)' $(call srcs,$1) $(call hdrs,$1) 2>/dev/null)
libs   = $(if $(call uses,$1,math\.h),-lm) \
         $(if $(call uses,$1,(read|edit)line/),-lreadline) \
         $(if $(call uses,$1,gc\.h),$(shell $(PKG_CONFIG) --libs bdw-gc))
cflags = $(if $(call uses,$1,gc\.h),$(shell $(PKG_CONFIG) --cflags bdw-gc))

FOUND := $(wildcard */*.c */src/*.c */GNUmakefile */makefile */Makefile */CMakeLists.txt)
DIRS  := $(filter-out $(SKIP),$(sort $(foreach f,$(FOUND),$(firstword $(subst /, ,$f)))))
MAKE_DIRS  := $(foreach d,$(DIRS),$(if $(call mkfile,$d),$d))
CMAKE_DIRS := $(foreach d,$(filter-out $(MAKE_DIRS),$(DIRS)),$(if $(wildcard $d/CMakeLists.txt),$d))
CC_DIRS    := $(filter-out $(MAKE_DIRS) $(CMAKE_DIRS),$(DIRS))

all: $(DIRS)
clean: $(DIRS:%=clean-%)

list:
	@$(foreach d,$(MAKE_DIRS),echo "$d: make -C $d";)
	@$(foreach d,$(CMAKE_DIRS),echo "$d: cmake -> $d/build";)
	@$(foreach d,$(CC_DIRS),echo "$d: $(CC) $(call srcs,$d) -> $d/$d $(strip $(call libs,$d))";)

define MAKE_RULE
$1:
	$$(MAKE) -C $1 $$(GOAL)
clean-$1:
	-$$(MAKE) -C $1 clean
run-$1: $1
	cd $1 && ./$1 $$(ARGS)
endef

define CMAKE_RULE
$1:
	cmake -S $1 -B $1/build $$(CMAKE_FLAGS) && cmake --build $1/build
clean-$1:
	rm -rf $1/build
run-$1: $1
	./$1/build/$1 $$(ARGS)
endef

define CC_RULE
$1/$1: $(call srcs,$1) $(call hdrs,$1)
	$$(CC) $$(CPPFLAGS) $$(CFLAGS) $(call incs,$1) $(call cflags,$1) $$($1_CFLAGS) $$(LDFLAGS) -o $$@ $(call srcs,$1) $(call libs,$1) $$(LDLIBS) $$($1_LDLIBS)
$1: $1/$1
clean-$1:
	rm -rf $1/$1 $1/$1.dSYM
run-$1: $1/$1
	./$1/$1 $$(ARGS)
endef

$(foreach d,$(MAKE_DIRS),$(eval $(call MAKE_RULE,$d)))
$(foreach d,$(CMAKE_DIRS),$(eval $(call CMAKE_RULE,$d)))
$(foreach d,$(filter-out clock,$(CC_DIRS)),$(eval $(call CC_RULE,$d)))

.PHONY: all clean list $(DIRS) $(DIRS:%=clean-%) $(DIRS:%=run-%)

ifeq ($(OS),Windows_NT)
BACKEND ?= win32
EXE ?= clock.exe
else
BACKEND ?= $(if $(filter Darwin,$(shell uname -s)),cocoa,$(shell if test -n "$$WAYLAND_DISPLAY" && $(PKG_CONFIG) --exists wayland-client xkbcommon; then echo wayland; elif $(PKG_CONFIG) --exists xcb; then echo x11; elif $(PKG_CONFIG) --exists wayland-client xkbcommon; then echo wayland; else echo terminal; fi 2>/dev/null))
EXE ?= clock
endif
BACKEND := $(BACKEND)
ifeq ($(BACKEND),cocoa)
MACOS ?= 11.0
ARCHS ?= $(shell uname -m)
clock_CFLAGS += -x objective-c -fobjc-arc -mmacosx-version-min=$(MACOS) $(addprefix -arch ,$(ARCHS))
clock_LDLIBS += -framework Cocoa -Wl,-dead_strip
endif
ifeq ($(BACKEND),win32)
clock_LDLIBS += -Wl,--subsystem,windows -luser32 -lgdi32
endif
ifeq ($(BACKEND),x11)
PACKAGES = xcb
clock_CFLAGS += -DCLOCK_X11
endif
ifeq ($(BACKEND),wayland)
PACKAGES = wayland-client xkbcommon
clock_CFLAGS += -DCLOCK_WAYLAND
endif
ifneq ($(PACKAGES),)
ifeq ($(filter clean clean-clock,$(MAKECMDGOALS)),)
ifeq ($(shell $(PKG_CONFIG) --exists $(PACKAGES) 2>/dev/null && echo yes),)
$(error Missing $(PACKAGES) development files; use BACKEND=terminal)
endif
endif
clock_CFLAGS += $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
clock_LDLIBS += $(shell $(PKG_CONFIG) --libs $(PACKAGES))
endif
ifeq ($(BACKEND),terminal)
clock_CFLAGS += -DCLOCK_TERMINAL
endif
ifeq ($(filter $(BACKEND),cocoa win32 wayland x11 terminal),)
$(error Unknown BACKEND: $(BACKEND))
endif

clock_CFLAGS += -std=c11

clock/$(EXE): clock/clock.c clock/config.h Makefile clock-force
	$(CC) $(CPPFLAGS) $(CFLAGS) $(clock_CFLAGS) $(LDFLAGS) -o $@ clock/clock.c $(clock_LDLIBS) $(LDLIBS)
clock: clock/$(EXE)
run-clock: clock/$(EXE)
	./clock/$(EXE) $(ARGS)
clean-clock:
	$(RM) clock/clock clock/clock.exe clock/$(EXE)
	rm -rf clock/clock.dSYM
.PHONY: clock-force
