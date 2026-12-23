#!/bin/sh
# The POSIX-threads variant of wasi-libc (KST-194) in $1 (default
# build/wasi/threads): $1/sysroot with include/ and lib/wasm32-wasip1-threads.
# Also links clang's wasm32 builtins for this target into setup.sh's
# resource dir. Built from the same wasi-libc commit as Debian/Ubuntu's wasi-libc package
# (0.0~git20250726.3f7eb4c), which ships no threads variant. The source is
# fetched once and checked against a pinned SHA-256.
set -eu
out=${1:-build/wasi/threads}
clang=${CLANG:-clang}
ver=$($clang -dumpversion | cut -d. -f1)
ar=$(command -v llvm-ar-"$ver" || command -v llvm-ar)
nm=$(command -v llvm-nm-"$ver" || command -v llvm-nm)
commit=3f7eb4c7d6ede4dde3c4bffa6ed14e8d656fe93f
sha=6bb86e09dc5ed43260e81176537d702568689cf4203b8beb1f505609c4139ca5
[ -f "$out/.ready" ] && exit 0
mkdir -p "$out"
out=$(cd "$out" && pwd)
tar="$out/wasi-libc-$commit.tar.gz"
if [ ! -f "$tar" ]; then
    curl -fsSL -o "$tar.part" "https://github.com/WebAssembly/wasi-libc/archive/$commit.tar.gz"
    mv "$tar.part" "$tar"
fi
echo "$sha  $tar" | sha256sum -c --quiet || { echo "wasi-libc: checksum mismatch" >&2; rm -f "$tar"; exit 1; }
rm -rf "$out/src" "$out/sysroot"
mkdir -p "$out/src"
tar xzf "$tar" -C "$out/src" --strip-components=1
make -C "$out/src" -j"$(nproc)" THREAD_MODEL=posix TARGET_TRIPLE=wasm32-wasip1-threads \
    CC="$clang" AR="$ar" NM="$nm" SYSROOT="$out/sysroot" >"$out/build.log" 2>&1 ||
    { tail -20 "$out/build.log" >&2; exit 1; }
rm -rf "$out/src"
# clang looks for this target's builtins here (setup.sh's resource dir)
res=$(dirname "$out")/res/lib
mkdir -p "$res/wasm32-unknown-wasip1-threads"
ln -sf ../wasi/libclang_rt.builtins-wasm32.a "$res/wasm32-unknown-wasip1-threads/libclang_rt.builtins.a"
touch "$out/.ready"
echo "wasi-libc (threads) ready in $out"
