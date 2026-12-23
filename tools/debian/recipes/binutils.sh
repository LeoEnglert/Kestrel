# binutils (KST-173): GNU as and ld as Kestrel programs, so kestrel-cc runs
# inside Kestrel. Native only (ndeb.py): the target is x86-64 ELF, the code
# kestrel-cc makes; gas gets LLVM's ".bundle_lock align_to_end" (calls end
# at a bundle's end: return addresses are bundle starts), see
# tools/debian/patches/binutils-bundle-align-to-end.py.
python3 "$KROOT/tools/debian/patches/binutils-bundle-align-to-end.py" .
mkdir -p kbuild && cd kbuild
# what wasi-libc lacks: Kestrel has no file mode creation mask
cat > kcompat.c <<'C'
#include <sys/types.h>
mode_t umask(mode_t mask) { (void)mask; return 022; }
C
"$CC" $CFLAGS -c kcompat.c -o kcompat.o
ar rc libkcompat.a kcompat.o
export LIBS="-L$PWD -lkcompat"
k_config_sub() { :; }
(cd .. && for f in $(find . -name config.sub); do cp "$KROOT/build/debian/tools/config.sub" "$f"; done)
../configure --host=$HOST --build="$(sh "$KROOT/build/debian/tools/config.guess")" --target=x86_64-linux-gnu \
    --prefix=/usr --disable-nls --disable-werror --disable-gdb --disable-gdbserver --disable-sim --disable-gprof \
    --disable-gprofng --disable-binutils --disable-libctf --disable-plugins --disable-shared --enable-static \
    --without-zstd --without-debuginfod --disable-readline --without-system-zlib --disable-lto \
    --enable-targets=x86_64-linux-gnu,x86_64-linux-gnux32 --enable-gold=no --enable-ld=yes MAKEINFO=true
make -j"$NPROC" MAKEINFO=true all-gas all-ld
k_program gas/as-new as
k_program ld/ld-new ld
