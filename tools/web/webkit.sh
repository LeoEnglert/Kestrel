#!/bin/sh
# Kestrel's Web Browser (WPE WebKit, built natively by kestrel-cc: KST-222)
# from nothing, step by step, on Ubuntu 26.04 (.github/workflows/browser.yml;
# also on any such computer):
#
#   tools/web/webkit.sh tools    the toolchain: wasi-libc, kestrel-cc's C and C++ libraries
#   tools/web/webkit.sh libs     the libraries WebKit needs (tools/debian/ndeb.py)
#   tools/web/webkit.sh webkit   WebKit, jsc and the browser (hours)
#   tools/web/webkit.sh pack     build/web/browser: programs/ and data/, as in /system
#
# Each step leaves what is finished alone, so a stopped one goes on. WebKit's
# own files are compiled again from fresh sources, through ccache if there is one.
set -eu
cd "$(dirname "$0")/../.."
N=build/debian-native

# in the order they need each other (DEB_DEPS_* in ports/debian/port.mk)
LIBS="zlib pcre2 libffi expat glib2.0 libpng1.6 freetype icu harfbuzz fontconfig libxml2 libjpeg-turbo libwebp
      sqlite3 nghttp2 brotli woff2 lcms2 libxslt libpsl openssl glib-networking libsoup3 libglvnd libepoxy
      libgpg-error libgcrypt20 libtasn1-6 libxkbcommon libwpe
      fonts-dejavu fonts-liberation fonts-android fonts-nanum shared-mime-info"

case "${1:-}" in
tools)
    make PORTS=0 build/wasi/.ready build/wasi/threads/.ready
    S=build/kcc/sysroot/lib/wasm32-wasip1-threads
    if [ ! -f "$S/libc++.a" ]; then
        # LLVM's source (checked against Debian's signed index), of which only the archive is used
        python3 tools/debian/deb.py fetch llvm-toolchain-22
        rm -rf build/debian/src/llvm-toolchain-22
        python3 -c 'import sys; sys.path.insert(0, "tools/debian"); import deb; deb.host_tools()'
        tools/kcc/build-libc.sh
        tools/kcc/build-libcxx.sh
        rm -rf build/kcc/llvm build/kcc/libcxx-build build/kcc/wlsrc
    fi
    # it works: a C and a C++ program, passed by the verifier
    t=$(mktemp -d)
    printf '#include <stdio.h>\nint main(void) { puts("C"); }\n' > "$t/a.c"
    printf '#include <string>\n#include <cstdio>\nint main() { std::string s = "C++"; puts(s.c_str()); }\n' > "$t/b.cpp"
    KCC_WORK="$t/w" tools/kcc/kcc -O2 "$t/a.c" -o "$t/a.kxe" 2> "$t/err" || {
        cat "$t/err" >&2 # and the instruction the verifier names
        at=$(sed -n 's/.*code offset \([0-9]*\).*/\1/p' "$t/err" | head -1)
        [ -z "$at" ] || sh tools/kcc/where.sh "$t/w" "$at" >&2
        exit 1
    }
    tools/kcc/kc++ -O2 "$t/b.cpp" -o "$t/b.kxe"
    ls -l "$t"/*.kxe
    rm -rf "$t"
    ;;
libs)
    for p in $LIBS; do
        [ -f "$N/out/$p/.ok" ] && continue
        python3 tools/debian/ndeb.py build "$p"
        rm -rf "${N:?}/src/$p"
    done
    ;;
webkit)
    [ -f "$N/out/wpewebkit/.ok" ] && [ -f "$N/out/wpewebkit/browser.kxe" ] && exit 0
    if command -v ccache > /dev/null; then
        # kcc is a script: what makes its output is hashed, not the script's date
        CCACHE_COMPILERCHECK="string:$(cat tools/kcc/kcc.py tools/kcc/krewrite.py tools/kcc/kcompat.h | sha256sum | cut -c1-64)"
        export CCACHE_COMPILERCHECK CCACHE_COMPILERTYPE=gcc CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache
    fi
    python3 tools/debian/ndeb.py build wpewebkit
    ;;
pack)
    O=build/web/browser
    rm -rf "$O" && mkdir -p "$O/programs" "$O/data"
    cp "$N/out/wpewebkit/browser.kxe" "$N/out/wpewebkit/jsc.kxe" "$O/programs/"
    # WebKit's processes are the same file under two more names (ports/debian/port.mk)
    for p in WPEWebProcess WPENetworkProcess; do ln "$O/programs/browser.kxe" "$O/programs/$p.kxe"; done
    for d in "$N"/out/*/data; do cp -r "$d/." "$O/data/"; done
    (cd "$O" && find . -type f | sort | xargs sha256sum) > "$O.sha256" && mv "$O.sha256" "$O/SHA256SUMS"
    # tar keeps the links: the browser is in it once
    tar -C "$O" -cf - . | zstd -q -T0 -19 -f -o build/web/browser.tar.zst
    ls -l "$O/programs" build/web/browser.tar.zst
    ;;
*)
    sed -n '2,14p' "$0" >&2
    exit 2
    ;;
esac
