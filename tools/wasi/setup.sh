#!/bin/sh
# Prepares the WASI toolchain for ported C programs (wasi-libc + clang's
# wasm32 builtins) in $1 (default build/wasi), without root:
#   $1/sysroot   wasi-libc headers and libraries (include/, lib/wasm32-wasi/)
#   $1/res       a clang resource dir: the host clang's headers + wasi builtins
# Uses the installed Ubuntu packages (wasi-libc, libclang-rt-NN-dev-wasm32)
# when present, otherwise downloads the same packages with `apt-get download`
# (no installation, no sudo) and unpacks them.
set -eu
out=${1:-build/wasi}
clang=${CLANG:-clang}
resdir=$($clang -print-resource-dir)
ver=$($clang -dumpversion | cut -d. -f1)
[ -f "$out/.ready" ] && exit 0
mkdir -p "$out"
rt=wasi/libclang_rt.builtins-wasm32.a
if [ -d /usr/share/wasi-sysroot ] || [ -f /usr/lib/wasm32-wasi/libc.a ]; then
    sys=/
else
    sys=$out/pkg
    mkdir -p "$out/debs" "$sys"
    (cd "$out/debs" && apt-get download wasi-libc)
    for d in "$out"/debs/*.deb; do dpkg-deb -x "$d" "$sys"; done
fi
if [ ! -f "$resdir/lib/$rt" ]; then
    mkdir -p "$out/debs" "$out/rt"
    (cd "$out/debs" && apt-get download "libclang-rt-$ver-dev-wasm32")
    dpkg-deb -x "$out"/debs/libclang-rt-"$ver"-dev-wasm32_*.deb "$out/rt"
    rtfile=$(find "$out/rt" -name libclang_rt.builtins-wasm32.a | head -1)
else
    rtfile=$resdir/lib/$rt
fi
rm -rf "$out/sysroot" "$out/res"
mkdir -p "$out/sysroot/lib" "$out/res/lib/wasi"
ln -s "$(cd "$sys/usr/include/wasm32-wasi" && pwd)" "$out/sysroot/include"
ln -s "$(cd "$sys/usr/lib/wasm32-wasi" && pwd)" "$out/sysroot/lib/wasm32-wasi"
ln -s "$resdir/include" "$out/res/include"
ln -s "$(cd "$(dirname "$rtfile")" && pwd)/$(basename "$rtfile")" "$out/res/lib/$rt"
touch "$out/.ready"
echo "WASI toolchain ready in $out"
