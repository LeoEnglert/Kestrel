# gcc-15 (KST-173; Debian forky, see tools/debian/ndeb.py NEXT): GCC's compilers proper, cc1 (C) and cc1plus (C++), as
# Kestrel programs, so kestrel-cc runs inside Kestrel. Native only (ndeb.py).
# kestrel-cc is the driver (it runs cc1, the rewriter, as and ld itself), so
# gcc's own driver (fork/exec) is not built. Target: x86-64 (kestrel-cc
# compiles with -mx32). gmp, mpfr and mpc are built in the tree from their
# Debian sources. No mmap: Kestrel's is not page aligned, which GCC's
# collector needs; it takes its pages from malloc then.
tar xf gcc-15.*-dfsg.tar.xz
cd gcc-15.*/
for p in gmp:gmp mpfr4:mpfr mpclib3:mpc; do
    d=$(python3 -c "import sys; sys.path.insert(0, '$KROOT/tools/debian'); import ndeb; print(ndeb.deb.fetch('${p%%:*}')[0])" | tail -1)
    ln -sfn "$d" "${p#*:}"
done
# Debian's gmp leaves out its manual; its configure still names doc/Makefile
[ -f gmp/doc/Makefile.in ] || { mkdir -p gmp/doc; printf 'all install install-strip check clean distclean mostlyclean maintainer-clean info dvi pdf html install-info uninstall:\n\t@:\n' > gmp/doc/Makefile.in; }
(for f in $(find . -name config.sub); do cp "$KROOT/build/debian/tools/config.sub" "$f"; done)
mkdir -p kbuild && cd kbuild
cat > kcompat.c <<'C'
#include <sys/types.h>
mode_t umask(mode_t mask) { (void)mask; return 022; }
C
"$CC" $CFLAGS -c kcompat.c -o kcompat.o
ar rc libkcompat.a kcompat.o
export LIBS="-L$PWD -lkcompat"
export gcc_cv_func_mmap_anon=no gcc_cv_func_mmap_dev_zero=no gcc_cv_func_mmap_file=no
BUILD=$(sh "$KROOT/build/debian/tools/config.guess")
../configure --build=$BUILD --host=$HOST --target=x86_64-linux-gnu --prefix=/usr \
    --enable-languages=c,c++ --disable-bootstrap --disable-multilib --disable-nls --disable-plugin --disable-lto \
    --disable-libsanitizer --disable-libquadmath --disable-libgomp --disable-libssp --disable-libvtv \
    --disable-libatomic --disable-libitm --disable-threads --disable-shared --enable-checking=release \
    --without-zstd --without-isl --with-system-zlib=no --disable-assembly \
    CC_FOR_BUILD=gcc CXX_FOR_BUILD=g++ MAKEINFO=true \
    gcc_cv_func_mmap_anon=no gcc_cv_func_mmap_dev_zero=no gcc_cv_func_mmap_file=no
make -j"$NPROC" MAKEINFO=true configure-gcc all-gmp all-mpfr all-mpc all-libiberty all-libcpp all-libdecnumber all-libbacktrace all-build-libiberty all-build-libcpp all-build-fixincludes all-libcody
# the generators run on the build machine: its compilers (the top level passes them; make -C gcc does not)
GCCMK="CC_FOR_BUILD=gcc CXX_FOR_BUILD=g++ CFLAGS_FOR_BUILD=-O2 CXXFLAGS_FOR_BUILD=-O2 LDFLAGS_FOR_BUILD="
make -j"$NPROC" -C gcc MAKEINFO=true $GCCMK cc1 cc1plus
# GCC's own headers (stddef.h, stdarg.h, the x86 intrinsics) for
# /system/sdk/kcc/include/gcc, as GCC installs them for x86-64 (its
# stmp-int-hdrs step runs the new driver, which is a Kestrel program)
mkdir -p "$OUT/include"
cp ../gcc/ginclude/*.h ../gcc/config/i386/*intrin.h ../gcc/config/i386/cpuid.h ../gcc/config/i386/mm3dnow.h "$OUT/include/"
cp ../gcc/config/i386/pmm_malloc.h "$OUT/include/mm_malloc.h"
cp ../gcc/ginclude/stdint-wrap.h "$OUT/include/stdint.h"
# limits.h as GCC makes it (no fixincludes): its own limits, then the C library's
cat ../gcc/limitx.h ../gcc/glimits.h ../gcc/limity.h > "$OUT/include/limits.h"
cp ../gcc/gsyslimits.h "$OUT/include/syslimits.h"
rm -f "$OUT/include/unwind-arm-common.h" "$OUT/include/stdint-wrap.h"
k_program gcc/cc1 cc1
k_program gcc/cc1plus cc1plus
