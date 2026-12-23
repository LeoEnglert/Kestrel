# Links Kestrel's web browser, the program "browser" (ports/wpe-kestrel: Kestrel's WPE platform,
# the browser, WebKit's process entry points) against the WebKit the
# wpewebkit recipe built into the sysroot, and isolates it. Its own step, so
# a change to the browser relinks in a minute instead of rebuilding WebKit.
# Run with KROOT set (tools/debian/recipes/wpewebkit.sh, ports/debian/port.mk).
set -eu
OUT="$KROOT/build/debian/out/wpewebkit"
. "$KROOT/tools/debian/env.sh"
if [ "${KNATIVE:-}" = 1 ]; then # the native build (tools/debian/ndeb.py): kestrel-cc, its sysroot and output
    OUT="$KROOT/build/debian-native/out/wpewebkit"
    PKG=wpewebkit
    . "$KROOT/tools/debian/native/env.sh"
fi
P="$KROOT/ports/wpe-kestrel"
mkdir -p "$OUT"
# C++'s library as WebKit needs it; the program is also WebKit's web and
# network process (processes.cpp), installed under those names as hard links
$CXX $CXXFLAGS -x c "$P/wpe-kestrel.c" -x c "$P/browser.c" -x c "$P/pasteboard.c" -x c++ "$P/processes.cpp" -x none \
    -I"$P" -idirafter "$KROOT/sdk/include" $($PKG_CONFIG --cflags wpe-webkit-kestrel glib-2.0 libsoup-3.0 wpe-1.0) \
    $($PKG_CONFIG --libs wpe-webkit-kestrel) -o "$OUT/browser.link.wasm"
k_program "$OUT/browser.link.wasm" browser
rm -f "$OUT/browser.link.wasm"
