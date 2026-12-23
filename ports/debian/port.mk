# Debian packages rebuilt into Kestrel programs (KST-197, E23 route A):
# tools/debian/deb.py fetches the source from Debian stable (signature and
# hashes checked) and builds it with tools/debian/recipes/PKG.sh.
# DEB_PROGS_<pkg>: the programs a package gives (into /system/programs);
# DEB_DEPS_<pkg>: packages whose libraries it needs (build/debian/sysroot).
# Every program is isolated with --native-casts (C function pointer casts
# work as on Linux; isolation does not depend on it).
# (hello has a recipe as the pipeline check, but Kestrel has its own hello.)
# DEB_DATA_<pkg>: the package ships out/PKG/data into /system/data (set
# once a shipped program uses it: ICU's 32 MB come with the browser).
# DEB_LINKS_<pkg>: more names of the package's first program (hard links:
# one file, each name with its own permissions; WebKit's processes).
DEBIAN_PKGS := llvm-toolchain-22 zlib pcre2 libffi expat glib2.0 libpng1.6 freetype harfbuzz fontconfig \
               libxml2 libjpeg-turbo libwebp icu sqlite3 nghttp2 brotli woff2 lcms2 libxslt libpsl openssl \
               glib-networking libsoup3 libglvnd libepoxy libgpg-error libgcrypt20 libtasn1-6 \
               libxkbcommon libwpe fonts-dejavu fonts-liberation fonts-android fonts-nanum shared-mime-info wpewebkit lua5.4 bc
DEB_PROGS_lua5.4    := lua luac
DEB_PROGS_bc        := bc dc
DEB_PROGS_glib2.0   := glibcheck
DEB_DEPS_glib2.0    := zlib pcre2 libffi
DEB_DEPS_libpng1.6  := zlib
DEB_DEPS_freetype   := zlib libpng1.6
DEB_DEPS_harfbuzz   := freetype glib2.0 icu llvm-toolchain-22
DEB_DEPS_fontconfig := freetype expat
DEB_DEPS_libxml2    := zlib
DEB_DEPS_icu        := llvm-toolchain-22
DEB_DEPS_woff2      := brotli llvm-toolchain-22
DEB_DEPS_libxslt    := libxml2
DEB_DEPS_glib-networking := glib2.0 openssl
DEB_DEPS_libsoup3   := glib2.0 sqlite3 libpsl nghttp2 brotli glib-networking
DEB_PROGS_libsoup3  := netcheck
DEB_DEPS_libepoxy   := libglvnd
DEB_DEPS_libgcrypt20 := libgpg-error
DEB_DEPS_libwpe     := libxkbcommon libglvnd
DEB_DEPS_wpewebkit  := glib2.0 libsoup3 harfbuzz icu fontconfig libxml2 libxslt libjpeg-turbo libwebp lcms2 woff2 \
                       libepoxy libgcrypt20 libtasn1-6 libxkbcommon libwpe sqlite3 fonts-dejavu fonts-liberation shared-mime-info
