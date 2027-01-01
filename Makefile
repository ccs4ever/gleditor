
#SHELL = thirdparty/cosmocc/bin/cocmd
# /bin/sh rather than dash: the recipes here are plain POSIX shell, and dash is
# not installed on Fedora or Arch, where the distribution packages build.
SHELL = /bin/sh

#STATIC = --static
STATIC =

# Everything this Makefile runs, runs headless.
#
# `make test` used to launch the three test binaries bare, so on any machine
# with a DISPLAY or a WAYLAND_DISPLAY -- which is every developer's -- the
# suites that construct a window got a real one. That steals focus from
# whoever is at the keyboard, and it means the run depended on a display being
# there at all, which is not true over SSH and not true in CI.
#
# Exported rather than prefixed onto each recipe line, so that the shell
# scripts the test targets drive (tools/swarm-netns-test.sh,
# tools/xudu-e2e-orchestration.sh) and every program they in turn start
# inherit it as well. There is no list of run sites to keep up to date this
# way, which is what let this go unnoticed in the first place.
#
# ?= rather than :=, so an explicit request survives: the one case that wants a
# real display is looking at what was drawn, and `SDL_VIDEODRIVER=wayland make
# test` still says so. See CLAUDE.md's "Tests" section, which is the rule this
# implements.
SDL_VIDEODRIVER       ?= offscreen
SDL_AUDIODRIVER       ?= dummy
LIBGL_ALWAYS_SOFTWARE ?= 1
export SDL_VIDEODRIVER SDL_AUDIODRIVER LIBGL_ALWAYS_SOFTWARE

# And under the build tree, not the developer's home. A store holds no primedia
# of its own: what was typed lives in the author's permascroll, which xuzz
# resolves to $XDG_DATA_HOME/xuzz/permascroll by default. Without this, running
# the suite writes every byte the tests type into the real permascroll of
# whoever ran it, and it stays there. $XDG_CONFIG_HOME is the same argument for
# the system xanadocs -- keymap, settings, layout, ui -- which xuzz writes for
# itself on first run and which a test run would otherwise overwrite with
# whatever that test was demonstrating. $XDG_CACHE_HOME keeps the LMDB content
# cache under the build tree as well; without it, Resolver falls back to the
# user's cache directory and a sandboxed or read-only home makes mdb_env_open
# fail. Same `?=` reasoning as above: point either somewhere else and that
# survives.
XDG_DATA_HOME   ?= $(CURDIR)/build/xdg/data
XDG_CONFIG_HOME ?= $(CURDIR)/build/xdg/config
XDG_CACHE_HOME  ?= $(CURDIR)/build/xdg/cache
export XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME

# clang++ is the default, but only when nothing else asked for a compiler. A
# distribution package is built with the compiler that distribution chose --
# gcc, almost always -- and the plain `=` that used to be here silently ignored
# a CXX in the environment, which looks like the build honouring the request
# right up until the binary turns out to have been built with something else.
#
# $(origin) rather than ?=, because make defines CXX itself: ?= would see it
# already set and never fire.
ifeq ($(origin CXX),default)
CXX := $(shell command -v clang++ 2>/dev/null || command -v c++)
endif

# The compiler as it is to be recorded, before ccache is put in front of it:
# compile_commands.json is read by clangd, which wants the compiler and not the
# thing that caches it.
REAL_CXX := $(CXX)

# ccache, when it is installed. It is worth having here for one reason in
# particular: GLEDITOR_ENABLE_VULKAN changes the flags every object is built
# with, so turning it on or off rebuilds all of them -- a hundred seconds of
# recompiling to arrive back at objects that were compiled ten minutes ago.
# With ccache the second flip is a second and a half. Set GLEDITOR_NO_CCACHE=1
# to build without it, and an explicit CXX is left alone: somebody who named a
# compiler meant that command and not a wrapper around it.
ifeq ($(origin CXX),file)
ifndef GLEDITOR_NO_CCACHE
CCACHE := $(shell command -v ccache 2>/dev/null)
ifneq ($(CCACHE),)
CXX := $(CCACHE) $(CXX)
endif
endif
endif

# Only needed for thirdparty/zstd/contrib/seekable_format's two vendored .c
# files (see the HAVE_DECODE_INDEX_ZSTD block below) -- otherwise-unused in
# a tree that is C++ throughout, so this is not wired into ccache the way
# CXX is: those two files change only when the submodule's pinned commit
# does, which a full rebuild already handles.
ifeq ($(origin CC),default)
CC := $(shell command -v clang 2>/dev/null || command -v cc)
endif
#CXX = thirdparty/cosmocc-4.0.2/bin/cosmoc++ -mclang
#CXX = thirdparty/cosmocc/bin/x86_64-linux-cosmo-gcc
# cocmd gives us a builtin in-process sed hook
#SED = thirdparty/cosmos/bin/sed
SED = sed
# cocmd builtin rm doesn't currently support -r
#RM = thirdparty/cosmos/bin/rm
RM = rm
#CKSUM = thirdparty/cosmos/bin/cksum
CKSUM = cksum
# cocmd builtin mkdir is sufficient for our needs
#MKDIR = thirdparty/cosmos/bin/mkdir
MKDIR = mkdir
# SDL major version. SDL3 is what the code is written against and what is used
# when it is installed; SDL2 is still what most distributions ship, so it is
# the fallback rather than an error. Set GLEDITOR_SDL=2 or 3 to choose
# explicitly -- which is what the CI matrix does, since "whatever is installed"
# is not a configuration anyone can reproduce.
ifndef GLEDITOR_SDL
GLEDITOR_SDL := $(shell pkg-config --exists sdl3 && echo 3 || echo 2)
endif
ifeq ($(GLEDITOR_SDL),3)
SDL_PKG := sdl3
SDL_IMAGE_PKG := sdl3-image
else ifeq ($(GLEDITOR_SDL),2)
SDL_PKG := sdl2
SDL_IMAGE_PKG := SDL2_image
else
$(error GLEDITOR_SDL must be 2 or 3, got "$(GLEDITOR_SDL)")
endif
# These goals need no native development packages on the host. Formatting and
# linting compile nothing; documentation parses source without a native build;
# swarm-image compiles inside its container. dist only runs git archive and
# tar, and the distribution package jobs run it before their own dependency
# step has installed anything.
NO_SDL_GOALS := format format-check lint swarm-image doc doc-check dist
ifneq (,$(filter-out $(NO_SDL_GOALS),$(or $(MAKECMDGOALS),all)))
ifneq ($(shell pkg-config --exists $(SDL_PKG) && echo 1),1)
$(error $(SDL_PKG) not found by pkg-config; install it or set GLEDITOR_SDL to the other major version)
endif
endif

# The GL/GLES entry points are resolved at runtime through SDL rather than
# linked, so no GL library is needed here; `gl` is only wanted for the include
# path to GL/glcorearb.h, which the backend reads for its typedefs and enum
# values. MinGW has no gl.pc at all and puts those headers where the compiler
# already looks, so this is used when pkg-config knows it and skipped when not.
# macOS has neither: no gl.pc, and its own OpenGL.framework headers are not the
# Khronos GL/*.h layout this reads, since Apple never shipped that registry.
# The one header actually needed -- glcorearb.h, plus the khrplatform.h it
# includes -- is vendored rather than pulled from a package whose layout on
# macOS is not this project's to depend on.
GL_CFLAGS :=
# poppler-cpp's own cflags already resolve poppler core's headers (its .pc
# file's Cflags puts both -I.../poppler/cpp and -I.../poppler on one line),
# but its Libs only names -lpoppler-cpp -- core's OutputDev/PDFDoc/GfxState,
# the PDF figure extraction in text_source.cpp needs, live in libpoppler
# itself. Listed separately so pkg-config contributes -lpoppler too, not to
# add new cflags on top of what poppler-cpp already provides.
PKGS := freetype2 harfbuzz fribidi libunibreak fontconfig poppler-cpp poppler libmagic libvlc openssl spdlog $(SDL_PKG)
ifeq ($(shell pkg-config --exists gl && echo 1),1)
PKGS += gl
else ifeq ($(shell uname -s 2>/dev/null),Darwin)
GL_CFLAGS := -isystem thirdparty/opengl-registry
endif

# Vulkan backend is enabled by default if available through pkg-config,
# unless explicitly disabled with GLEDITOR_DISABLE_VULKAN=1.
ifndef GLEDITOR_DISABLE_VULKAN
ifeq ($(shell pkg-config --exists vulkan && echo 1),1)
GLEDITOR_ENABLE_VULKAN := 1
endif
endif

ifdef GLEDITOR_ENABLE_VULKAN
PKGS += vulkan
endif
# SDL_image supplies the window icon and nothing else, and is not packaged
# everywhere SDL itself is. Use it when it is present and carry on without it
# when it is not.
HAVE_SDL_IMAGE := $(shell pkg-config --exists $(SDL_IMAGE_PKG) && echo 1)
ifeq ($(HAVE_SDL_IMAGE),1)
PKGS += $(SDL_IMAGE_PKG)
endif

# src/decode_index.cpp (design/decode-index-spike.md's mechanisms, promoted
# into a real library component) needs six optional dependencies, one flag
# per format family so a build missing one still gets partial coverage: zlib
# for PNG's inflateCopy()-based checkpoints, libjpeg for restart-marker
# detection, libavformat/libavcodec/libavutil together for video and MP3
# (both go through the same FFmpeg demuxer/index API, so there is nothing to
# gain from splitting them further), libzstd for zstd's own seekable format,
# flac++ for FLAC's native SEEKTABLE metadata block, and libtiff-4 for
# TIFF's native strip/tile offset tags. Not WebP: the spike's own
# investigation found no viable partial-decode mechanism for it at all, so
# there is nothing here for a flag to gate.
HAVE_DECODE_INDEX_ZLIB := $(shell pkg-config --exists zlib && echo 1)
ifeq ($(HAVE_DECODE_INDEX_ZLIB),1)
PKGS += zlib
endif
HAVE_DECODE_INDEX_LIBJPEG := $(shell pkg-config --exists libjpeg && echo 1)
ifeq ($(HAVE_DECODE_INDEX_LIBJPEG),1)
PKGS += libjpeg
endif
DECODE_INDEX_LIBAV_PKGS := libavformat libavcodec libavutil
HAVE_DECODE_INDEX_LIBAV := $(shell pkg-config --exists $(DECODE_INDEX_LIBAV_PKGS) && echo 1)
ifeq ($(HAVE_DECODE_INDEX_LIBAV),1)
PKGS += $(DECODE_INDEX_LIBAV_PKGS)
endif
# libzstd itself is found via pkg-config like the other three, but the
# seekable *format* (ZSTD_seekable_*) is not part of the core library or any
# distro package -- its own two .c files are vendored at
# thirdparty/zstd/contrib/seekable_format instead (see .gitmodules and the
# LIB_SRCS_C block below) and compiled straight into libgleditor, gated by
# this same flag so one pkg-config check controls both halves.
HAVE_DECODE_INDEX_ZSTD := $(shell pkg-config --exists libzstd && echo 1)
ifeq ($(HAVE_DECODE_INDEX_ZSTD),1)
PKGS += libzstd
endif
# flac++'s own pkg-config file pulls in flac (the C library) transitively
# via its own Requires -- named separately here only because "flac++" is
# the package decode_index.cpp's FLAC++/*.h includes actually correspond to.
HAVE_DECODE_INDEX_FLAC := $(shell pkg-config --exists flac++ && echo 1)
ifeq ($(HAVE_DECODE_INDEX_FLAC),1)
PKGS += flac++
endif
HAVE_DECODE_INDEX_TIFF := $(shell pkg-config --exists libtiff-4 && echo 1)
ifeq ($(HAVE_DECODE_INDEX_TIFF),1)
PKGS += libtiff-4
endif
HAVE_DECODE_INDEX_GIF := $(shell pkg-config --exists giflib && echo 1 || (test -f /usr/include/gif_lib.h && echo 1))
ifeq ($(HAVE_DECODE_INDEX_GIF),1)
ifeq ($(shell pkg-config --exists giflib && echo 1),1)
PKGS += giflib
endif
endif

# src/svg_cache.cpp: static SVG display via ThorVG (thorvg-1.pc). Optional
# like every decoder above -- a build without it just cannot show SVG spans,
# the same graceful-degradation shape decode_index.cpp's own formats use.
HAVE_SVG_THORVG := $(shell pkg-config --exists thorvg-1 && echo 1)
ifeq ($(HAVE_SVG_THORVG),1)
PKGS += thorvg-1
endif

# tools/decode-index-spike.cpp only, never PKGS: nothing else links FFmpeg,
# calls zlib directly, calls libjpeg's own API, or calls libwebp (libpng and
# libjpeg both only arrive today as transitive dependencies of SDL_image;
# libwebp likewise via SDL_image, which also handles .webp). Kept out of
# the hard dependency list on purpose -- this is a standalone verification
# tool for the not-yet-load-bearing decode-index prototype
# (design/decode-index-spike.md), not a capability any shipped program
# needs, so a checkout without these dev headers still builds everything
# else exactly as before. MP3 needs no new package: libavcodec's mp3float
# decoder is already reachable through the same libavformat/libavcodec this
# file's audio/video spike already links.
DECODE_INDEX_SPIKE_PKGS := libavformat libavcodec libavutil zlib libjpeg libwebp
HAVE_DECODE_INDEX_SPIKE := $(shell pkg-config --exists $(DECODE_INDEX_SPIKE_PKGS) && echo 1)

# Every package, named individually, before anything asks for their flags.
# pkg-config is all-or-nothing: given a set where one member is missing it
# prints a complaint about that one and then returns *nothing at all* for the
# rest, so the build carries on with no include paths and fails on whichever
# header happens to come first. That names a header rather than a package, and
# the header is never the one belonging to what is actually missing. Several of
# these ship under names that differ per distribution -- and vulkan.pc comes
# from the loader rather than the headers -- so getting one wrong is an ordinary
# packaging mistake to make.
ifneq (,$(filter-out $(NO_SDL_GOALS),$(or $(MAKECMDGOALS),all)))
MISSING_PKGS := $(strip $(foreach p,$(PKGS),\
  $(if $(shell pkg-config --exists $(p) && echo 1),,$(p))))
ifneq ($(MISSING_PKGS),)
$(error pkg-config cannot find: $(MISSING_PKGS). Install the development \
packages providing them, or set GLEDITOR_DISABLE_VULKAN=1 to build without \
the Vulkan backend)
endif
endif
TEST_PKGS := gmock_main
# What the xanalogical engine is allowed to link. The point of keeping this
# list short is that the engine must not need a graphics device -- not that
# it must need nothing at all -- so OpenSSL and utility libraries are fine
# here and graphics and SDL are not.
# libtorrent is required, not optional. It is what lets a reference be fetched
# from peers rather than only from a disk here, and what signs and resolves the
# names a publisher is known by -- so a build without it produces a program
# whose documents cannot leave the machine that wrote them, which is the one
# thing this program is for. Better to fail at configure time than to ship a
# xanadoc editor that quietly cannot publish.
# OpenSSL is required for in-process Ed25519 signing and X.509 v3 device delegation.
XUDU_PKGS := libtorrent-rasterbar openssl lmdb libmagic sqlite3 libcurl spdlog libzstd libblake3 libzmq libngtcp2 libngtcp2_crypto_ossl
ifneq (,$(filter-out $(NO_SDL_GOALS),$(or $(MAKECMDGOALS),all)))
ifneq ($(shell pkg-config --exists libtorrent-rasterbar && echo 1),1)
$(error libtorrent-rasterbar was not found by pkg-config. It is required: \
install libtorrent-rasterbar-dev (Debian, Ubuntu), libtorrent-rasterbar-devel \
(Fedora), or libtorrent-rasterbar (Arch, Homebrew).)
endif
endif

# Mail evidence needs gmime-3.0 (MIME parse + draft serialization) and
# libetpan (the IMAP session); smtp_transport is curl-only and needs
# neither, so the send path survives an etpan-less build. GLEDITOR_MAIL=0
# disables both probes, =1 requires both libraries, unset probes each on
# its own -- the gated TUs compile refusing stubs (the pg_backend shape),
# so the ops exist and fail with an actionable answer.
ifneq ($(GLEDITOR_MAIL),0)
ifeq ($(shell pkg-config --exists gmime-3.0 && echo 1),1)
GLEDITOR_HAVE_GMIME := 1
endif
ifeq ($(shell pkg-config --exists libetpan && echo 1),1)
GLEDITOR_HAVE_ETPAN := 1
endif
ifeq ($(GLEDITOR_MAIL),1)
ifndef GLEDITOR_HAVE_GMIME
$(error GLEDITOR_MAIL=1 was asked for but GMime 3 was not found by \
pkg-config. Install libgmime-3.0-dev (Debian, Ubuntu), gmime30-devel \
(Fedora), gmime3 (Arch), gmime (Homebrew), or build GLEDITOR_MAIL=0.)
endif
ifndef GLEDITOR_HAVE_ETPAN
$(error GLEDITOR_MAIL=1 was asked for but libetpan was not found by \
pkg-config. Install libetpan-dev (Debian, Ubuntu), libetpan-devel (Fedora), \
or libetpan (Arch, Homebrew), or build GLEDITOR_MAIL=0.)
endif
endif
endif
ifdef GLEDITOR_HAVE_GMIME
override CXXFLAGS += -DGLEDITOR_HAVE_GMIME=1
MAIL_PKGS += gmime-3.0
endif
ifdef GLEDITOR_HAVE_ETPAN
override CXXFLAGS += -DGLEDITOR_HAVE_ETPAN=1
MAIL_PKGS += libetpan
endif
# The IMAP session needs both halves -- etpan for the connection, gmime to
# parse what it fetches -- so only the conjunction lights readImapMailbox's
# real body; everything else gates on its own library's flag.
ifneq ($(and $(GLEDITOR_HAVE_GMIME),$(GLEDITOR_HAVE_ETPAN)),)
override CXXFLAGS += -DGLEDITOR_HAVE_MAIL=1
endif
MAIL_LIBS := $(if $(MAIL_PKGS),$(shell pkg-config $(STATIC) --libs $(MAIL_PKGS)))

# Which platform this is. Up here because the accessibility block below needs
# it, and it is wanted again further down for what a shared library is called.
UNAME_S := $(shell uname -s 2>/dev/null || echo unknown)
ifneq (,$(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)))
WINDOWS := 1
# MinGW's time.h declares the POSIX gmtime_r and localtime_r only when asked
# for the thread-safe functions; the code uses them as it would on Linux.
override CXXFLAGS += -D_POSIX_THREAD_SAFE_FUNCTIONS=200112L
endif

# timegm, which the X.509 validity check turns broken-down UTC times into
# seconds with. MinGW's C library has none; the code then falls back to the
# same arithmetic done with <chrono>'s calendar.
HAVE_TIMEGM := $(shell printf '\043include <ctime>\nauto f = timegm;\n' | \
    $(REAL_CXX) $(CXXFLAGS) -fsyntax-only -x c++ - >/dev/null 2>&1 && echo 1)
ifeq ($(HAVE_TIMEGM),1)
override CXXFLAGS += -DGLEDITOR_HAVE_TIMEGM=1
endif

# -- accessibility -------------------------------------------------------------
#
# AccessKit is what reports the user interface to the platform's assistive
# technologies: UI Automation on Windows, AT-SPI on X11 and Wayland,
# NSAccessibility on macOS. What is used here is accesskit-c, its C bindings --
# one header and one library, the same as any other dependency. There is
# nothing to build: releases are
# published as archives holding an `include/` and a `lib/<os>/<arch>/`, and
# distributions that package it install a pkg-config file.
#
# Three ways to find it, in the order somebody is likely to have arranged one:
#
#   ACCESSKIT_DIR   an unpacked release, or a source tree that has been built.
#                   Named to match accesskit-c's own CMake option, so that a
#                   directory that works there works here.
#   pkg-config      what the Meson build installs, and what a distribution
#                   package will provide.
#   the system      the header where the compiler already looks.
#
# Unset asks for accessibility and settles for none: not everybody has it
# installed, and a build that stopped would be a worse answer than an editor
# that draws. Set to 1 it is required, and its absence is an error rather than
# a program that quietly cannot be used with a screen reader. Set to 0 it is
# not looked for at all, and src/a11y/platform_none.cpp is built instead --
# which answers the same interface and does nothing, so the tree is still
# assembled either way and only its destination differs.
ifneq ($(GLEDITOR_ENABLE_A11Y),0)

ifdef ACCESSKIT_DIR
# The layout an accesskit-c release unpacks to, and the one its own build
# installs into: lib/<os>/<arch>[/<toolchain>]/{static,shared}, where the
# toolchain level exists on Windows alone because a MinGW import library and an
# MSVC one are not interchangeable. Kept in step with accesskit.cmake, which is
# the authority on it.
#
# The shared library rather than the static one: this goes into a shared
# library of ours, and every distribution would rather have one copy of it on
# the system than one inside each thing that links it.
A11Y_ARCH := $(shell uname -m 2>/dev/null | $(SED) 's/^amd64$$/x86_64/;s/^aarch64$$/arm64/;s/^i.86$$/x86/')
ifdef WINDOWS
A11Y_LIBDIR := $(ACCESSKIT_DIR)/lib/windows/$(A11Y_ARCH)/mingw/shared
else ifeq ($(UNAME_S),Darwin)
A11Y_LIBDIR := $(ACCESSKIT_DIR)/lib/macos/$(A11Y_ARCH)/shared
else
A11Y_LIBDIR := $(ACCESSKIT_DIR)/lib/linux/$(A11Y_ARCH)/shared
endif
ifneq ($(wildcard $(ACCESSKIT_DIR)/include/accesskit.h),)
GLEDITOR_HAVE_A11Y := 1
A11Y_HEADER := $(ACCESSKIT_DIR)/include/accesskit.h
A11Y_CFLAGS := -I$(ACCESSKIT_DIR)/include
A11Y_LIBS   := -L$(A11Y_LIBDIR) -laccesskit
ifndef WINDOWS
# Recorded so a build tree runs without the library being installed. Windows
# has no run path: the loader looks beside the executable, which is what the
# packaging script arranges.
A11Y_LIBS   += -Wl,-rpath,$(A11Y_LIBDIR)
endif
endif
else ifeq ($(shell pkg-config --exists accesskit && echo 1),1)
GLEDITOR_HAVE_A11Y := 1
A11Y_HEADER := $(wildcard $(shell pkg-config --variable=includedir accesskit)/accesskit.h)
A11Y_CFLAGS := $(shell pkg-config $(STATIC) --cflags accesskit)
A11Y_LIBS   := $(shell pkg-config $(STATIC) --libs accesskit)
else ifneq ($(wildcard /usr/include/accesskit.h /usr/local/include/accesskit.h),)
GLEDITOR_HAVE_A11Y := 1
A11Y_HEADER := $(firstword $(wildcard /usr/include/accesskit.h /usr/local/include/accesskit.h))
A11Y_CFLAGS :=
A11Y_LIBS   := -laccesskit
endif

# accesskit-c 0.23 renamed the tree description -- `accesskit_tree` and its
# four entry points -- to `accesskit_tree_info`, to stop it being read as the
# tree of nodes it is not. Both spellings have to be buildable: no
# distribution packages accesskit-c at all, so whoever has it has whichever
# release they happened to unpack. The header itself carries no version, and a
# renamed function cannot be detected from the preprocessor, so the name is
# looked for in the header the compiler is about to read. The path is quoted
# and the test is for a positive answer: on Windows ACCESSKIT_DIR holds
# backslashes the shell would eat, grep then finds no file and prints nothing,
# and "nothing" is not "0", which once switched the newer name on for 0.22.
ifneq ($(A11Y_HEADER),)
ifeq ($(shell grep -qs accesskit_tree_info_new '$(A11Y_HEADER)' && echo 1),1)
A11Y_CFLAGS += -DGLEDITOR_ACCESSKIT_TREE_INFO=1
endif
endif

ifndef GLEDITOR_HAVE_A11Y
ifeq ($(GLEDITOR_ENABLE_A11Y),1)
$(error GLEDITOR_ENABLE_A11Y=1 was asked for but AccessKit was not found. \
Install accesskit-c -- https://github.com/AccessKit/accesskit-c -- and either \
let pkg-config find it or point ACCESSKIT_DIR at the unpacked release. Set \
GLEDITOR_ENABLE_A11Y=0 to build without reporting anything to assistive \
technologies.)
endif
endif

endif

# The version, which a release tarball has to know without a git history: every
# distribution builds from an unpacked tarball, where `git describe` prints
# nothing at all. VERSION in the tree is the fallback, and setting GLEDITOR_VERSION
# overrides both, which is what a packager does when the package version and
# the tag disagree.
FALLBACK_VERS := $(shell cat VERSION 2>/dev/null || echo 0.0.0)
ifndef GLEDITOR_VERSION
# No --always: a bare commit hash is not a version, and every packaging format
# wants to compare two of them. Without a matching tag this comes back empty
# and VERSION answers instead. The dashes git puts between the tag, the commit
# count and the hash become dots, because a dash separates upstream from
# revision in a Debian version and means nothing good in an RPM one.
GLEDITOR_VERSION := $(shell git describe --tags --match "v[0-9]*.[0-9]*.[0-9]*" HEAD 2>/dev/null | tr -d v | tr - .)
ifeq ($(GLEDITOR_VERSION),)
GLEDITOR_VERSION := $(FALLBACK_VERS)
endif
endif
VERS := $(GLEDITOR_VERSION)

# Which compiler this is, and what it will accept. -std=c++2c is clang's and
# gcc 14's spelling; gcc 13 wants c++2b and rejects the newer name outright, so
# asking beats assuming. -rtlib=compiler-rt is clang-only and gcc fails the
# link on it.
CXX_IS_CLANG := $(shell $(CXX) --version 2>/dev/null | grep -qi clang && echo 1)
STD_FLAG := $(shell $(CXX) -std=c++2c -x c++ -E - </dev/null >/dev/null 2>&1 \
	&& echo -std=c++2c || echo -std=c++2b)

# Where an installed copy lives. Only the install target compiles DATADIR in:
# a plain `make` must not let a build tree quietly read the assets of an older
# installed copy, so the search falls through to ./assets instead.
prefix ?= /usr/local
exec_prefix ?= $(prefix)
bindir ?= $(exec_prefix)/bin
libdir ?= $(exec_prefix)/lib
includedir ?= $(prefix)/include
datarootdir ?= $(prefix)/share
datadir ?= $(datarootdir)
mandir ?= $(datarootdir)/man
appdir := $(datadir)/gleditor
# Sanitizer flag sets are defined unconditionally so both the stock
# sanitize/* targets and the Stage 0 engine-and-test sanitizer targets
# (vortex-multithreading-study.md §3.6) can reference them. They are inert
# unless a sanitize target adds them to CXXFLAGS/LDFLAGS.
SANITIZE_ADDR_OPTS := -fsanitize=address,undefined,integer -fno-omit-frame-pointer -fsanitize-address-use-after-return=runtime \
	         -fsanitize-address-use-after-scope
SANITIZE_THR_OPTS := -fsanitize=thread,undefined,integer -fno-omit-frame-pointer
SANITIZE_MEM_OPTS := -fsanitize=memory,undefined,integer -fPIE -pie -fno-omit-frame-pointer \
		     -fsanitize-memory-track-origins
ifdef DEBUG
DEBUG_OPTS := -g -gembed-source -fdebug-macro -O0
PROFILE_OPTS := -fprofile-instr-generate -fcoverage-mapping -fcoverage-mcdc
else
DEBUG_OPTS := -O3 -g
endif