DEB_PROGS_wpewebkit := browser jsc
DEB_LINKS_wpewebkit := WPEWebProcess WPENetworkProcess
WPE_SRCS := $(wildcard ports/wpe-kestrel/*.c ports/wpe-kestrel/*.h ports/wpe-kestrel/*.cpp) sdk/include/ui.h
# WebKit built natively with kestrel-cc (KST-222: python3 tools/debian/ndeb.py
# build wpewebkit; JavaScript about 6x faster): once it has passed its test
# (touch build/debian-native/out/wpewebkit/.tested), the system's browser
# and jsc are those, and the browser relinks natively
WK_NATIVE := build/debian-native/out/wpewebkit
ifneq ($(wildcard $(WK_NATIVE)/.tested),)
DEB_PROGS_wpewebkit :=
DEB_LINKS_wpewebkit :=
$(WK_NATIVE)/browser.kxe: tools/debian/browser.sh $(WPE_SRCS) tools/kcc/kcc.py
	KROOT=$(CURDIR) KNATIVE=1 TMPDIR=$(CURDIR)/build/tmp sh tools/debian/browser.sh
$(PROGS_OUT)/browser.kxe $(PROGS_OUT)/jsc.kxe: $(PROGS_OUT)/%.kxe: $(WK_NATIVE)/%.kxe
	cp $< $@
$(PROGS_OUT)/WPEWebProcess.kxe $(PROGS_OUT)/WPENetworkProcess.kxe: $(PROGS_OUT)/browser.kxe
	ln -f $< $@
PORT_KXES += $(foreach n,browser jsc WPEWebProcess WPENetworkProcess,$(PROGS_OUT)/$(n).kxe)
else
# the browser links on its own (tools/debian/browser.sh): a change to it
# does not rebuild WebKit
$(PROGS_OUT)/browser.kxe: build/debian/out/wpewebkit/browser.kxe
build/debian/out/wpewebkit/browser.kxe: build/debian/out/wpewebkit/.built tools/debian/browser.sh $(WPE_SRCS) $(ISO)
	KROOT=$(CURDIR) sh tools/debian/browser.sh
endif
# the browser's data: ICU (text), fonts with fontconfig, the MIME database
DEB_DATA_icu := 1
DEB_DATA_fontconfig := 1
DEB_DATA_fonts-dejavu := 1
DEB_DATA_fonts-liberation := 1
DEB_DATA_fonts-android := 1
DEB_DATA_fonts-nanum := 1
DEB_DATA_shared-mime-info := 1

DEB_TOOLS := tools/debian/deb.py tools/debian/env.sh tools/debian/kcc tools/debian/cmake/kestrel.cmake \
             tools/debian/cmake/unix.cmake $(wildcard tools/debian/libffi-wasm/*) $(wildcard tools/debian/checks/*)

define DEB_RULE
build/debian/out/$(1)/.built: tools/debian/recipes/$(1).sh $(DEB_TOOLS) $(WASI_DEPS_T) \
        $(foreach d,$(DEB_DEPS_$(1)),build/debian/out/$(d)/.built) | $(WASI_T_READY) $(ISO)
	python3 tools/debian/deb.py build $(1)
	touch $$@
# a new Isolator isolates the built programs again (no rebuild from source)
$(foreach n,$(DEB_PROGS_$(1)),$(PROGS_OUT)/$(n).kxe): $(PROGS_OUT)/%.kxe: build/debian/out/$(1)/.built $(ISO)
	@if [ build/debian/out/$(1)/$$*.kxe -nt $(ISO) ]; then cp build/debian/out/$(1)/$$*.kxe $$@; else \
	  $(ISO) --native-casts --map build/debian/out/$(1)/$$*.map -n $$* build/debian/out/$(1)/$$*.wasm \
	    -o build/debian/out/$(1)/$$*.kxe && cp build/debian/out/$(1)/$$*.kxe $$@; fi
PORT_KXES += $(foreach n,$(DEB_PROGS_$(1)),$(PROGS_OUT)/$(n).kxe)
$(foreach n,$(DEB_LINKS_$(1)),$(PROGS_OUT)/$(n).kxe): $(PROGS_OUT)/$(firstword $(DEB_PROGS_$(1))).kxe
	ln -f $$< $$@
PORT_KXES += $(foreach n,$(DEB_LINKS_$(1)),$(PROGS_OUT)/$(n).kxe)
PORT_FILES += build/debian/out/$(1)/.built
ifneq ($(DEB_DATA_$(1)),)
PORT_FILES += $(PROGS_OUT)/data/.$(1)
$(PROGS_OUT)/data/.$(1): build/debian/out/$(1)/.built
	mkdir -p $(PROGS_OUT)/data && cp -r build/debian/out/$(1)/data/. $(PROGS_OUT)/data/ && touch $$@
endif
endef
$(foreach p,$(DEBIAN_PKGS),$(eval $(call DEB_RULE,$(p))))