# Release performance variants share build/; mode and profile identity join
# the ordinary flag stamp below so switching variants cannot reuse stale code.
PERF_MODE ?= control
PERF_PROFILE ?=
PERF_PROFILE_DIGEST ?= $(if $(PERF_PROFILE),$(shell python3 tools/release_profile.py digest --path "$(PERF_PROFILE)"),none)
ifeq ($(PERF_MODE),thinlto)
ifneq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=thinlto requires Clang; use PERF_MODE=lto for the GCC portability alternative)
endif
override CXXFLAGS += -flto=thin
override LDFLAGS += -flto=thin -fuse-ld=lld
else ifeq ($(PERF_MODE),lto)
ifeq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=lto is the GCC portability alternative; use PERF_MODE=thinlto with Clang)
endif
override CXXFLAGS += -flto
override LDFLAGS += -flto
else ifeq ($(PERF_MODE),pgo-generate)
ifeq ($(CXX_IS_CLANG),1)
override CXXFLAGS += -O3 -g -fprofile-instr-generate
override LDFLAGS += -fprofile-instr-generate
else
override CXXFLAGS += -O3 -g -fprofile-generate=build/performance/gcc-profile
override LDFLAGS += -fprofile-generate=build/performance/gcc-profile
endif
else ifeq ($(PERF_MODE),thinlto-pgo-generate)
ifneq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=thinlto-pgo-generate requires Clang; use PERF_MODE=lto-pgo-generate for GCC)
endif
override CXXFLAGS += -O3 -g -flto=thin -fprofile-instr-generate
override LDFLAGS += -flto=thin -fprofile-instr-generate -fuse-ld=lld
else ifeq ($(PERF_MODE),lto-pgo-generate)
ifeq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=lto-pgo-generate is the GCC portability alternative)
endif
override CXXFLAGS += -O3 -g -flto -fprofile-generate=build/performance/gcc-profile
override LDFLAGS += -flto -fprofile-generate=build/performance/gcc-profile
else ifeq ($(PERF_MODE),pgo-use)
ifeq ($(strip $(PERF_PROFILE)),)
$(error PERF_PROFILE is required for PERF_MODE=pgo-use)
endif
ifeq ($(wildcard $(PERF_PROFILE)),)
$(error PERF_PROFILE does not exist: $(PERF_PROFILE))
endif
ifeq ($(CXX_IS_CLANG),1)
override CXXFLAGS += -O3 -g -fprofile-instr-use=$(PERF_PROFILE)
override LDFLAGS += -fprofile-instr-use=$(PERF_PROFILE)
override CXXFLAGS += -Wno-error=profile-instr-unprofiled
else
override CXXFLAGS += -O3 -g -fprofile-use=$(PERF_PROFILE)
override LDFLAGS += -fprofile-use=$(PERF_PROFILE)
endif
else ifeq ($(PERF_MODE),thinlto-pgo-use)
ifeq ($(strip $(PERF_PROFILE)),)
$(error PERF_PROFILE is required for PERF_MODE=thinlto-pgo-use)
endif
ifeq ($(wildcard $(PERF_PROFILE)),)
$(error PERF_PROFILE does not exist: $(PERF_PROFILE))
endif
ifneq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=thinlto-pgo-use requires Clang; use PERF_MODE=lto-pgo-use for GCC)
endif
override CXXFLAGS += -O3 -g -flto=thin -fprofile-instr-use=$(PERF_PROFILE)
override LDFLAGS += -flto=thin -fprofile-instr-use=$(PERF_PROFILE) -fuse-ld=lld
override CXXFLAGS += -Wno-error=profile-instr-unprofiled
else ifeq ($(PERF_MODE),lto-pgo-use)
ifeq ($(strip $(PERF_PROFILE)),)
$(error PERF_PROFILE is required for PERF_MODE=lto-pgo-use)
endif
ifeq ($(wildcard $(PERF_PROFILE)),)
$(error PERF_PROFILE does not exist: $(PERF_PROFILE))
endif
ifeq ($(CXX_IS_CLANG),1)
$(error PERF_MODE=lto-pgo-use is the GCC portability alternative)
endif
override CXXFLAGS += -flto -O3 -g -fprofile-use=$(PERF_PROFILE)
override LDFLAGS += -flto -fprofile-use=$(PERF_PROFILE)
else ifneq ($(PERF_MODE),control)
$(error Unknown PERF_MODE '$(PERF_MODE)')
endif
# -fPIC everywhere rather than only for the library's objects. A shared library
# requires it; a program does not, but compiling the two trees differently
# would mean two object directories and two sets of rules for one flag whose
# cost here is not measurable.
# INFO: -Werror added to combat a rising tide of compiler warnings that Claude/Devin/Gemini/Codex
# were letting through
# INFO: switched -Ithirdparty/** to -isystem thirdparty/** to kill all warnings coming from
# thirdparty vendored code
# INFO: added -Wno-missing-field-initializers to counteract the flag that -Wextra enables
# that causes a known warning cycle (redundant-initializer <=> missing-field-initializers
# in designated initializers) which is known safe, but the compiler doesn't know this as of (2026-09)
# INFO: added -Wno-deprecated-declarations for std::inplace_vector, which (as of 2026-09) uses
# a deprecated template
override CXXFLAGS += $(DEBUG_OPTS) $(STD_FLAG) -fPIC -Ibuild/src -Iinclude -Iapps \
-isystem thirdparty/Choreograph/src -isystem thirdparty/argparse/include \
-isystem thirdparty/merklecpp -isystem thirdparty/nontype_functional/include \
-isystem thirdparty/beman_optional/include -Werror -Wall -Wextra \
-Wno-missing-field-initializers -Wno-deprecated-declarations \
$(shell pkg-config $(STATIC) --cflags $(PKGS)) $(GL_CFLAGS)
override CXXFLAGS += -isystem thirdparty/beman_inplace_vector/include
ifeq ($(GLEDITOR_CPP26_FORCE_FALLBACK),1)
override CXXFLAGS += -DGLEDITOR_CPP26_FORCE_FALLBACK=1
endif
ifdef GLEDITOR_DATADIR
override CXXFLAGS += -DGLEDITOR_DATADIR='"$(GLEDITOR_DATADIR)"'
endif
override CXXFLAGS += -DGLEDITOR_SDL_MAJOR=$(GLEDITOR_SDL)
# glm/gtx/string_cast.hpp, which is where glm::to_string lives and which three
# files use for their startup diagnostics. GLM 1.0 refuses to compile any gtx
# header without this defined; 0.9, which is what Ubuntu still ships, does not
# ask. Defining it unconditionally satisfies both, and the distributions
# tracking GLM 1.0 -- Arch, Fedora, nixpkgs -- would otherwise all fail here.
override CXXFLAGS += -DGLM_ENABLE_EXPERIMENTAL
# Only src/a11y/platform_accesskit.cpp includes the header, but the flags are
# not per-file here and a stray include path costs nothing.
override CXXFLAGS += $(A11Y_CFLAGS)
override CXXFLAGS += $(shell pkg-config --cflags libtorrent-rasterbar)
ifdef GLEDITOR_ENABLE_VULKAN
override CXXFLAGS += -DGLEDITOR_ENABLE_VULKAN=1
endif
ifeq ($(HAVE_SDL_IMAGE),1)
override CXXFLAGS += -DGLEDITOR_HAVE_SDL_IMAGE=1
endif
ifeq ($(HAVE_DECODE_INDEX_ZLIB),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_ZLIB=1
endif
ifeq ($(HAVE_DECODE_INDEX_LIBJPEG),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_LIBJPEG=1
endif
ifeq ($(HAVE_DECODE_INDEX_LIBAV),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_LIBAV=1
endif
ifeq ($(HAVE_DECODE_INDEX_ZSTD),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_ZSTD=1
# zstd_seekable.h lives only in the vendored submodule (see .gitmodules),
# not anywhere pkg-config's own --cflags for libzstd would find.
override CXXFLAGS += -isystem thirdparty/zstd/contrib/seekable_format
endif
ifeq ($(HAVE_DECODE_INDEX_FLAC),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_FLAC=1
endif
ifeq ($(HAVE_DECODE_INDEX_TIFF),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_TIFF=1
endif
ifeq ($(HAVE_DECODE_INDEX_GIF),1)
override CXXFLAGS += -DGLEDITOR_HAVE_DECODE_INDEX_GIF=1
endif
ifeq ($(HAVE_SVG_THORVG),1)
override CXXFLAGS += -DGLEDITOR_HAVE_SVG_THORVG=1
endif
override LDFLAGS += $(DEBUG_OPTS) $(findstring $(STATIC),-static)
#ifeq ($(CXX_IS_CLANG),1)
#override LDFLAGS += -rtlib=compiler-rt
#endif
# XXX: work on this in a separate branch, get tests working again for now
#CXXFLAGS += -stdlib=libc++ -fexperimental-library
#LDFLAGS += -v -stdlib=libc++ -fexperimental-library
LIBS := $(shell pkg-config $(STATIC) --libs $(PKGS))
ifeq ($(HAVE_DECODE_INDEX_GIF),1)
ifneq ($(shell pkg-config --exists giflib && echo 1),1)
LIBS += -lgif
endif
endif
GLEDITOR_LIBS :=

# The sql lens' PostgreSQL backend (design/sql-to-zigzag.md section 7.3):
# GLEDITOR_SQL_PG=1 requires libpq, =0 disables, unset probes pkg-config.
# The compile flag picks the real half of pg_backend.cpp; without it the
# same file compiles a refusing stub so sql:pg: URIs always parse.
ifneq ($(GLEDITOR_SQL_PG),0)
ifeq ($(shell pkg-config --exists libpq && echo 1),1)
GLEDITOR_HAVE_PG := 1
PG_CFLAGS := $(shell pkg-config --cflags libpq)
PG_LIBS   := $(shell pkg-config --libs libpq)
else ifeq ($(GLEDITOR_SQL_PG),1)
$(error GLEDITOR_SQL_PG=1 was asked for but libpq was not found. \
Install it (libpq-dev / postgresql-libs) or build GLEDITOR_SQL_PG=0.)
endif
endif
ifdef GLEDITOR_HAVE_PG
override CXXFLAGS += -DGLEDITOR_HAVE_PG=1 $(PG_CFLAGS)
endif

# The journal lens' libsystemd backend (design/lens-candidates.md section
# 3.4): GLEDITOR_JOURNAL_SD=1 requires libsystemd, =0 disables, unset probes
# pkg-config -- the same probe shape as GLEDITOR_SQL_PG. The flag picks the
# real half of journal_lens.cpp; without it a refusing stub compiles so
# journal: URIs still parse.
ifneq ($(GLEDITOR_JOURNAL_SD),0)
ifeq ($(shell pkg-config --exists libsystemd && echo 1),1)
GLEDITOR_HAVE_SYSTEMD := 1
SYSTEMD_CFLAGS := $(shell pkg-config --cflags libsystemd)
SYSTEMD_LIBS   := $(shell pkg-config --libs libsystemd)
else ifeq ($(GLEDITOR_JOURNAL_SD),1)
$(error GLEDITOR_JOURNAL_SD=1 was asked for but libsystemd was not found. \
Install it (libsystemd-dev / systemd-devel) or build GLEDITOR_JOURNAL_SD=0.)
endif
endif
ifdef GLEDITOR_HAVE_SYSTEMD
override CXXFLAGS += -DGLEDITOR_HAVE_SYSTEMD=1 $(SYSTEMD_CFLAGS)
endif

NCURSES_CFLAGS := $(shell pkg-config --cflags ncursesw 2>/dev/null || echo "")
NCURSES_LIBS   := $(shell pkg-config --libs ncursesw 2>/dev/null || echo "-lncursesw")
override CXXFLAGS += $(NCURSES_CFLAGS)

XUDU_LIBS := $(shell pkg-config $(STATIC) --libs $(XUDU_PKGS)) $(PG_LIBS) $(SYSTEMD_LIBS) $(MAIL_LIBS) $(NCURSES_LIBS)
ifdef WINDOWS
# Winsock, for WSAPoll and shutdown in apps/common/xanadu/socket_compat.hpp.
XUDU_LIBS += -lws2_32
endif
# Boost.JSON, which fediverse_transport.cpp compiles in through
# boost/json/src.hpp, formats doubles with Boost.Charconv in newer Boosts
# (MSYS2's 1.93 does). Charconv isn't header-only, so where the installed
# Boost.JSON calls into it, its library is linked too, under whichever name
# the platform gives it (MSYS2 adds -mt).
BOOST_JSON_SERIALIZER := $(shell printf '\043include <boost/version.hpp>\n' | \
    $(REAL_CXX) $(CXXFLAGS) -M -x c++ - 2>/dev/null | tr ' ' '\n' | \
    $(SED) -n 's,boost/version\.hpp$$,boost/json/impl/serializer.ipp,p' | head -n 1)
ifneq ($(BOOST_JSON_SERIALIZER),)
ifneq ($(shell grep -l 'charconv::to_chars' $(BOOST_JSON_SERIALIZER) 2>/dev/null),)
BOOST_LIB_DIRS := $(patsubst -L%,%,$(filter -L%,$(LDFLAGS) $(XUDU_LIBS)))
BOOST_CHARCONV_LIBS := $(firstword $(foreach l,boost_charconv-mt boost_charconv, \
    $(foreach f,lib$(l).dll.a lib$(l).so lib$(l).dylib lib$(l).a, \
      $(if $(wildcard $(addsuffix /$(f),$(BOOST_LIB_DIRS))),-l$(l)) \
      $(if $(findstring /,$(shell $(REAL_CXX) -print-file-name=$(f))),-l$(l)))))
XUDU_LIBS += $(BOOST_CHARCONV_LIBS)
endif
endif
# Matches XUDU_PKGS because ZIGZAG_SHARED_CORE_OBJS is XUDU_CORE_OBJS: zigzag
ZIGZAG_PKGS := $(XUDU_PKGS)
ZIGZAG_LIBS := $(shell pkg-config $(STATIC) --libs $(ZIGZAG_PKGS)) $(PG_LIBS) $(SYSTEMD_LIBS) $(MAIL_LIBS) $(BOOST_CHARCONV_LIBS) $(NCURSES_LIBS)

# glslangValidator is the traditional name and glslang the current one; which
# of the two a distribution installs varies, so both are tried.
#
# command -v rather than which: `which` is a separate package that neither the
# Nix build sandbox nor a minimal Fedora container has, and its absence looked
# exactly like the compiler being absent -- an empty result either way. It is a
# shell builtin, so it is always there.
GLSLANG := $(shell command -v glslangValidator 2>/dev/null || command -v glslang 2>/dev/null)
# The Vulkan backend only compiles when Vulkan is enabled; everything else is
# backend-neutral or belongs to the GL family backend.
# -- what is a library and what is a program ----------------------------------
#
# Everything under src/ is the shared library: the render devices, the glyph
# cache, the buffer allocator, the document model and the render loop. None of
# it names a document format or an application, which is what lets more than
# one program be built on it.
#
# The programs live under apps/. `gleditor` is the plain editor -- a command
# line, a key map and an event loop over the library. `xuzz` is a second one
# that keeps a versioned hypertext and renders it with the same library. The
# library must not need either of them in order to build, and neither program
# may need the other; that is the whole of what the boundary is for.
VK_SRCS := $(shell find src/render/vulkan -name '*.cpp' 2>/dev/null)
# split out Choreograph from LIB_SRCS into its own build to prevent its warnings from being picked up
LIB_SRCS := $(filter-out $(VK_SRCS),$(shell find src/ -name '*.cpp'))
CHOREOGRAPH_SRCS := $(shell find thirdparty/Choreograph/src/ -name '*.cpp')
ifdef GLEDITOR_ENABLE_VULKAN
LIB_SRCS += $(VK_SRCS)
endif
# Exactly one end of the accessibility seam is built -- the one that talks to
# AccessKit or the one that does nothing -- since they define the same
# functions.
LIB_SRCS := $(filter-out src/a11y/platform_$(if $(GLEDITOR_HAVE_A11Y),none,accesskit).cpp,$(LIB_SRCS))
# The only vendored C (not C++) sources this tree compiles -- see the
# HAVE_DECODE_INDEX_ZSTD block above and .gitmodules' own comment on why
# zstd's seekable format is vendored rather than found via pkg-config.
# Named and gated separately from LIB_SRCS/obj, which are hardcoded to the
# .cpp extension every other source in this tree actually has.
ZSTD_SEEKABLE_DIR := thirdparty/zstd/contrib/seekable_format
ZSTD_SEEKABLE_SRCS := $(ZSTD_SEEKABLE_DIR)/zstdseek_compress.c \
                     $(ZSTD_SEEKABLE_DIR)/zstdseek_decompress.c \
                     thirdparty/zstd/lib/common/xxhash.c
# xxhash.c comes along because the seekable format's checksums call
# XXH64_*, which the vendored xxhash.h renames to ZSTD_XXH64_* (its
# XXH_NAMESPACE default) -- and the installed libzstd keeps those hidden, so
# without this the link ends in undefined ZSTD_XXH64_reset/update/digest.
# These three files' own #include "zstd.h"/"zstd_errors.h" resolve against
# thirdparty/zstd/lib rather than the system libzstd this build otherwise
# links (both are pinned to the same v1.5.7, so which one wins is not
# supposed to matter -- see .gitmodules -- but pointing them at the vendored
# copy is what makes that a documented invariant rather than an assumption
# about pkg-config's own -I ordering). lib/common holds the private
# xxhash.h/mem.h headers these two files need that installed zstd.h never
# exposes.
ZSTD_SEEKABLE_CFLAGS := -isystem thirdparty/zstd/lib -isystem thirdparty/zstd/lib/common \
                       -I$(ZSTD_SEEKABLE_DIR)
LIB_SRCS_C :=
ifeq ($(HAVE_DECODE_INDEX_ZSTD),1)
LIB_SRCS_C += $(ZSTD_SEEKABLE_SRCS)
endif
GLEDITOR_SRCS  := $(shell find apps/gleditor -name '*.cpp' 2>/dev/null)
# The engine and graphical presentations are shared under apps/common/.
COMMON_XANADU_SRCS := $(shell find apps/common/xanadu -name '*.cpp' 2>/dev/null)
# The vagent native-extension supervisor is Linux code (memfd_create, pipe2,
# sealed shared memory), and the vagent cluster code speaks POSIX sockets and
# file descriptors. Only the vagent and vagent-native-host tools use
# them, so platforms that cannot build them leave them out of the core.
ifneq ($(UNAME_S),Linux)
COMMON_XANADU_SRCS := $(filter-out apps/common/xanadu/vagent/native/%,$(COMMON_XANADU_SRCS))
endif
ifdef WINDOWS
COMMON_XANADU_SRCS := $(filter-out apps/common/xanadu/vagent/cluster/%,$(COMMON_XANADU_SRCS))
endif
COMMON_UI_SRCS     := $(shell find apps/common/ui -name '*.cpp' 2>/dev/null)
XUDU_CORE_SRCS := $(COMMON_XANADU_SRCS)
XUZZ_SRCS      := $(shell find apps/xuzz -name '*.cpp' 2>/dev/null)
LIB_TEST_SRCS  := $(shell find tests/lib -name '*.cpp' 2>/dev/null)
ZIGZAG_TEST_SRCS := $(shell find tests/zigzag -name '*.cpp' 2>/dev/null)
XUZZ_TEST_SRCS := $(shell find tests/xuzz -name '*.cpp' 2>/dev/null)
# Mail tests exercise the real libraries; under the refusing-stub builds the
# behaviors they pin (draft bytes, parsed messages, live session failures)
# are exactly the ones that are off, so they drop with their libraries.
ifndef GLEDITOR_HAVE_GMIME
XUZZ_TEST_SRCS := $(filter-out tests/xuzz/evidence_mime_test.cpp \
                  tests/xuzz/evidence_mail_draft_test.cpp \
                  tests/xuzz/evidence_smtp_transport_test.cpp \
                  tests/xuzz/effect_communications_test.cpp,$(XUZZ_TEST_SRCS))
endif
ifndef GLEDITOR_HAVE_MAIL
XUZZ_TEST_SRCS := $(filter-out tests/xuzz/evidence_imap_transport_test.cpp \
                  tests/xuzz/evidence_mail_controller_test.cpp,$(XUZZ_TEST_SRCS))
endif

OBJDIR := build/
obj = $(addprefix $(OBJDIR)/,$(patsubst %.cpp,%.o,$(1)))
objc = $(addprefix $(OBJDIR)/,$(patsubst %.c,%.o,$(1)))
CHOREOGRAPH_OBJS := $(call obj,$(CHOREOGRAPH_SRCS))
LIB_OBJS        := $(call obj,$(LIB_SRCS)) $(call objc,$(LIB_SRCS_C)) $(CHOREOGRAPH_OBJS)
GLEDITOR_OBJS   := $(call obj,$(GLEDITOR_SRCS))
COMMON_XANADU_OBJS := $(call obj,$(COMMON_XANADU_SRCS))
COMMON_UI_OBJS     := $(call obj,$(COMMON_UI_SRCS))
COMMON_UI_TUI_SRCS := $(shell find apps/common/ui/tui -name '*.cpp' 2>/dev/null)
COMMON_UI_TUI_OBJS := $(call obj,$(COMMON_UI_TUI_SRCS))
# The vagent TUI (common/ui/tui/vagent) draws through common/ui/tui, so every
# core link carries it.
XUDU_CORE_OBJS  := $(COMMON_XANADU_OBJS) $(COMMON_UI_TUI_OBJS)
# The rest of common/ui, for links that already carry XUDU_CORE_OBJS: naming
# the terminal objects twice on one link line defines every symbol in them
# twice.
COMMON_UI_NON_TUI_OBJS := $(filter-out $(COMMON_UI_TUI_OBJS),$(COMMON_UI_OBJS))
XUZZ_OBJS       := $(call obj,$(XUZZ_SRCS))
# One refusal to run without the XDG redirect, shared by all three binaries.
TEST_SUPPORT_SRCS := tests/support/xdg_guard.cpp tests/support/scratch_dir.cpp
LIB_TEST_SRCS    += $(TEST_SUPPORT_SRCS)
ZIGZAG_TEST_SRCS += $(TEST_SUPPORT_SRCS)
XUZZ_TEST_SRCS   += $(TEST_SUPPORT_SRCS)
# The VAgent language fuzzer: its programs, its model and its checks, which
# xuzz_test and vagent-fuzz share.
VAGENT_LANGUAGE_SRCS := $(addprefix tests/fuzz/,vagent_language.cpp vagent_language_model.cpp vagent_language_check.cpp vagent_language_found.cpp)
XUZZ_TEST_SRCS   += $(VAGENT_LANGUAGE_SRCS)
VAGENT_FUZZ_OBJS := $(call obj,tools/vagent-fuzz.cpp $(VAGENT_LANGUAGE_SRCS))
LIB_TEST_OBJS   := $(call obj,$(LIB_TEST_SRCS))
ZIGZAG_TEST_OBJS := $(call obj,$(ZIGZAG_TEST_SRCS))
XUZZ_TEST_OBJS  := $(call obj,$(XUZZ_TEST_SRCS))
XUDU_TEST_OBJS  := $(XUZZ_TEST_OBJS)
SWARM_PEER_OBJS := $(call obj,tools/xudu-swarm-peer.cpp)
UI_TEXT_BASELINE_OBJS := $(call obj,tools/ui-text-baseline.cpp)
VQL_RANK_BENCH_OBJS := $(call obj,tools/vql-rank-benchmark.cpp)
PERF_PROBE_OBJS := $(call obj,tools/performance-probe.cpp)
PERF_PROBE_COUNT_OBJ := $(OBJDIR)/tools/performance-probe-counts.o
PERF_PROBE_COUNT_CXXFLAGS := $(filter-out -fprofile-instr-generate -fprofile-instr-use=% -fprofile-generate% -fprofile-use%,$(CXXFLAGS))
VQL_SHAPE_PROBE_OBJS := $(call obj,tools/vql-shape-probe.cpp)
LINK_STRESS_OBJS := $(call obj,tools/render-link-stress.cpp)
VQUERYC_SRCS    := $(shell find apps/vqueryc -name '*.cpp' 2>/dev/null)
VQUERYC_OBJS    := $(call obj,$(VQUERYC_SRCS))
VQUERY_SRCS     := $(shell find apps/vquery -name '*.cpp' 2>/dev/null)
VQUERY_OBJS     := $(call obj,$(VQUERY_SRCS))
VPROLOG_SRCS    := $(shell find apps/vprolog -name '*.cpp' 2>/dev/null)
VPROLOG_OBJS    := $(call obj,$(VPROLOG_SRCS))
VLACE_SRCS      := $(shell find apps/vlace -name '*.cpp' 2>/dev/null)
VLACE_OBJS      := $(call obj,$(VLACE_SRCS))
VLACEC_SRCS     := $(shell find apps/vlacec -name '*.cpp' 2>/dev/null)
VLACEC_OBJS     := $(call obj,$(VLACEC_SRCS))
VPLC_SRCS       := $(shell find apps/vplc -name '*.cpp' 2>/dev/null)
VPLC_OBJS       := $(call obj,$(VPLC_SRCS))
VPL_SRCS        := $(shell find apps/vpl -name '*.cpp' 2>/dev/null)
VPL_OBJS        := $(call obj,$(VPL_SRCS))
VICON_SRCS      := $(shell find apps/vicon -name '*.cpp' 2>/dev/null)
VICON_OBJS      := $(call obj,$(VICON_SRCS))
VICONC_SRCS     := $(shell find apps/viconc -name '*.cpp' 2>/dev/null)
VICONC_OBJS     := $(call obj,$(VICONC_SRCS))
VORTEX_SRCS     := $(shell find apps/vortex -name '*.cpp' 2>/dev/null)
VORTEX_OBJS     := $(call obj,$(VORTEX_SRCS))
VORTEXC_SRCS    := $(shell find apps/vortexc -name '*.cpp' 2>/dev/null)
VORTEXC_OBJS    := $(call obj,$(VORTEXC_SRCS))
VAGENT_SRCS     := $(shell find apps/vagent -name '*.cpp' 2>/dev/null)
VAGENT_OBJS     := $(call obj,$(VAGENT_SRCS))
VAGENT_NATIVE_HOST_SRCS := $(shell find apps/vagent-native-host -name '*.cpp' 2>/dev/null)
VAGENT_NATIVE_HOST_OBJS := $(call obj,$(VAGENT_NATIVE_HOST_SRCS))
VAGENT_NATIVE_HOST_LIB_OBJS := $(call obj,apps/vagent-native-host/sandbox_linux.cpp apps/vagent-native-host/loader.cpp)
VAGENT_FRONTEND_SRCS := $(addprefix apps/common/xanadu/vagent/,token.cpp lexer.cpp parser.cpp checker.cpp cell_path.cpp code_path.cpp resolve.cpp frontend.cpp ast_clone.cpp expand.cpp) \
    $(addprefix apps/common/xanadu/vql/,lexer.cpp parser.cpp) \
    apps/common/xanadu/scanner_base.cpp
VAGENT_FRONTEND_OBJS := $(call obj,$(VAGENT_FRONTEND_SRCS))
VAGENT_FRONTEND_TEST_SRCS := $(addprefix tests/xuzz/,vagent_lexer_test.cpp vagent_parser_test.cpp vagent_checker_test.cpp vagent_guide_test.cpp vagent_code_path_test.cpp vagent_expand_test.cpp)
VAGENT_FRONTEND_TEST_OBJS := $(call obj,$(VAGENT_FRONTEND_TEST_SRCS))
VAGENT_SYNTAX_TEST_OBJS := $(call obj,tests/xuzz/vagent_lexer_test.cpp tests/xuzz/vagent_parser_test.cpp)
VAGENT_SYNTAX_OBJS := $(call obj,apps/common/xanadu/vagent/token.cpp apps/common/xanadu/vagent/lexer.cpp apps/common/xanadu/vagent/parser.cpp apps/common/xanadu/vagent/ast_clone.cpp)
VAGENT_RUNTIME_TEST_OBJS := $(call obj,tests/xuzz/vortex_scoped_evaluation_test.cpp tests/xuzz/vagent_epistemic_math_test.cpp tests/xuzz/vortex_stdlib_epistemic_score_test.cpp tests/xuzz/vortex_stdlib_epistemic_pool_test.cpp tests/xuzz/vortex_logic_test.cpp tests/xuzz/vortex_core_test.cpp tests/xuzz/arena_manifold_test.cpp tests/xuzz/transport_and_or_parallel_test.cpp tests/xuzz/mesh_vortex_artifact_test.cpp)
# This suite isolates shared VM prerequisites while frontend/lowering evolves.
VAGENT_RUNTIME_CORE_OBJS := $(filter-out $(call obj,$(shell find apps/common/xanadu/vagent -name '*.cpp' 2>/dev/null)),$(XUDU_CORE_OBJS))
SPIKE_SRCS      := $(shell find tools/spikes -name '*.cpp' 2>/dev/null)
SPIKE_OBJS      := $(call obj,$(SPIKE_SRCS))

# What a shared library is called, and how a program finds it, differ enough
# between the two targets that both are spelled out rather than guessed at.
#
# On ELF the real name carries the ABI version and the linker name does not:
# `-lgleditor` finds the second, which is a symlink to the first, and a program
# records the first in its DT_NEEDED. That is what lets an incompatible library
# be installed beside this one rather than over it.
#
# Windows has no soname and no symlink. The DLL is what is loaded, an import
# library produced by the same link is what a program links against, and the
# loader searches the executable's own directory -- so there is nothing for a
# run path to do.
SOVERSION := 0

ifdef WINDOWS
LIBNAME     := libgleditor.dll
LIBREAL     := $(OBJDIR)/$(LIBNAME)
LIBLINK     := $(OBJDIR)/libgleditor.dll.a
LIB_LINKARG := -Wl,--out-implib,$(LIBLINK)
RPATH_FLAGS :=
else ifeq ($(UNAME_S),Darwin)
# Mach-O has no soname; -install_name plays the same role, read by the
# dynamic linker at load time rather than encoded in the file name. The
# ABI version still goes in the file name, just before the extension instead
# of after it -- libgleditor.0.dylib rather than libgleditor.so.0 -- which is
# the convention every other dylib on the system follows. clang's driver
# treats -shared as -dynamiclib on Darwin, so the link recipe itself needs no
# platform test; only the flags gathered here do.
LIBNAME     := libgleditor.dylib
LIBREAL     := $(OBJDIR)/libgleditor.$(SOVERSION).dylib
LIBLINK     := $(OBJDIR)/$(LIBNAME)
LIB_LINKARG := -install_name $(libdir)/libgleditor.$(SOVERSION).dylib
# @loader_path is dyld's name for the same thing $ORIGIN is on ELF: the
# directory holding whatever is doing the loading, resolved at run time.
RPATH_FLAGS := -Wl,-rpath,@loader_path
ifeq (,$(filter /usr/% /lib /lib64,$(libdir)))
RPATH_FLAGS += -Wl,-rpath,$(libdir)
endif
else
LIBNAME     := libgleditor.so
LIBREAL     := $(OBJDIR)/$(LIBNAME).$(SOVERSION)
LIBLINK     := $(OBJDIR)/$(LIBNAME)
LIB_LINKARG := -Wl,-soname,$(LIBNAME).$(SOVERSION)
# A program finds the library beside itself, which is what lets one run out of
# build/ with no LD_LIBRARY_PATH. $$ORIGIN reaches the shell as a literal, so
# it stays a run-time lookup rather than a path resolved at link time.
RPATH_FLAGS := -Wl,-rpath,'$$ORIGIN'
# The install directory is recorded as well, but only when the dynamic linker
# would not find it anyway. Under a custom prefix that is the difference
# between a program that starts and one that does not; under /usr it is at best
# noise, and Fedora's check-rpaths fails the package build outright on a
# runpath naming /usr/local/lib. Anything under /usr, and /lib and /lib64
# themselves, count as somewhere the linker already looks -- which covers
# Debian's multiarch directory without naming it.
ifeq (,$(filter /usr/% /lib /lib64,$(libdir)))
RPATH_FLAGS += -Wl,-rpath,$(libdir)
endif
endif

ALL_OBJS := $(sort $(LIB_OBJS) $(GLEDITOR_OBJS) $(XUDU_CORE_OBJS) $(XUZZ_OBJS) \
	$(ZIGZAG_CORE_OBJS) $(ZIGZAG_TEST_OBJS) $(COMMON_UI_OBJS) \
	$(LIB_TEST_OBJS) $(XUDU_TEST_OBJS) $(XUZZ_TEST_OBJS) $(SWARM_PEER_OBJS) \
	$(GENERATE_SAMPLE_XANADOCS_OBJS) $(VQUERYC_OBJS) $(VQUERY_OBJS) $(VPROLOG_OBJS) $(VPLC_OBJS) $(VPL_OBJS) $(VLACE_OBJS) $(VLACEC_OBJS) $(VICON_OBJS) $(VICONC_OBJS) $(VORTEX_OBJS) $(VORTEXC_OBJS) $(VAGENT_OBJS) $(VAGENT_NATIVE_HOST_OBJS) \
	$(UI_TEXT_BASELINE_OBJS) $(VQL_RANK_BENCH_OBJS) $(PERF_PROBE_OBJS) \
	$(PERF_PROBE_COUNT_OBJ) $(LINK_STRESS_OBJS) $(SPIKE_OBJS) $(VAGENT_FUZZ_OBJS))
ALL_OBJ_DIRS := $(sort $(OBJDIR)/ $(OBJDIR)/tmp/ $(dir $(ALL_OBJS)))
DEPS := $(sort $(patsubst %.o,%.dep,$(ALL_OBJS)))
JFILES := $(sort $(patsubst %.o,%.j,$(ALL_OBJS)))

ifneq ($(LANDLOCKMAKE_VERSION),)
.STRICT = 1
.UNVEIL = \
	rwcx:$(OBJDIR)/ \
	rwcx:$(OBJDIR)/src/ \
	rwcx:$(OBJDIR)/tmp/ \
	rx:thirdparty/ \
	include/ src/ apps/ tests/ \
	rw:/dev/null \
	rx:/usr/bin/ \
	rx:/usr/include/ \
	$(shell pkg-config $(STATIC) --cflags-only-I $(PKGS) $(TEST_PKGS) | $(SED) 's/ *-I\([^ ]*\)/\1\n/g')

.PLEDGE = exec proc prot_exec stdio rpath wpath cpath

endif

.FEATURES = output-sync


# Every portable shader body gets a compiled SPIR-V counterpart -- derived from
# the .glsl sources on disk rather than hand-listed, so a new shader (or one
# that quietly stopped being listed, as image.vert/frag.glsl once did here)
# cannot go stale by being absent from this variable. See the comment above
# the assets/shaders/vulkan/%.spv pattern rule below for how a single file
# gets compiled.
GLSL_SOURCES := $(wildcard assets/shaders/*.glsl)
SPIRV := $(patsubst assets/shaders/%.glsl,assets/shaders/vulkan/%.spv,$(GLSL_SOURCES))

all: lib gleditor xudu xuzz zigzag store-dump xudu-dump vqueryc vquery vprolog vplc vpl vlace vlacec vicon viconc vortex vortexc vagent vagent-native-host gleditor_test xuzz_test xudu_test zigzag_test $(OBJDIR)/compile_commands.json
ifdef GLEDITOR_ENABLE_VULKAN
all: shaders
endif

# Native source adapters share curl's bounded connection and TLS support.
EVIDENCE_CURL_ADAPTERS := capture fediverse_transport irc_transport mail_transport smtp_transport
$(foreach adapter,$(EVIDENCE_CURL_ADAPTERS),$(addprefix $(OBJDIR)/apps/common/xanadu/evidence/$(adapter),.o .j .dep)): private CXXFLAGS += $(shell pkg-config --cflags libcurl)
$(foreach test,evidence_imap_transport_test evidence_smtp_transport_test,$(addprefix $(OBJDIR)/tests/xuzz/$(test),.o .j .dep)): private CXXFLAGS += $(shell pkg-config --cflags libcurl)
ifdef GLEDITOR_HAVE_ETPAN
$(addprefix $(OBJDIR)/apps/common/xanadu/evidence/mail_transport,.o .j .dep): private CXXFLAGS += $(shell pkg-config --cflags libetpan)
endif
EVIDENCE_GMIME_ADAPTERS := mime mail_draft
ifdef GLEDITOR_HAVE_GMIME
$(addprefix $(OBJDIR)/tests/xuzz/evidence_mail_draft_test,.o .j .dep): private CXXFLAGS += $(shell pkg-config --cflags gmime-3.0)
$(foreach adapter,$(EVIDENCE_GMIME_ADAPTERS),$(addprefix $(OBJDIR)/apps/common/xanadu/evidence/$(adapter),.o .j .dep)): private CXXFLAGS += $(shell pkg-config --cflags gmime-3.0)
endif

# P19 I4-D1 §5.1: prohibit FMA contraction on Vortex IEEE binary64 math and
# epistemic scoring translation units; pass committed vector file path to tests.
$(addprefix $(OBJDIR)/apps/common/xanadu/vortex/vortex_vm,.o .j .dep): private CXXFLAGS += -ffp-contract=off
$(addprefix $(OBJDIR)/apps/common/xanadu/vortex/vortex_stdlib_epistemic_score,.o .j .dep): private CXXFLAGS += -ffp-contract=off
$(addprefix $(OBJDIR)/apps/common/xanadu/vortex/vortex_stdlib_epistemic_pool,.o .j .dep): private CXXFLAGS += -ffp-contract=off
$(addprefix $(OBJDIR)/tests/xuzz/vortex_stdlib_epistemic_score_test,.o .j .dep): private CXXFLAGS += -ffp-contract=off -DVAGENT_EPISTEMIC_VECTORS_PATH='"$(CURDIR)/tests/samples/vagent/epistemic_vectors.tsv"'
$(addprefix $(OBJDIR)/tests/xuzz/vortex_stdlib_epistemic_pool_test,.o .j .dep): private CXXFLAGS += -ffp-contract=off -DVAGENT_EPISTEMIC_VECTORS_PATH='"$(CURDIR)/tests/samples/vagent/epistemic_vectors.tsv"'

# cannot unveil a nonexistant directory, have to remove the sandbox for
# just the directory creation
$(ALL_OBJ_DIRS): private .UNSANDBOXED = 1
$(ALL_OBJ_DIRS):
	[ -d "$@" ] || $(MKDIR) -p "$@"

$(CHOREOGRAPH_OBJS): CXXFLAGS := $(filter-out -Werror, $(CXXFLAGS))

$(ALL_OBJS): | $(ALL_OBJ_DIRS)
$(DEPS) $(JFILES) $(OBJDIR)/src/config.h: | $(ALL_OBJ_DIRS)
$(LIB_TEST_OBJS) $(XUDU_TEST_OBJS) $(ZIGZAG_TEST_OBJS) $(XUZZ_TEST_OBJS): CXXFLAGS += $(shell pkg-config $(STATIC) --cflags $(TEST_PKGS))

ifeq (,$(filter clean,$(MAKECMDGOALS)))
MKCFG = $(SED) 's/\@\@VERS\@\@/$(VERS)/'
# cmd ... | read var is the only way to mimic subshells in cocmd
# only supported elsewhere in zsh and possibly ksh
ifeq ($(findstring cocmd,$(SHELL)),cocmd)
$(OBJDIR)/src/config.h: src/config.h.in $(VERS)
	@$(MKCFG) $< | read cfg; \
	[ -e $@ ] && cat $@ | read origCfg; \
	[ "$$cfg" = "$$origCfg" ] || \
	echo $$cfg > $@
else
$(OBJDIR)/src/config.h: src/config.h.in $(VERS)
	@[ "`$(MKCFG) $< | $(CKSUM)`" = "`cat $@ 2>/dev/null | $(CKSUM)`" ] || \
	$(MKCFG) $< > $@
endif
.PHONY: $(VERS)
endif

# Object files do not otherwise depend on the flags they were compiled with, so
# toggling GLEDITOR_ENABLE_VULKAN or DEBUG left stale objects behind and the
# resulting binary silently disagreed with the build that was asked for.
# Recording the flags in a stamp file makes every object depend on them.
FLAGSTAMP := $(OBJDIR)/.buildflags
.PHONY: FORCE
FORCE:
$(FLAGSTAMP): FORCE | $(OBJDIR)/
	@sig='$(CXXFLAGS) $(LDFLAGS) PERF_MODE=$(PERF_MODE) PERF_PROFILE_DIGEST=$(PERF_PROFILE_DIGEST) COMPILER=$(shell $(REAL_CXX) --version 2>/dev/null | head -1) TARGET=$(shell $(REAL_CXX) -dumpmachine 2>/dev/null)'; 	[ "`cat $@ 2>/dev/null`" = "$$sig" ] || printf '%s' "$$sig" > $@
$(ALL_OBJS): $(FLAGSTAMP)

$(OBJDIR)/apps/gleditor/main.o $(OBJDIR)/apps/gleditor/main.dep: $(OBJDIR)/src/config.h
$(OBJDIR)/apps/xuzz/main.o $(OBJDIR)/apps/xuzz/main.dep: $(OBJDIR)/src/config.h

# The compiler stages written in VAgent go into every program that compiles
# VAgent, so that one works from any folder.
VAGENT_STAGES := $(sort $(wildcard apps/common/xanadu/vagent/stdlib/*.vagent))
$(OBJDIR)/src/vagent_stages.inc: tools/vagent-stages.sh $(VAGENT_STAGES) | $(ALL_OBJ_DIRS)
	@tools/vagent-stages.sh $@ $(VAGENT_STAGES)
$(addprefix $(OBJDIR)/apps/common/xanadu/vagent/inlang_stage,.o .j .dep): $(OBJDIR)/src/vagent_stages.inc

# The SPIR-V the Vulkan backend loads is produced from the same portable shader
# bodies the GL backends compile at runtime, and through the same preamble
# generator, so the two forms cannot drift apart.
shader_assemble: $(OBJDIR)/shader_assemble
.PHONY: shader_assemble

$(OBJDIR)/shader_assemble: tools/shader_assemble.cpp src/render/shader_source.cpp src/render/backend.cpp $(FLAGSTAMP) | $(OBJDIR)/
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter %.cpp,$^)

assets/shaders/vulkan/%.spv: assets/shaders/%.glsl $(OBJDIR)/shader_assemble
	@[ -n "$(GLSLANG)" ] || { echo "neither glslangValidator nor glslang found on PATH; install glslang-tools (Debian) or glslang (Fedora, Arch)" >&2; exit 1; }
	@$(MKDIR) -p assets/shaders/vulkan $(OBJDIR)/shaders
	$(OBJDIR)/shader_assemble vulkan $(word 2,$(subst ., ,$(notdir $<))) $< $(OBJDIR)/shaders/$(notdir $<)
	$(GLSLANG) -V --target-env vulkan1.0 -S $(word 2,$(subst ., ,$(notdir $<))) $(OBJDIR)/shaders/$(notdir $<) -o $@

shaders: $(SPIRV)
.PHONY: shaders

.PHONY: perf-pgo-generate perf-pgo-train perf-pgo-merge perf-release
perf-pgo-generate:
	tools/release-profile.sh generate --mode thinlto-pgo
perf-pgo-train:
	tools/release-profile.sh train --mode thinlto-pgo
perf-pgo-merge:
	tools/release-profile.sh merge --mode thinlto-pgo
perf-release:
	tools/release-profile.sh release --mode thinlto-pgo

# Read-only flag expansion used by the profile driver to verify that compiler
# and installed-feature inputs still match before a stage changes build mode.
.PHONY: perf-print-flags
perf-print-flags:
	$(info __PERF_FLAGS_BEGIN__)
	$(info $(CXXFLAGS))
	$(info $(LDFLAGS))
	$(info __PERF_FLAGS_END__)
	@:

# -- the library --------------------------------------------------------------

lib: $(LIBLINK)
.PHONY: lib

# Libraries after the objects that need them. GNU ld resolves left to right, so
# the other order only ever worked because clang's linker is forgiving about
# it; gcc with link-time optimisation, which is what Debian builds with,
# reported every library symbol as undefined.
$(LIBREAL): $(LIB_OBJS)
	$(CXX) $(LDFLAGS) -shared $(LIB_LINKARG) -o $@ $^ $(LIBS) $(A11Y_LIBS)

ifdef WINDOWS
# The import library falls out of the link above, so asking for it is asking
# for the DLL and there is nothing further to do.
$(LIBLINK): $(LIBREAL)
	@:
else
$(LIBLINK): $(LIBREAL)
	ln -sf $(notdir $(LIBREAL)) $@
endif

APP_LDFLAGS = -L$(OBJDIR) -lgleditor $(RPATH_FLAGS)

# -- the programs -------------------------------------------------------------

gleditor: $(OBJDIR)/gleditor
$(OBJDIR)/gleditor: $(GLEDITOR_OBJS) $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(GLEDITOR_OBJS) $(APP_LDFLAGS) $(LIBS) $(GLEDITOR_LIBS)
.PHONY: gleditor

xudu: $(OBJDIR)/xudu
$(OBJDIR)/xudu: $(OBJDIR)/xuzz
	rm -f $@ && ln -sf xuzz $@
.PHONY: xudu

xuzz: $(OBJDIR)/xuzz
$(OBJDIR)/xuzz: $(XUZZ_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_NON_TUI_OBJS) $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(XUZZ_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_NON_TUI_OBJS) \
	  $(APP_LDFLAGS) $(LIBS) $(XUDU_LIBS)
.PHONY: xuzz

ZIGZAG_SHARED_CORE_OBJS := $(COMMON_XANADU_OBJS)


zigzag: $(OBJDIR)/zigzag
$(OBJDIR)/zigzag: $(OBJDIR)/xuzz
	rm -f $@ && ln -sf xuzz $@
.PHONY: zigzag

sanitize/address: CXXFLAGS += $(SANITIZE_ADDR_OPTS)
sanitize/address: LDFLAGS += $(SANITIZE_ADDR_OPTS)
sanitize/address: gleditor

sanitize/address/run: sanitize/address
	ASAN_OPTIONS=check_initialization_order=1:detect_leaks=1:strict_string_checks=1 $(OBJDIR)/gleditor

sanitize/thread: CXXFLAGS += $(SANITIZE_THR_OPTS)
sanitize/thread: LDFLAGS += $(SANITIZE_THR_OPTS)
sanitize/thread: gleditor

sanitize/thread/run: sanitize/thread
	TSAN_OPTIONS=second_deadlock_stack=1:detect_leaks=1:strict_string_checks=1 $(OBJDIR)/gleditor

# Only use if your entire library chain has been compiled with MSAN
# otherwise it will generate a neverending wave of false positives from SDL/stdlib
sanitize/memory: CXXFLAGS += $(SANITIZE_MEM_OPTS)
sanitize/memory: LDFLAGS += $(SANITIZE_MEM_OPTS)
sanitize/memory: gleditor

sanitize/memory/run: sanitize/memory
	MSAN_OPTIONS=check_initialization_order=1:detect_leaks=1:strict_string_checks=1 $(OBJDIR)/gleditor

# -- Stage 0 engine-and-test sanitizer targets --------------------------------
# vortex-multithreading-study.md §3.6: the stock sanitize/address and
# sanitize/thread targets build only `gleditor`, which by AGENTS.md design
# links no Xanadu or Vortex code, so they instrument zero lines of the engine.
# These targets apply the same SANITIZE_*_OPTS flag macros to the engine
# objects and the xudu_test / zigzag_test binaries, which do exercise
# vortex_vm, arena_manifold, vlog and the frontends. Use /run to build and
# execute the engine suites under the sanitizer single-threaded.
.PHONY: sanitize/engine-address sanitize/engine-address/run \
        sanitize/engine-thread sanitize/engine-thread/run

sanitize/engine-address: CXXFLAGS += $(SANITIZE_ADDR_OPTS)
sanitize/engine-address: LDFLAGS += $(SANITIZE_ADDR_OPTS)
sanitize/engine-address: xuzz_test zigzag_test

sanitize/engine-address/run: sanitize/engine-address
	ASAN_OPTIONS=check_initialization_order=1:detect_leaks=1:strict_string_checks=1 \
	  $(OBJDIR)/xuzz_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
	ASAN_OPTIONS=check_initialization_order=1:detect_leaks=1:strict_string_checks=1 \
	  $(OBJDIR)/zigzag_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

sanitize/engine-thread: CXXFLAGS += $(SANITIZE_THR_OPTS)
sanitize/engine-thread: LDFLAGS += $(SANITIZE_THR_OPTS)
sanitize/engine-thread: xuzz_test zigzag_test

sanitize/engine-thread/run: sanitize/engine-thread
	TSAN_OPTIONS=second_deadlock_stack=1 \
	  $(OBJDIR)/xuzz_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
	TSAN_OPTIONS=second_deadlock_stack=1 \
	  $(OBJDIR)/zigzag_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')


.PHONY: gleditor_test xanadu_test xudu_test xuzz_test zigzag_test
TEST_LIBS = $(shell pkg-config $(STATIC) --libs $(TEST_PKGS))

# The library's own tests, linked against the library the programs link
# against: testing a separately compiled copy of the sources would not notice a
# symbol that failed to be exported.
gleditor_test: $(OBJDIR)/gleditor_test
$(OBJDIR)/gleditor_test: $(LIB_TEST_OBJS) $(OBJDIR)/apps/gleditor/editor_config.o $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(LIB_TEST_OBJS) $(OBJDIR)/apps/gleditor/editor_config.o $(APP_LDFLAGS) $(LIBS) $(GLEDITOR_LIBS) $(TEST_LIBS)

# The xanalogical engine's tests link the engine and not the library, so they
# run without a graphics device. That is the boundary being checked rather than
# merely asserted: if a rule about versions, links or content addresses ever
# needed a renderer, this would stop linking. Focus arbitration is also
# device-independent and is shared with the modal adapter contract tests.
xanadu_test: $(OBJDIR)/xanadu_test
$(OBJDIR)/xanadu_test: $(OBJDIR)/xuzz_test
	ln -sf xuzz_test $@

# Programs the suites run as child processes (the E2E tests look for them
# under build/), so a fresh checkout's `make test` builds them rather than
# failing with "binary not found". xuzz_test also lists them as order-only
# prerequisites, so running it directly after making it never hits a missing
# program, and a rebuilt program does not relink the test.
TEST_PROGRAMS := $(addprefix $(OBJDIR)/,gleditor xudu xuzz zigzag xudu-dump \
	xudu-swarm-peer vql-rank-benchmark vquery vqueryc vpl vplc vprolog vlace vlacec vicon viconc vortex vortexc vagent)

xuzz_test: $(OBJDIR)/xuzz_test
# lens_file_picker.o, vortex_host.o, vortex_stdlib_ui.o and xuzz_stdlib.o sit
# with the UI and application sources (a FocusScope, the composition root over
# the front ends, and the module catalogs the host and xuzz install), but all
# are deliberately engine-only at link time -- no renderer, no Canvas -- so the
# headless xuzz_test can drive them.
$(OBJDIR)/xuzz_test: $(XUZZ_TEST_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o $(OBJDIR)/apps/common/ui/lens_file_picker.o $(OBJDIR)/apps/common/ui/vortex_host.o $(OBJDIR)/apps/common/ui/vortex_stdlib_ui.o $(OBJDIR)/apps/xuzz/xuzz_stdlib.o $(COMMON_UI_TUI_OBJS) $(VAGENT_NATIVE_HOST_LIB_OBJS) | $(TEST_PROGRAMS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS) -lseccomp -ldl

xudu_test: $(OBJDIR)/xudu_test
$(OBJDIR)/xudu_test: $(OBJDIR)/xuzz_test
	ln -sf xuzz_test $@

zigzag_test: $(OBJDIR)/zigzag_test
$(OBJDIR)/zigzag_test: $(ZIGZAG_TEST_OBJS) $(ZIGZAG_SHARED_CORE_OBJS) $(COMMON_UI_OBJS) $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $^ $(APP_LDFLAGS) $(LIBS) $(ZIGZAG_LIBS) $(TEST_LIBS)


# Fuzzing needs its own copy of the engine, built with the sanitizers. Linking
# the ordinary $(XUDU_CORE_OBJS) -- which is what these targets used to do --
# leaves every function the harness actually exercises uninstrumented, so
# libFuzzer sees coverage only from whatever inlines into the harness itself
# and has nothing to steer by: it degenerates into throwing random bytes at
# the decoders. ASan and UBSan still fire, which is why the old shape looked
# like it worked, but the coverage-guided part was not happening.
FUZZ_OBJDIR   := $(OBJDIR)/fuzz
FUZZ_FLAGS    := -fsanitize=fuzzer-no-link,address,undefined
FUZZ_CORE_OBJS := $(patsubst %.cpp,$(FUZZ_OBJDIR)/%.o,$(XUDU_CORE_SRCS))
# P19 I4-D1 §5.1: prohibit FMA contraction on Vortex IEEE binary64 math and
# epistemic scoring translation units in fuzz builds as well.
$(FUZZ_OBJDIR)/apps/common/xanadu/vortex/vortex_vm.o: private CXXFLAGS += -ffp-contract=off
$(FUZZ_OBJDIR)/apps/common/xanadu/vortex/vortex_stdlib_epistemic_score.o: private CXXFLAGS += -ffp-contract=off
$(FUZZ_OBJDIR)/apps/common/xanadu/vortex/vortex_stdlib_epistemic_pool.o: private CXXFLAGS += -ffp-contract=off
$(foreach adapter,$(EVIDENCE_CURL_ADAPTERS),$(FUZZ_OBJDIR)/apps/common/xanadu/evidence/$(adapter).o): private CXXFLAGS += $(shell pkg-config --cflags libcurl)
ifdef GLEDITOR_HAVE_ETPAN
$(FUZZ_OBJDIR)/apps/common/xanadu/evidence/mail_transport.o: private CXXFLAGS += $(shell pkg-config --cflags libetpan)
endif
ifdef GLEDITOR_HAVE_GMIME
$(foreach adapter,$(EVIDENCE_GMIME_ADAPTERS),$(FUZZ_OBJDIR)/apps/common/xanadu/evidence/$(adapter).o): private CXXFLAGS += $(shell pkg-config --cflags gmime-3.0)
endif
# scroll.cpp and publication.cpp (both under XUDU_CORE_SRCS above) now call
# into MimeType and SourceGrounder, which live under src/ rather than
# apps/common/xanadu/ and so are not swept up by XUDU_CORE_SRCS. Needed here for
# the same reason xudu-swarm-peer needs them below: anything linking the
# engine now needs these two as well.
FUZZ_CORE_OBJS += $(FUZZ_OBJDIR)/src/mimetype.o $(FUZZ_OBJDIR)/src/source_grounder.o
# The engine also calls the generic Layoutfilade and focus manager, which the
# test binaries link explicitly for the same reason.
FUZZ_CORE_OBJS += $(FUZZ_OBJDIR)/src/enfilade/layoutfilade.o $(FUZZ_OBJDIR)/src/ui/focus_manager.o
# The vagent TUI objects in XUDU_CORE_SRCS call the shared terminal device.
FUZZ_CORE_OBJS += $(patsubst %.cpp,$(FUZZ_OBJDIR)/%.o,$(COMMON_UI_TUI_SRCS))

# Header dependencies, as the regular objects have: without them a changed
# struct layout leaves stale sanitizer objects that disagree with fresh ones,
# which shows up as a crash in code that is not wrong.
$(FUZZ_OBJDIR)/%.o: %.cpp
	@$(MKDIR) -p $(@D)
	$(CXX) $(FUZZ_FLAGS) $(CXXFLAGS) -MMD -MP -c -o $@ $<
-include $(FUZZ_CORE_OBJS:.o=.d)

# $(1) target name
define fuzz-target
.PHONY: fuzz_$(1)
fuzz_$(1): $$(OBJDIR)/fuzz_$(1)
$$(OBJDIR)/fuzz_$(1): tests/fuzz/fuzz_$(1).cpp $$(FUZZ_CORE_OBJS)
	@$$(MKDIR) -p $$(@D)
	$$(CXX) -fsanitize=fuzzer,address,undefined $$(CXXFLAGS) $$< \
	  $$(FUZZ_CORE_OBJS) $$(XUDU_LIBS) -o $$@
endef

$(eval $(call fuzz-target,binary_ops))
$(eval $(call fuzz-target,link_package))
# The BEP 10 identity decoders parse bytes from a peer that has not yet
# authenticated, which makes them the outermost attack surface here.
$(eval $(call fuzz-target,identity_wire))
$(eval $(call fuzz-target,session_package))
$(eval $(call fuzz-target,x509_delegation))
# Actor source is untrusted input, and an accepted arbitration policy feeds
# every later epistemic score, so its domains are checked on every input.
$(eval $(call fuzz-target,vagent_runtime_policy))
# Checked observations stand for devices the host only partly trusts, and a
# bad one must never leave half an ingestion or a second current record.
$(eval $(call fuzz-target,epistemic_ingress))

VAGENT_FRONTEND_FUZZ_OBJS := $(patsubst %.cpp,$(FUZZ_OBJDIR)/%.o,$(VAGENT_FRONTEND_SRCS))
.PHONY: fuzz_vagent_frontend
fuzz_vagent_frontend: $(OBJDIR)/fuzz_vagent_frontend
$(OBJDIR)/fuzz_vagent_frontend: tests/fuzz/fuzz_vagent_frontend.cpp $(VAGENT_FRONTEND_FUZZ_OBJS)
	$(CXX) -fsanitize=fuzzer,address,undefined $(CXXFLAGS) $^ -o $@

.PHONY: fuzz
fuzz: fuzz_binary_ops fuzz_link_package fuzz_identity_wire fuzz_session_package fuzz_x509_delegation fuzz_vagent_frontend fuzz_vagent_runtime_policy fuzz_epistemic_ingress

# The other end of the swarm tests: a peer that offers a torrent's content and
# waits to be asked. A separate program because the two peers are meant to be
# separate machines -- tools/swarm-netns-test.sh runs this one in a network
# namespace of its own.
.PHONY: xudu-swarm-peer
xudu-swarm-peer: $(OBJDIR)/xudu-swarm-peer
$(OBJDIR)/xudu-swarm-peer: $(OBJDIR)/tools/xudu-swarm-peer.o $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: performance-probe
performance-probe: $(OBJDIR)/performance-probe
$(OBJDIR)/performance-probe: $(PERF_PROBE_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: performance-probe-counts
performance-probe-counts: $(OBJDIR)/performance-probe-counts
$(OBJDIR)/performance-probe-counts: $(PERF_PROBE_COUNT_OBJ) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: generate-seed-corpora
generate-seed-corpora: $(OBJDIR)/generate-seed-corpora
$(OBJDIR)/generate-seed-corpora: $(OBJDIR)/tools/generate_seed_corpora.o $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

# All compilation happens inside the image, so the host needs only git and
# the container engine, not the native SDL/engine development packages.
CONTAINER_ENGINE ?= docker
SWARM_IMAGE ?= gleditor-swarm-test:local
SWARM_IMAGE_BASE ?= debian:forky-slim
.PHONY: swarm-image
swarm-image:
	git submodule update --init --recursive
	$(CONTAINER_ENGINE) build --file packaging/docker/swarm.Dockerfile \
	  --build-arg SWARM_IMAGE_BASE="$(SWARM_IMAGE_BASE)" \
	  --build-arg GLEDITOR_VERSION="$(VERS)" --tag "$(SWARM_IMAGE)" .

.PHONY: vql-rank-benchmark
vql-rank-benchmark: $(OBJDIR)/vql-rank-benchmark
$(OBJDIR)/vql-rank-benchmark: $(VQL_RANK_BENCH_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vql-shape-probe
vql-shape-probe: $(OBJDIR)/vql-shape-probe
$(OBJDIR)/vql-shape-probe: $(VQL_SHAPE_PROBE_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

# Scoped VQL experiment; inherits the compiler/standard probes and headless env.
.PHONY: vql-spike vql-spike-abi
vql-spike: $(OBJDIR)/vql-spike
vql-spike-abi: $(OBJDIR)/vql-spike-abi.s
$(OBJDIR)/vql-spike-abi.s: tools/spikes/vql_abi_probe.cpp $(FLAGSTAMP) | $(OBJDIR)/
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -S -o $@ $<
$(OBJDIR)/vql-spike: $(call obj,tools/spikes/spike_vql_semantics.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vqueryc
vqueryc: $(OBJDIR)/vqueryc
$(OBJDIR)/vqueryc: $(VQUERYC_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vquery
vquery: $(OBJDIR)/vquery
$(OBJDIR)/vquery: $(VQUERY_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vprolog
vprolog: $(OBJDIR)/vprolog
$(OBJDIR)/vprolog: $(VPROLOG_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vplc
vplc: $(OBJDIR)/vplc
$(OBJDIR)/vplc: $(VPLC_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vpl
vpl: $(OBJDIR)/vpl
$(OBJDIR)/vpl: $(VPL_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vlace
vlace: $(OBJDIR)/vlace
$(OBJDIR)/vlace: $(VLACE_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vlacec
vlacec: $(OBJDIR)/vlacec
$(OBJDIR)/vlacec: $(VLACEC_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vicon
vicon: $(OBJDIR)/vicon
$(OBJDIR)/vicon: $(VICON_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: viconc
viconc: $(OBJDIR)/viconc
$(OBJDIR)/viconc: $(VICONC_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vortexc
vortexc: $(OBJDIR)/vortexc
$(OBJDIR)/vortexc: $(VORTEXC_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

# An agent is handed to the vagent beside it.
.PHONY: vortex
vortex: $(OBJDIR)/vortex $(OBJDIR)/vagent
$(OBJDIR)/vortex: $(VORTEX_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vagent-fuzz
vagent-fuzz: $(OBJDIR)/vagent-fuzz
$(OBJDIR)/vagent-fuzz: $(VAGENT_FUZZ_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vagent vagent_frontend_test vagent_syntax_test vagent_runtime_test test/vagent-frontend test/vagent-syntax test/vagent-runtime
vagent: $(OBJDIR)/vagent
# Source checking uses the frontend pipeline (`compile`); `run`, `check-runtime`,
# `node`, `package`, `native`, and `tui` carry the xanalogical core (which already
# includes `VAGENT_FRONTEND_OBJS`) plus the shared TUI terminal objects.
$(OBJDIR)/vagent: $(VAGENT_OBJS) $(VAGENT_FRONTEND_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS)

.PHONY: vagent-native-host
vagent-native-host: $(OBJDIR)/vagent-native-host
$(OBJDIR)/vagent-native-host: $(VAGENT_NATIVE_HOST_OBJS) $(OBJDIR)/apps/common/xanadu/vagent/native/ipc.o
	@$(MKDIR) -p $(@D)
	$(CXX) $(LDFLAGS) -o $@ $^ -lseccomp -ldl -lpthread

vagent_frontend_test: $(OBJDIR)/vagent_frontend_test
$(OBJDIR)/vagent_frontend_test: $(VAGENT_FRONTEND_TEST_OBJS) $(VAGENT_FRONTEND_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o $(OBJDIR)/apps/common/ui/lens_file_picker.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

vagent_syntax_test: $(OBJDIR)/vagent_syntax_test
$(OBJDIR)/vagent_syntax_test: $(VAGENT_SYNTAX_TEST_OBJS) $(VAGENT_SYNTAX_OBJS) $(XUDU_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o $(OBJDIR)/apps/common/ui/lens_file_picker.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-syntax: vagent_syntax_test
	$(OBJDIR)/vagent_syntax_test

vagent_runtime_test: $(OBJDIR)/vagent_runtime_test
$(OBJDIR)/vagent_runtime_test: $(VAGENT_RUNTIME_TEST_OBJS) $(VAGENT_RUNTIME_CORE_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-runtime: vagent_runtime_test
	$(OBJDIR)/vagent_runtime_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

.PHONY: vagent_compiler_test test/vagent-compiler
vagent_compiler_test: $(OBJDIR)/vagent_compiler_test
$(OBJDIR)/vagent_compiler_test: $(call obj,tests/xuzz/vagent_compiler_test.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-compiler: vagent_compiler_test
	$(OBJDIR)/vagent_compiler_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

# The actor integration suite includes both frontend generations and their VM boundary tests.
VAGENT_ACTOR_TEST_SRCS := $(filter tests/xuzz/vagent_%,$(XUZZ_TEST_SRCS)) tests/xuzz/mesh_actor_vagent_test.cpp tests/xuzz/tui_foundation_test.cpp
VAGENT_ACTOR_TEST_OBJS := $(call obj,$(VAGENT_ACTOR_TEST_SRCS))
.PHONY: vagent_actor_test test/vagent-actor
vagent_actor_test: $(OBJDIR)/vagent_actor_test
$(OBJDIR)/vagent_actor_test: $(VAGENT_ACTOR_TEST_OBJS) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o $(VAGENT_NATIVE_HOST_LIB_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS) -lseccomp -ldl

test/vagent-actor: vagent vagent-native-host vagent_actor_test
	$(OBJDIR)/vagent_actor_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

# Phase-3 fragment emission + the sibling's std:meta surface share one
# dedicated binary: both suites exercise the emitted head/descriptor/
# +d.refs/+d.recipe schema and the `run` convention engine-side.
.PHONY: vagent_fragment_test test/vagent-fragment
vagent_fragment_test: $(OBJDIR)/vagent_fragment_test
$(OBJDIR)/vagent_fragment_test: $(call obj,tests/xuzz/vagent_fragment_test.cpp tests/xuzz/vagent_meta_test.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-fragment: vagent_fragment_test
	$(OBJDIR)/vagent_fragment_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

# Phase-4 runtime mutation + P15's kind-immutability funnel share one
# dedicated kernel-linked binary (the vagent_fragment_test shape):
# mutation covers the graft/prune/learn_* verbs; P15 covers the
# write-funnel's typed refusals and the program-image registration
# pass — both suites exercise vagent/ objects vagent_runtime_test
# filters out.
.PHONY: vagent_mutation_test test/vagent-mutation
vagent_mutation_test: $(OBJDIR)/vagent_mutation_test
$(OBJDIR)/vagent_mutation_test: $(call obj,tests/xuzz/vagent_p15_test.cpp tests/xuzz/vagent_mutation_test.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-mutation: vagent_mutation_test
	$(OBJDIR)/vagent_mutation_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

# Phase-5 lineage plumbing + genesis (a)-(e) ceremony: two dedicated
# kernel-linked binaries in the vagent_fragment_test shape — the pair
# splits along the seam in vagent/lineage.hpp, so each half links and
# runs without the other half's test file having landed yet. Both
# suites exercise vagent/ objects vagent_runtime_test filters out
# (lineage.cpp is glob-picked into XUDU_CORE_OBJS like fragment.cpp).
.PHONY: vagent_lineage_test test/vagent-lineage
vagent_lineage_test: $(OBJDIR)/vagent_lineage_test
$(OBJDIR)/vagent_lineage_test: $(call obj,tests/xuzz/vagent_lineage_test.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-lineage: vagent_lineage_test
	$(OBJDIR)/vagent_lineage_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

.PHONY: vagent_genesis_test test/vagent-genesis
vagent_genesis_test: $(OBJDIR)/vagent_genesis_test
$(OBJDIR)/vagent_genesis_test: $(call obj,tests/xuzz/vagent_genesis_test.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(OBJDIR)/src/enfilade/layoutfilade.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(XUDU_LIBS) $(TEST_LIBS)

test/vagent-genesis: vagent_genesis_test
	$(OBJDIR)/vagent_genesis_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
test/vagent-frontend: vagent vagent_frontend_test
	$(OBJDIR)/vagent_frontend_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')

# Reads a store as text without going through the loader, which is what lets
# R11 say a format may stop being human-readable. Part of `all` on purpose,
# unlike the probes below: it is reached for exactly when a store will not
# open, and a debugging tool that stopped building three commits ago is one
# that is not there when it is finally needed.
#
# Named objects rather than XUDU_CORE_OBJS, which is deliberate rather than
# lucky: it reads the bytes itself and wants only the types that describe them,
# so it needs none of the loader, libtorrent, lmdb, or the render stack. The
# side-table container costs it Scroll and InfoHash -- and so libcrypto for a
# SHA-1 and libmagic for a MIME guess -- which took it from 850 KB and six
# shared libraries to 2.9 MB and fifteen. Still a long way short of the 26 MB
# and twenty-three the whole core would cost, and the property that matters is
# unchanged: a tool for looking at a broken store does not need the whole stack
# to be healthy before it will build.
.PHONY: store-dump xudu-dump
store-dump: $(OBJDIR)/store-dump
xudu-dump: $(OBJDIR)/xudu-dump
STORE_DUMP_OBJS := $(call obj,tools/store-dump.cpp) \
	$(OBJDIR)/apps/common/xanadu/microversion.o \
	$(OBJDIR)/apps/common/xanadu/ops.o \
	$(OBJDIR)/apps/common/xanadu/store_tables.o \
	$(OBJDIR)/apps/common/xanadu/scroll_codec.o \
	$(OBJDIR)/apps/common/xanadu/scroll.o \
	$(OBJDIR)/apps/common/xanadu/bencode.o \
	$(OBJDIR)/apps/common/xanadu/torrent.o \
	$(OBJDIR)/apps/common/xanadu/mutable_link.o \
	$(OBJDIR)/apps/common/xanadu/identity/standard_crypto_engine.o \
	$(OBJDIR)/src/mimetype.o
$(OBJDIR)/store-dump: $(STORE_DUMP_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^ -lcrypto -lssl -lmagic
$(OBJDIR)/xudu-dump: $(OBJDIR)/store-dump
	ln -sf store-dump $@

# What the loader pays to lay a page out, against the two ways of asking Pango
# for it. Not part of `all`, because it measures rather than builds anything the
# programs use -- but a target, so that it goes on compiling: a measurement tool
# that no longer builds is worse than none, since it is reached for precisely
# when somebody is already unsure what is slow.
.PHONY: layout-latency-probe
layout-latency-probe: $(OBJDIR)/layout-latency-probe
$(OBJDIR)/layout-latency-probe: $(OBJDIR)/tools/layout-latency-probe.o $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LIBS)

# Headless UI label workload for tracking overflow and steady-frame shaping
# before promoting shared text fitting. Optional like the latency probe above.
.PHONY: ui-text-baseline
ui-text-baseline: $(OBJDIR)/ui-text-baseline
ifdef GLEDITOR_ENABLE_VULKAN
ui-text-baseline: shaders
endif
$(OBJDIR)/ui-text-baseline: $(UI_TEXT_BASELINE_OBJS) $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(UI_TEXT_BASELINE_OBJS) $(APP_LDFLAGS) $(LIBS)

# Real Session/LinkBeams component evidence over cloned diagnostic fixtures.
# Optional: prepared scene placement does not replace an interactive journey.
.PHONY: render-link-stress
render-link-stress: $(OBJDIR)/render-link-stress
ifdef GLEDITOR_ENABLE_VULKAN
render-link-stress: shaders
endif
$(OBJDIR)/render-link-stress: $(LINK_STRESS_OBJS) $(COMMON_UI_NON_TUI_OBJS) $(XUDU_CORE_OBJS) $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(LINK_STRESS_OBJS) $(COMMON_UI_NON_TUI_OBJS) $(XUDU_CORE_OBJS) \
	  $(APP_LDFLAGS) $(LIBS) $(XUDU_LIBS)

# Proves the decode-index prototype (design/decode-index-spike.md) on real
# files rather than leaving it a paper design: a PNG scanline checkpoint
# spike (zlib inflateCopy()), an audio/video seek spike (FFmpeg
# av_seek_frame()), a JPEG restart-marker spike (libjpeg-turbo
# jpeg_skip_scanlines()), an MP3 seek spike (the same av_seek_frame()
# mechanism, applied to a compressed audio stream instead of video -- with
# a real decoder-warmup caveat found doing it), and a WebP crop spike
# (libwebp's own cropped decode, which turns out to buy no decode-time
# savings at all) -- see the file's own comments for why each needs a
# different amount of bespoke code, or none, or offers nothing usable at
# all. Not part of `all`, the same reasoning as layout-latency-probe above
# -- it verifies a not-yet-load-bearing prototype rather than building
# anything a shipped program needs -- and only defined when its optional
# deps are present, so a checkout without these dev headers is told why
# rather than failing on a missing header.
.PHONY: decode-index-spike
ifeq ($(HAVE_DECODE_INDEX_SPIKE),1)
decode-index-spike: $(OBJDIR)/decode-index-spike
$(OBJDIR)/tools/decode-index-spike.o: CXXFLAGS += \
  $(shell pkg-config --cflags $(DECODE_INDEX_SPIKE_PKGS))
# Links the core library now that the PNG/JPEG/video/MP3 mechanisms this
# spike verifies live in gleditor::decode_index rather than duplicated here
# -- see the file's own top comment. Still links DECODE_INDEX_SPIKE_PKGS
# directly too: the JPEG/video/MP3/WebP correctness demonstrations call
# libjpeg-turbo's jpeg_skip_scanlines() and FFmpeg's av_seek_frame() as
# public APIs in their own right, not things gleditor::decode_index wraps.
$(OBJDIR)/decode-index-spike: $(OBJDIR)/tools/decode-index-spike.o $(LIBLINK)
	$(CXX) $(LDFLAGS) -o $@ $(OBJDIR)/tools/decode-index-spike.o \
	  $(APP_LDFLAGS) $(LIBS) $(shell pkg-config --libs $(DECODE_INDEX_SPIKE_PKGS))
else
decode-index-spike:
	@echo "decode-index-spike: libavformat/libavcodec/libavutil/zlib/libjpeg/libwebp not all found by pkg-config -- skipping (optional, see tools/decode-index-spike.cpp)"
endif

.PHONY: spikes spike-s1 spike-s2 spike-s3 spike-s4 spike-s5 spike-s6 spike-runner
spike-s1: $(OBJDIR)/spike-s1
$(OBJDIR)/spike-s1: $(call obj,tools/spikes/spike_s1_rankfilade.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(LIBLINK)
	$(CXX) $(LDFLAGS) $(RPATH_FLAGS) -o $@ $^ $(XUDU_LIBS) $(LIBS)

spike-s2: $(OBJDIR)/spike-s2
$(OBJDIR)/spike-s2: $(call obj,tools/spikes/spike_s2_zz9p.cpp)
	$(CXX) $(LDFLAGS) -o $@ $^

spike-s3: $(OBJDIR)/spike-s3
$(OBJDIR)/spike-s3: $(call obj,tools/spikes/spike_s3_crdt_zz.cpp)
	$(CXX) $(LDFLAGS) -o $@ $^

spike-s4: $(OBJDIR)/spike-s4
$(OBJDIR)/spike-s4: $(call obj,tools/spikes/spike_s4_layoutfilade.cpp) $(OBJDIR)/src/enfilade/layoutfilade.o $(LIBLINK)
	$(CXX) $(LDFLAGS) $(RPATH_FLAGS) -o $@ $^ $(LIBS)

spike-s5: $(OBJDIR)/spike-s5
$(OBJDIR)/spike-s5: $(call obj,tools/spikes/spike_s5_arena_toss.cpp) $(XUDU_CORE_OBJS) $(COMMON_UI_TUI_OBJS) $(OBJDIR)/src/mimetype.o $(OBJDIR)/src/source_grounder.o $(OBJDIR)/src/ui/focus_manager.o $(LIBLINK)
	$(CXX) $(LDFLAGS) $(RPATH_FLAGS) -o $@ $^ $(XUDU_LIBS) $(LIBS)

spike-s6: $(OBJDIR)/spike-s6
$(OBJDIR)/spike-s6: $(call obj,tools/spikes/spike_s6_treefilade.cpp)
	$(CXX) $(LDFLAGS) -o $@ $^

spike-runner: $(OBJDIR)/spike-runner
$(OBJDIR)/spike-runner: $(call obj,tools/spikes/spike_runner.cpp)
	$(CXX) $(LDFLAGS) -o $@ $^ -pthread

spikes: $(OBJDIR)/spike-s1 $(OBJDIR)/spike-s2 $(OBJDIR)/spike-s3 $(OBJDIR)/spike-s4 $(OBJDIR)/spike-s5 $(OBJDIR)/spike-s6 $(OBJDIR)/spike-runner
	LD_LIBRARY_PATH=$(OBJDIR) $(OBJDIR)/spike-runner

.PHONY: sample-xanadocs
sample-xanadocs: $(OBJDIR)/xuzz
	tools/create-sample-xanadocs.sh

# The swarm tests proper, with the two peers on separate network stacks via
# unprivileged user namespaces (unshare -Urnm).
.PHONY: test/swarm
test/swarm: $(OBJDIR)/xudu-swarm-peer $(OBJDIR)/xuzz_test $(OBJDIR)/xuzz
	tools/swarm-netns-test.sh
	XUDU_SWARM_TEST_FILTER='PublicationOutboxNetworkTest.*:MeshCheckpointNetworkTest.*' tools/swarm-netns-test.sh

.PHONY: test/publication-swarm
test/publication-swarm: $(OBJDIR)/xudu-swarm-peer $(OBJDIR)/xuzz_test $(OBJDIR)/xuzz
	XUDU_SWARM_TEST_FILTER='PublicationOutboxNetworkTest.*:MeshCheckpointNetworkTest.*' tools/swarm-netns-test.sh

.PHONY: test/publication-local
test/publication-local: $(OBJDIR)/xuzz
	python3 tools/publication-local-test.py --binary $(OBJDIR)/xuzz --output $(OBJDIR)/publication-local

.PHONY: test/ux-journey-plans
test/ux-journey-plans:
	python3 tools/ux-journey.py --check
	python3 tests/tools/ux_journey_test.py

test: test/ux-journey-plans

# Network namespace suites that require two peers on separate network stacks.
# Standalone xuzz_test skips these; tools/swarm-netns-test.sh runs them.
SWARM_NETNS_TESTS := SwarmTest.*:MutableNameTest.*:PublicationOutboxNetworkTest.*:MeshCheckpointNetworkTest.*
TEST_FILTER ?= -$(SWARM_NETNS_TESTS)

# Programs the suites run as child processes (the E2E tests look for them
# under build/), so a fresh checkout's `make test` builds them rather than
# failing with "binary not found".
TEST_PROGRAMS := $(addprefix $(OBJDIR)/,gleditor xudu xuzz zigzag xudu-dump \
	xudu-swarm-peer vquery vpl vplc vprolog vlace vlacec vicon viconc vortex vortexc vagent vagent-native-host)

# The suites' scratch files go under the build tree, not the shared /tmp: a
# leak is then visible (and counted by tests/support/scratch_dir.cpp, which
# fails the run under GLEDITOR_TEST_TMP_STRICT) instead of filling a tmpfs
# quota that other people's runs also need. Set on the test commands only, so
# compilers and ccache keep the ordinary TMPDIR.
TEST_TMPDIR   ?= $(CURDIR)/build/test-tmp
TEST_TMP_ENV  := TMPDIR=$(TEST_TMPDIR) GLEDITOR_TEST_TMP_STRICT=1

.PHONY: test test/all test/integration test/translator-coverage test/e2e-orchestration test/vagent-docker-e2e test/e2e-vagent-cluster
test: $(TEST_PROGRAMS) $(OBJDIR)/gleditor_test $(OBJDIR)/xuzz_test $(OBJDIR)/zigzag_test
	@rm -rf $(TEST_TMPDIR) && mkdir -p $(TEST_TMPDIR)
	$(TEST_TMP_ENV) $(OBJDIR)/gleditor_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
	$(TEST_TMP_ENV) $(OBJDIR)/xuzz_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
	$(TEST_TMP_ENV) $(OBJDIR)/zigzag_test $(if $(TEST_FILTER),--gtest_filter='$(TEST_FILTER)')
	$(MAKE) test/translator-coverage
	@rm -rf $(TEST_TMPDIR)
	@if [ -z "$(TEST_FILTER)" ] || [ "$(TEST_FILTER)" = "-$(SWARM_NETNS_TESTS)" ] || echo "$(TEST_FILTER)" | grep -qE 'Swarm|MutableName|PublicationOutboxNetwork|\*'; then \
		tools/swarm-netns-test.sh && \
		XUDU_SWARM_TEST_FILTER='PublicationOutboxNetworkTest.*:MeshCheckpointNetworkTest.*' tools/swarm-netns-test.sh; \
	fi

test/all: test


# A source check, not a test: every agent dimension and every profile or
# observation field constant must have an entry in the P19 owned-structure
# registry, or a transfer would drop it silently. Not part of `make lint`.
test/translator-coverage:
	PYTHONDONTWRITEBYTECODE=1 python3 -B tools/check-translator-coverage.py

test/integration: test/e2e-orchestration test/vagent-docker-e2e
test/e2e-orchestration: $(OBJDIR)/xuzz $(OBJDIR)/xuzz_test
	tools/xudu-e2e-orchestration.sh

test/vagent-docker-e2e: vagent
	tools/vagent-docker-cluster-test.sh

test/e2e-vagent-cluster: test/vagent-docker-e2e

# produces gleditor_test.prof (a human-readable code coverage report) and
# coverage.lcov (a coverage report in lcov format) suitable for feeding into other tools like NeoVim
profile: CXXFLAGS += $(PROFILE_OPTS)
profile: LDFLAGS += $(PROFILE_OPTS)
profile: gleditor_test
	set -e; \
	raw=gleditor_test.profraw; data=gleditor_test.profdata; \
	trap "$(RM) -f $${raw} $${data}" EXIT HUP KILL TERM; \
	seq 1 100 | while read f; do \
		echo "*\c"; LLVM_PROFILE_FILE=$${raw} $(OBJDIR)/gleditor_test 2>&1 >/dev/null; \
	done; echo; \
	llvm-profdata merge -sparse $${raw} -o $${data}; \
	llvm-cov show $(OBJDIR)/gleditor_test -instr-profile=$${data} \
		-show-line-counts-or-regions -show-branches=count -show-expansions > gleditor_test.prof; \
	llvm-cov export $(OBJDIR)/gleditor_test --format=lcov --instr-profile=$${data} > coverage.lcov; \
	$(RM) -f $${raw} $${data};

.PHONY: profile/xuzz profile/xudu
profile/xuzz: profile/xudu
profile/xudu: CXXFLAGS += $(PROFILE_OPTS)
profile/xudu: LDFLAGS += $(PROFILE_OPTS)
profile/xudu: xuzz_test
	set -e; \
	raw=xuzz_test.profraw; data=xuzz_test.profdata; \
	trap "$(RM) -f $${raw} $${data}" EXIT HUP KILL TERM; \
	LLVM_PROFILE_FILE=$${raw} $(OBJDIR)/xuzz_test 2>&1 >/dev/null; \
	llvm-profdata merge -sparse $${raw} -o $${data}; \
	llvm-cov show $(OBJDIR)/xuzz_test -instr-profile=$${data} \
		-show-line-counts-or-regions -show-branches=count -show-expansions > xuzz_test.prof; \
	llvm-cov export $(OBJDIR)/xuzz_test --format=lcov --instr-profile=$${data} > xuzz_coverage.lcov; \
	$(RM) -f $${raw} $${data};

profile/all: CXXFLAGS += $(PROFILE_OPTS)
profile/all: LDFLAGS += $(PROFILE_OPTS)
profile/all: gleditor_test xuzz_test
	set -e; \
	raw_gl=gleditor_test.profraw; raw_xu=xuzz_test.profraw; data=all.profdata; \
	trap "$(RM) -f $${raw_gl} $${raw_xu} $${data}" EXIT HUP KILL TERM; \
	LLVM_PROFILE_FILE=$${raw_gl} $(OBJDIR)/gleditor_test 2>&1 >/dev/null; \
	LLVM_PROFILE_FILE=$${raw_xu} $(OBJDIR)/xuzz_test 2>&1 >/dev/null; \
	llvm-profdata merge -sparse $${raw_gl} $${raw_xu} -o $${data}; \
	llvm-cov report $(OBJDIR)/xuzz_test -instr-profile=$${data}; \
	$(RM) -f $${raw_gl} $${raw_xu} $${data};

profile/main: CXXFLAGS += $(PROFILE_OPTS)
profile/main: LDFLAGS += $(PROFILE_OPTS)
profile/main: gleditor
	set -e; \
	raw=gleditor.profraw; data=gleditor.profdata; \
	trap "$(RM) -f $${raw} $${data}" EXIT HUP KILL TERM; \
	seq 1 1 | while read f; do \
		echo "*\c"; LLVM_PROFILE_FILE=$${raw} $(OBJDIR)/gleditor --font "Serif 16" --profile tests/samples/kjv.txt 2>&1 >/dev/null; \
	done; echo; \
	llvm-profdata merge -sparse $${raw} -o $${data}; \
	export DEBUGINFOD_URLS=https://debuginfod.ubuntu.com; \
	llvm-cov show $(OBJDIR)/gleditor -instr-profile=$${data} \
	        -debuginfod \
		-show-line-counts-or-regions -show-mcdc \
		-show-branches=count -show-expansions > gleditor.prof; \
	llvm-cov export $(OBJDIR)/gleditor --format=lcov -debuginfod -instr-profile=$${data} > coverage.lcov; \
	$(RM) -f $${raw} $${data};


run: private .UNVEIL += rx:gleditor
run: $(OBJDIR)/gleditor
	$(OBJDIR)/gleditor tests/samples/quick_brown_fox.txt

DOXYGEN ?= doxygen
.PHONY: doc doc-check
doc:
	@command -v "$(DOXYGEN)" >/dev/null 2>&1 || { \
	  echo "Doxygen is required: install it or set DOXYGEN=/path/to/doxygen" >&2; exit 1; }
	@if command -v dot >/dev/null 2>&1; then \
	  "$(DOXYGEN)" Doxyfile; \
	else \
	  echo "Graphviz dot not found; generating symbols without optional diagrams" >&2; \
	  { cat Doxyfile; printf '\nHAVE_DOT = NO\n'; } | "$(DOXYGEN)" -; \
	fi
	python3 tools/check-doxygen-coverage.py

doc-check: doc

# -- formatting and linting ----------------------------------------------

# clang-format formats C++ under its own extensions and, by asking it to
# treat a .glsl file the same way, the shader sources too: GLSL is close
# enough to C that this reformats correctly rather than leaving the shaders
# an unformatted exception. format and format-check share one file list so
# the two can never name a different set of files by accident.
#
# --others --exclude-standard, so a file that has been written but not yet
# added is formatted and checked like any other. Plain ls-files sees only the
# index, which made format-check pass on a new design doc that mdformat would
# have rewritten, and the file was committed unformatted behind a green check
# -- CI caught it on the next push, which is the wrong place. Ignored files
# stay ignored: build/ and thirdparty/ are full of markdown nobody here owns.
GIT_LS := git ls-files --cached --others --exclude-standard
CXX_FORMAT_FILES = $(shell $(GIT_LS) '*.cpp' '*.hpp' '*.h' '*.glsl' | grep -v '^thirdparty/')
SH_FORMAT_FILES  = $(shell $(GIT_LS) '*.sh' | grep -v '^thirdparty/')
YAML_FORMAT_FILES = .github/workflows/c-cpp.yml .github/workflows/packaging.yml .github/dependabot.yml
# design/projects/ holds working files (reviews, plans, section drafts) that
# are machine-written and not meant to be read as prose, so neither mdformat
# nor mdl is run over them.
MD_FORMAT_FILES  = $(shell $(GIT_LS) '*.md' | grep -v '^thirdparty/' | grep -v '^design/projects/')

CLANG_FORMAT_MAJOR := 19
CLANG_FORMAT := $(shell command -v clang-format-$(CLANG_FORMAT_MAJOR) 2>/dev/null || command -v clang-format 2>/dev/null)
SHFMT        := $(shell command -v shfmt 2>/dev/null)
YAMLFMT      := $(shell command -v yamlfmt 2>/dev/null)
MDFORMAT     := $(shell command -v mdformat 2>/dev/null)
SHELLCHECK     := $(shell command -v shellcheck 2>/dev/null)
YAMLLINT       := $(shell command -v yamllint 2>/dev/null)
MDL            := $(shell command -v mdl 2>/dev/null)
RUN_CLANG_TIDY := $(shell command -v run-clang-tidy 2>/dev/null)
CLANG_TIDY     := $(shell command -v clang-tidy 2>/dev/null)
SCAN_BUILD     := $(shell command -v scan-build 2>/dev/null)
CPPCHECK       := $(shell command -v cppcheck 2>/dev/null)

# .clang-format names keys that only exist from clang-format 18 on
# (AlignFunctionPointers), and an older binary does not ignore them: it
# refuses the whole file with "unknown key" and exits non-zero on every
# source. A loop that counted failures therefore read as "every file is
# unformatted" from 17 and as "nothing is unformatted" from anything that
# swallowed the error -- neither of which is a formatting result at all.
# 18 and 19 then disagree with each other on brace-init and aligned-
# assignment continuations, so the tree can only be formatted to one major.
# Refuse an older one by name rather than let it write a diff CI rejects;
# only the formatting goals care, so a build on a machine with an ancient
# clang-format is unaffected.
FORMAT_GOALS := format format-check check
ifneq (,$(filter $(FORMAT_GOALS),$(MAKECMDGOALS)))
ifdef CLANG_FORMAT
CLANG_FORMAT_FOUND_MAJOR := $(shell $(CLANG_FORMAT) --version | sed -n 's/.*version \([0-9][0-9]*\).*/\1/p')
ifneq (,$(CLANG_FORMAT_FOUND_MAJOR))
ifeq (1,$(shell test $(CLANG_FORMAT_FOUND_MAJOR) -lt $(CLANG_FORMAT_MAJOR) && echo 1))
$(error clang-format $(CLANG_FORMAT_FOUND_MAJOR) ($(CLANG_FORMAT)) is older than the $(CLANG_FORMAT_MAJOR) this tree is formatted to; install clang-format-$(CLANG_FORMAT_MAJOR) (apt) or pip install 'clang-format==$(CLANG_FORMAT_MAJOR).*')
endif
endif
endif
endif

# mdformat is useless to this tree without its plugins, and worse than useless
# quietly: plain mdformat has no concept of GFM tables (it reflows them into
# prose), of `$...$` math (it re-escapes the backslash, turning \text into
# \\text), or of the YAML front matter on .agents/skills/*.md (it reads the
# closing --- as a thematic break and mangles everything after it). A machine
# with the binary and none of the plugins therefore ran `make format` happily
# and corrupted every design/ file it touched.
#
# `--extensions` *requires* the plugin rather than merely enabling it, so
# naming all three turns that silent corruption into a refusal that says which
# plugin is missing and writes nothing. It is the difference between a
# formatter that is absent -- which the ifdefs below already handle -- and one
# that is present but not equipped, which nothing could previously detect.
MDFORMAT_EXTENSIONS := --extensions gfm --extensions dollarmath --extensions frontmatter
MDFORMAT_FLAGS      := $(MDFORMAT_EXTENSIONS) --wrap 100

# run-clang-tidy matches this against each file's *absolute* path (it
# resolves every compile_commands.json entry before filtering), so an
# anchored '^(src|apps)/' never matches anything -- silently analyzing 0
# files rather than failing loudly. A plain '.*/(src|apps)/' fixes that but
# is too permissive: thirdparty/Choreograph's own src/ subdirectory then
# matches too, applying -fix to a vendored submodule's checkout, which must
# never be hand-edited. The negative lookahead excludes any path with
# "thirdparty" in it before the (src|apps) segment.
TIDY_FILES              ?= '^(?!.*thirdparty).*/(src|apps)/'
TIDY_CHECKS             ?=
TIDY_WARNINGS_AS_ERRORS ?=
TIDY_HEADER_FILTER      ?= '^(include|src|apps)/'
SCAN_BUILD_TARGETS      ?= lib gleditor xuzz zigzag
SCAN_BUILD_FLAGS        ?= -o $(OBJDIR)/scan-reports
CPPCHECK_FLAGS          ?= --enable=warning,style,performance,portability \
                           --suppress=missingIncludeSystem \
                           --suppress='*:thirdparty/*' \
                           --inline-suppr

# yamlfmt and mdformat read their settings from .yamlfmt and (via .mdlrc's
# sibling .mdl_style.rb) the same conventions yamllint and mdl check for, so
# a file the formatter just wrote is a file the linter already accepts --
# see the "coalesce" note in CLAUDE.md if that ever stops being true.
format:
ifdef CLANG_FORMAT
	echo "$(CXX_FORMAT_FILES)" | xargs $(CLANG_FORMAT) -i --style=file
else
	@echo "clang-format not found, skipping C++ formatting"
endif
ifdef SHFMT
	echo "$(SH_FORMAT_FILES)" | xargs $(SHFMT) -i 2 -ci -w
else
	@echo "shfmt not found, skipping shell formatting"
endif
ifdef YAMLFMT
	$(YAMLFMT) $(YAML_FORMAT_FILES)
else
	@echo "yamlfmt not found, skipping YAML formatting"
endif
ifdef MDFORMAT
	$(MDFORMAT) $(MDFORMAT_FLAGS) $(MD_FORMAT_FILES)
else
	@echo "mdformat not found, skipping Markdown formatting"
endif
.PHONY: format

# What the CI format job runs. clang-format --dry-run --Werror, shfmt -d,
# yamlfmt -lint and mdformat --check all exit non-zero on the first
# unformatted file rather than rewriting it. tools/check-config-harmony.sh
# ensures .editorconfig and .clang-format do not drift out of harmony.
format-check:
	./tools/check-config-harmony.sh
ifdef CLANG_FORMAT
	echo "$(CXX_FORMAT_FILES)" | xargs $(CLANG_FORMAT) --style=file --dry-run --Werror
else
	@echo "clang-format not found, skipping C++ format check"
endif
ifdef SHFMT
	echo "$(SH_FORMAT_FILES)" | xargs $(SHFMT) -i 2 -ci -d
else
	@echo "shfmt not found, skipping shell format check"
endif
ifdef YAMLFMT
	$(YAMLFMT) -lint $(YAML_FORMAT_FILES)
else
	@echo "yamlfmt not found, skipping YAML format check"
endif
ifdef MDFORMAT
	$(MDFORMAT) --check $(MDFORMAT_FLAGS) $(MD_FORMAT_FILES)
else
	@echo "mdformat not found, skipping Markdown format check"
endif
.PHONY: format-check

# The languages formatting does not reach: shellcheck for correctness bugs
# in the shell scripts, yamllint for the workflow YAML (.yamllint holds the
# project's exceptions to its defaults, shared with .yamlfmt), mdl for the
# prose docs (.mdlrc / .mdl_style.rb holds the same, shared with mdformat's
# --wrap 100, matching MD013's line_length). Nix and the packaging manifests
# (PKGBUILD, the RPM spec, the Homebrew formula) are covered where a linter
# for them is actually reliable outside their native distribution -- see
# CLAUDE.md.
lint:
	./tools/check-config-harmony.sh
	python3 tools/check-ui-text-policy.py
	PYTHONDONTWRITEBYTECODE=1 python3 -B tools/check-counted-sites.py
	PYTHONDONTWRITEBYTECODE=1 python3 -B tools/check-nocell-boundary.py
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests/tools -p test_ui_text_policy.py
ifdef SHELLCHECK
	echo "$(SH_FORMAT_FILES)" "packaging/arch/PKGBUILD" | xargs $(SHELLCHECK)
else
	@echo "shellcheck not found, skipping shell lint"
endif
ifdef YAMLLINT
	$(YAMLLINT) $(YAML_FORMAT_FILES)
else
	@echo "yamllint not found, skipping YAML lint"
endif
ifdef MDL
	# -i: the .agents/skills/*.md files open with YAML front matter: without
	# it mdl reads the closing "---" as a second thematic break and flags
	# MD035 against the "______" mdformat renders for real horizontal rules
	# in the body.
	# design/ is left out for now: its documents predate this lint and carry
	# about 600 warnings, most of them headings longer than MD013 allows.
	# mdformat still checks their formatting; drop the filter once they are
	# tidied.
	GEM_HOME="$${GEM_HOME:-$$(unset XDG_DATA_HOME; ruby -e 'puts Gem.user_dir' 2>/dev/null)}" \
	GEM_PATH="$${GEM_PATH:-$$(unset XDG_DATA_HOME; ruby -e 'puts Gem.path.join(":")' 2>/dev/null)}" \
	$(MDL) -i $(filter-out design/%,$(MD_FORMAT_FILES))
else
	@echo "mdl not found, skipping Markdown lint"
endif
.PHONY: lint

# -- static analysis and verification -----------------------------------

# Runs clang-tidy across translation units using compile_commands.json.
# Checks and suppressions are governed by .clang-tidy (kept in sync with
# .clangd by tools/check-config-harmony.sh). Set TIDY_FILES to restrict the
# scan (e.g. TIDY_FILES='src/toast.cpp'), TIDY_CHECKS to override the checks
# list, or TIDY_WARNINGS_AS_ERRORS='*' to enforce a strict zero-warning gate.
tidy: $(OBJDIR)/compile_commands.json
ifdef RUN_CLANG_TIDY
	$(RUN_CLANG_TIDY) -p $(OBJDIR) \
	  -header-filter=$(TIDY_HEADER_FILTER) \
	  $(if $(TIDY_CHECKS),-checks=$(TIDY_CHECKS)) \
	  $(if $(TIDY_WARNINGS_AS_ERRORS),-warnings-as-errors=$(TIDY_WARNINGS_AS_ERRORS)) \
	  -quiet $(TIDY_FILES)
else ifdef CLANG_TIDY
	@echo "run-clang-tidy not found, running clang-tidy..."
	$(GIT_LS) 'src/*.cpp' 'apps/*.cpp' | grep -v '^thirdparty/' | xargs -n 1 $(CLANG_TIDY) -p $(OBJDIR) $(if $(TIDY_CHECKS),-checks=$(TIDY_CHECKS))
else
	@echo "clang-tidy / run-clang-tidy not found, skipping clang-tidy analysis"
endif
.PHONY: tidy

# Runs Clang Static Analyzer via build interception for deep symbolic execution
# of control flow paths, memory safety, and logic errors.
scan-build:
ifdef SCAN_BUILD
	$(SCAN_BUILD) $(SCAN_BUILD_FLAGS) $(MAKE) -j$$(nproc) $(SCAN_BUILD_TARGETS)
else
	@echo "scan-build not found, skipping scan-build static analysis"
endif
.PHONY: scan-build

# Fast backup static analyzer independent of the Clang compiler toolchain.
cppcheck: $(OBJDIR)/compile_commands.json
ifdef CPPCHECK
	$(CPPCHECK) --project=$< $(CPPCHECK_FLAGS)
else
	@echo "cppcheck not found, skipping cppcheck static analysis"
endif
.PHONY: cppcheck

# Runs the two standardized static analyzers: clang-tidy and scan-build.
analyze: tidy scan-build
.PHONY: analyze

# Comprehensive quality gate: checks formatting, text linters, and static analysis.
check: format-check lint analyze
.PHONY: check

clean: private .UNVEIL += w:gleditor w:gleditor_test w:xudu w:xudu_test w:xuzz w:xuzz_test w:zigzag w:zigzag_test
clean:
	@$(RM) -rf gleditor gleditor_test xudu xudu_test xuzz xuzz_test zigzag zigzag_test build

# -- installation -------------------------------------------------------------

INSTALL ?= install
# DESTDIR is how every packaging tool stages an install into a directory that
# is not the final one. It prefixes the paths and nothing else: what the
# program is told about itself still names the eventual location.
INSTALL_DATADIR := $(DESTDIR)$(appdir)

# GLEDITOR_DATADIR is compiled in here and nowhere else, so the binary that
# gets installed knows where its data went even if it is later moved somewhere
# the executable-relative search cannot follow.
install: GLEDITOR_DATADIR := $(appdir)
install: $(OBJDIR)/gleditor $(OBJDIR)/xuzz $(OBJDIR)/xudu $(OBJDIR)/zigzag
ifdef GLEDITOR_ENABLE_VULKAN
install: shaders
endif

install:
	$(INSTALL) -d $(DESTDIR)$(bindir)
	$(INSTALL) -m 755 $(OBJDIR)/gleditor $(DESTDIR)$(bindir)/gleditor
	$(INSTALL) -m 755 $(OBJDIR)/xuzz $(DESTDIR)$(bindir)/xuzz
	rm -f $(DESTDIR)$(bindir)/xudu && ln -sf xuzz $(DESTDIR)$(bindir)/xudu
	rm -f $(DESTDIR)$(bindir)/zigzag && ln -sf xuzz $(DESTDIR)$(bindir)/zigzag
	# The real name is what a program records; the linker name is what a later
	# build resolves -lgleditor against, so both have to be installed.
	$(INSTALL) -d $(DESTDIR)$(libdir)
	$(INSTALL) -m 755 $(LIBREAL) $(DESTDIR)$(libdir)/$(notdir $(LIBREAL))
	ln -sf $(notdir $(LIBREAL)) $(DESTDIR)$(libdir)/$(LIBNAME)
	# Public headers, so something outside this tree can be built on the
	# library. Copied wholesale: the split between what a program may include
	# and what it may not is the directory itself.
	$(INSTALL) -d $(DESTDIR)$(includedir)
	cp -R include/gleditor $(DESTDIR)$(includedir)/
	# The C++26 facades in those headers pick native or fallback types, and a
	# program has to pick what this library was built with or the two disagree
	# on layout. Record the choices this build made -- the same compiler,
	# standard library and flags as every object above -- and install the
	# fallbacks, with their licences, where gleditor.pc points.
	$(CXX) $(CXXFLAGS) -dM -E -x c++ include/gleditor/cpp26_select.hpp \
	  | grep '^#define GLEDITOR_CPP26_NATIVE_' \
	  > $(DESTDIR)$(includedir)/gleditor/cpp26_config.hpp
	$(INSTALL) -d $(DESTDIR)$(includedir)/gleditor/cpp26-fallback
	cp -R thirdparty/nontype_functional/include/std23 \
	  thirdparty/beman_optional/include/beman \
	  $(DESTDIR)$(includedir)/gleditor/cpp26-fallback/
	cp -R thirdparty/beman_inplace_vector/include/beman/inplace_vector \
	  $(DESTDIR)$(includedir)/gleditor/cpp26-fallback/beman/
	# Upstream build files ride along in their include trees; a header
	# directory is no place for them.
	find $(DESTDIR)$(includedir)/gleditor/cpp26-fallback \
	  \( -name CMakeLists.txt -o -name '*.in' \) -delete
	$(INSTALL) -m 644 thirdparty/nontype_functional/LICENSE \
	  $(DESTDIR)$(includedir)/gleditor/cpp26-fallback/std23/LICENSE
	$(INSTALL) -m 644 thirdparty/beman_optional/LICENSE \
	  $(DESTDIR)$(includedir)/gleditor/cpp26-fallback/beman/optional/LICENSE
	$(INSTALL) -m 644 thirdparty/beman_inplace_vector/LICENSE \
	  $(DESTDIR)$(includedir)/gleditor/cpp26-fallback/beman/inplace_vector/LICENSE
	$(INSTALL) -d $(DESTDIR)$(libdir)/pkgconfig
	$(SED) -e 's,@PREFIX@,$(prefix),g' -e 's,@LIBDIR@,$(libdir),g' \
	       -e 's,@INCLUDEDIR@,$(includedir),g' -e 's,@VERSION@,$(VERS),g' \
	       packaging/gleditor.pc.in > $(OBJDIR)/gleditor.pc
	$(INSTALL) -m 644 $(OBJDIR)/gleditor.pc $(DESTDIR)$(libdir)/pkgconfig/gleditor.pc
	$(INSTALL) -d $(INSTALL_DATADIR)/shaders
	$(INSTALL) -m 644 assets/shaders/*.glsl $(INSTALL_DATADIR)/shaders
ifdef GLEDITOR_ENABLE_VULKAN
	$(INSTALL) -d $(INSTALL_DATADIR)/shaders/vulkan
	$(INSTALL) -m 644 $(SPIRV) $(INSTALL_DATADIR)/shaders/vulkan
endif
	$(INSTALL) -m 644 assets/logo.png $(INSTALL_DATADIR)/logo.png
	$(INSTALL) -d $(DESTDIR)$(datadir)/applications
	$(INSTALL) -m 644 packaging/gleditor.desktop $(DESTDIR)$(datadir)/applications/
	$(INSTALL) -d $(DESTDIR)$(datadir)/metainfo
	$(INSTALL) -m 644 packaging/gleditor.metainfo.xml $(DESTDIR)$(datadir)/metainfo/
	$(INSTALL) -d $(DESTDIR)$(datadir)/icons/hicolor/256x256/apps
	$(INSTALL) -m 644 assets/logo.png $(DESTDIR)$(datadir)/icons/hicolor/256x256/apps/gleditor.png
	$(INSTALL) -d $(DESTDIR)$(mandir)/man1
	$(SED) 's,@DATADIR@,$(appdir),g' packaging/gleditor.1 > $(OBJDIR)/gleditor.1
	$(INSTALL) -m 644 $(OBJDIR)/gleditor.1 $(DESTDIR)$(mandir)/man1/gleditor.1
	$(SED) 's,@DATADIR@,$(appdir),g' packaging/xuzz.1 > $(OBJDIR)/xuzz.1
	$(INSTALL) -m 644 $(OBJDIR)/xuzz.1 $(DESTDIR)$(mandir)/man1/xuzz.1
	$(SED) 's,@DATADIR@,$(appdir),g' packaging/xudu.1 > $(OBJDIR)/xudu.1
	$(INSTALL) -m 644 $(OBJDIR)/xudu.1 $(DESTDIR)$(mandir)/man1/xudu.1

uninstall:
	$(RM) -f $(DESTDIR)$(bindir)/gleditor
	$(RM) -f $(DESTDIR)$(bindir)/xuzz
	$(RM) -f $(DESTDIR)$(bindir)/zigzag
	$(RM) -f $(DESTDIR)$(bindir)/xudu
	$(RM) -f $(DESTDIR)$(libdir)/$(notdir $(LIBREAL))
	$(RM) -f $(DESTDIR)$(libdir)/$(LIBNAME)
	$(RM) -f $(DESTDIR)$(libdir)/pkgconfig/gleditor.pc
	$(RM) -rf $(DESTDIR)$(includedir)/gleditor
	$(RM) -rf $(INSTALL_DATADIR)
	$(RM) -f $(DESTDIR)$(datadir)/applications/gleditor.desktop
	$(RM) -f $(DESTDIR)$(datadir)/metainfo/gleditor.metainfo.xml
	$(RM) -f $(DESTDIR)$(datadir)/icons/hicolor/256x256/apps/gleditor.png
	$(RM) -f $(DESTDIR)$(mandir)/man1/gleditor.1
	$(RM) -f $(DESTDIR)$(mandir)/man1/xuzz.1
	$(RM) -f $(DESTDIR)$(mandir)/man1/xudu.1

# A release tarball, which is what the distribution packages build from. The
# submodules are vendored dependencies rather than optional extras, so the
# archive has to carry them: `git archive` alone produces a tree that cannot be
# compiled. VERSION is written into the tarball because the unpacked copy has
# no git history to ask.
DIST_NAME := gleditor-$(VERS)
dist:
	@$(RM) -rf $(OBJDIR)/dist/$(DIST_NAME)
	@$(MKDIR) -p $(OBJDIR)/dist/$(DIST_NAME)
	git archive HEAD | tar -x -C $(OBJDIR)/dist/$(DIST_NAME)
	git submodule foreach --quiet \
	  'mkdir -p "$(CURDIR)/$(OBJDIR)/dist/$(DIST_NAME)/$$sm_path" && \
	   git archive HEAD | tar -x -C "$(CURDIR)/$(OBJDIR)/dist/$(DIST_NAME)/$$sm_path"'
	echo $(VERS) > $(OBJDIR)/dist/$(DIST_NAME)/VERSION
	tar -czf $(OBJDIR)/dist/$(DIST_NAME).tar.gz -C $(OBJDIR)/dist $(DIST_NAME)
	@echo "wrote $(OBJDIR)/dist/$(DIST_NAME).tar.gz"

$(OBJDIR)/%.o: %.cpp
	$(COMPILE.cpp) $(OUTPUT_OPTION) $<

# The rewritten target must carry the $(OBJDIR)/ prefix that $(OBJS) uses.
# Emitting a bare "tests/foo.o" attaches every header dependency to a target
# make never builds, so header edits silently produce a stale binary.
# -MP adds phony targets for the headers so that deleting one does not wedge
# the build with "No rule to make target".
# Dependencies must include this file itself: adding an include through an
# existing header otherwise leaves that new transitive dependency undiscovered.
# -MG lists a header that is not installed instead of failing on it. Every
# goal reads every .dep file, so without it building the editor alone would
# still need the Xanadu apps' headers (blake3.h, the ngtcp2 OpenSSL backend)
# on a system that cannot have them, such as Ubuntu 24.04. A source that
# really includes a missing header still fails, when it is compiled.
# DEP_DROP_MISSING then takes the missing headers back out. Left in, each
# names a file that never exists, with an empty -MP rule, so make counts it
# as remade on every pass, regenerates the .dep and restarts without end.
DEP_DROP_MISSING = awk 'function ex(f, l, r) { r = (getline l < f); close(f); return r >= 0 } \
  { out = ""; for (i = 1; i <= NF; i++) { t = $$i; \
      if (t == "\\") { out = out " \\"; continue } \
      if (t ~ /:$$/) { if (NF == 1 && !ex(substr(t, 1, length(t) - 1))) { out = ""; break } \
        out = out " " t; continue } \
      if (ex(t)) out = out " " t } \
    print substr(out, 2) }'
$(OBJDIR)/%.dep: %.cpp Makefile
	set -e; $(RM) -f $@; \
	$(REAL_CXX) -MM -MP -MG $(CXXFLAGS) $< > $@.$$$$; \
	$(DEP_DROP_MISSING) < $@.$$$$ | \
	  $(SED) 's,^\($(*F)\)\.o[ :]*,$(OBJDIR)/$*.o $(OBJDIR)/$*.j $@ : ,' > $@; \
	$(RM) -f $@.$$$$

$(OBJDIR)/%.j: %.cpp
	$(REAL_CXX) -MJ $@ $(CXXFLAGS) -E $< > /dev/null

# Allocation probes replace global operator new in their own translation unit.
# Keep that translation unit out of PGO generation/use so counter collection
# cannot create or consume a mismatched probe-main profile; the selected-mode
# engine objects remain the same ones linked into the regular applications.
$(PERF_PROBE_COUNT_OBJ): tools/performance-probe.cpp Makefile $(FLAGSTAMP)
	$(REAL_CXX) $(PERF_PROBE_COUNT_CXXFLAGS) -DGLEDITOR_PERF_ALLOC_PROBE=1 -c -o $@ $<

$(OBJDIR)/tools/performance-probe-counts.dep: tools/performance-probe.cpp Makefile
	$(REAL_CXX) -MM -MP -MT $(PERF_PROBE_COUNT_OBJ) \
	  -MT $(OBJDIR)/tools/performance-probe-counts.j -MT $@ \
	  $(PERF_PROBE_COUNT_CXXFLAGS) -DGLEDITOR_PERF_ALLOC_PROBE=1 $< > $@

$(OBJDIR)/tools/performance-probe-counts.j: tools/performance-probe.cpp Makefile
	$(REAL_CXX) -MJ $@ $(PERF_PROBE_COUNT_CXXFLAGS) \
	  -DGLEDITOR_PERF_ALLOC_PROBE=1 -E $< > /dev/null

# Same three rules as above, for the one vendored C source this tree
# compiles (thirdparty/zstd/contrib/seekable_format, see LIB_SRCS_C). Uses
# $(CC) and $(ZSTD_SEEKABLE_CFLAGS) rather than $(CXX)/$(CXXFLAGS): almost
# none of the C++-specific half of CXXFLAGS applies to this vendored C code,
# and the parts that do (debug/optimisation level) are pulled in via
# $(DEBUG_OPTS) directly instead.
# -fPIC as for the C++: these objects go into libgleditor.so, and a compiler
# that does not default to PIE (Fedora's under rpmbuild) would otherwise leave
# relocations a shared object cannot hold.
$(OBJDIR)/%.o: %.c
	$(CC) $(DEBUG_OPTS) -fPIC $(ZSTD_SEEKABLE_CFLAGS) -c -o $@ $<

$(OBJDIR)/%.dep: %.c Makefile
	set -e; $(RM) -f $@; \
	$(CC) -MM -MP $(ZSTD_SEEKABLE_CFLAGS) $< > $@.$$$$; \
	$(SED) 's,^\($(*F)\)\.o[ :]*,$(OBJDIR)/$*.o $(OBJDIR)/$*.j $@ : ,' < $@.$$$$ > $@; \
	$(RM) -f $@.$$$$

$(OBJDIR)/%.j: %.c
	$(CC) -MJ $@ $(ZSTD_SEEKABLE_CFLAGS) -E $< > /dev/null

# clang -MJ emits one trailing-comma-terminated object per file, so the comma on
# the final entry has to go: JSON has no trailing commas and clangd rejects the
# whole database when one is present.
$(OBJDIR)/compile_commands.json: $(JFILES)
	{ echo '['; cat $^ | $(SED) '$$ s/,[[:space:]]*$$//'; echo ']'; } > $@


.PHONY: clean doc run test profile shaders install uninstall dist lib \
	sanitize/address sanitize/address/run sanitize/thread sanitize/thread/run \
	sanitize/memory sanitize/memory/run \
	check analyze tidy scan-build cppcheck

# dist and clean compile nothing, and the .dep files are generated by running
# the compiler over every source. Including them for those goals meant `make
# dist` needed every header the build needs -- which is how the Arch package,
# whose only job at that point was to roll a tarball, failed on a missing
# dependency header. format, format-check and lint compile nothing either, and are
# meant to run on a checkout that has not installed the build dependencies at
# all.
ifeq (,$(filter clean dist,$(MAKECMDGOALS)))
ifneq (,$(filter-out $(NO_SDL_GOALS),$(or $(MAKECMDGOALS),all)))
ifneq (,$(filter perf-print-flags,$(MAKECMDGOALS)))
# The profile driver only queries expanded variables; do not remake included
# dependency files while answering this metadata request.
else
include $(DEPS)
endif
endif
endif

# This prepares a native, full-text reading fixture; navigation remains the
# program's normal member/occurrence, Cross, Enter and Origin controls.
.PHONY: prototype/kjv-links
prototype/kjv-links: xuzz
	python3 tools/create-kjv-link-prototype.py
