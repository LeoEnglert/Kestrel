# e2fsprogs (KST-175): mke2fs as a Kestrel program, so Kestrel builds its own
# disk image inside Kestrel (mke2fs -t ext4 -d FOLDER FILE SIZE, as the build
# machine's tools/vm/build-image.sh does). Native only (ndeb.py). Only mke2fs:
# the libraries it needs, no fsck, no daemons, no FUSE. Without net/if.h:
# wasi-libc has no network interfaces (the UUID uses random numbers).
k_config_sub
mkdir -p kbuild && cd kbuild
# what wasi-libc leaves out: umask (Kestrel's files get their modes as
# given); a macro, as the test programs link without $(LIBS)
cat > kcompat.h <<'C'
#include <sys/types.h>
#include <sys/stat.h>
#define umask(m) ((mode_t)022)
C
export CFLAGS="$CFLAGS -include $PWD/kcompat.h"
# and for mke2fs: alarm (no signals: "Proceed anyway?" waits without a
# timeout), the device numbers' halves (glibc's layout)
cat > kcompat.c <<'C'
unsigned alarm(unsigned s) { (void)s; return 0; }
unsigned major(unsigned long long d) { return (unsigned)(((d >> 32) & 0xfffff000u) | ((d >> 8) & 0xfffu)); }
unsigned minor(unsigned long long d) { return (unsigned)(((d >> 12) & 0xffffff00u) | (d & 0xffu)); }
unsigned long long makedev(unsigned a, unsigned i) {
    return ((unsigned long long)(a & 0xfffff000u) << 32) | ((unsigned long long)(a & 0xfffu) << 8) |
           ((unsigned long long)(i & 0xffffff00u) << 12) | (i & 0xffu);
}
C
"$CC" -O2 -c kcompat.c -o kcompat.o
ar rc libkcompat.a kcompat.o
../configure --host=$HOST --build="$(sh "$KROOT/build/debian/tools/config.guess")" --prefix=/usr \
    --disable-nls --disable-fuse2fs --disable-e2initrd-helper --disable-uuidd --disable-fsck \
    --disable-debugfs --disable-imager --disable-resizer --disable-defrag --disable-tls --disable-backtrace \
    --disable-mmp --disable-tdb --disable-bmap-stats --disable-elf-shlibs --disable-bsd-shlibs \
    --without-libarchive --without-pthread --disable-threads \
    ac_cv_func_fork=no ac_cv_func_vfork=no ac_cv_header_net_if_h=no ac_cv_header_net_if_dl_h=no
make -j"$NPROC" libs
make -j"$NPROC" -C misc mke2fs SYSLIBS="-L$PWD -lkcompat"
k_program misc/mke2fs mke2fs
# mkimage (tools/selfhost/mkimage.c): fills the image from several folders
"$CC" $CFLAGS -I. -Ilib -I../lib -I../misc "$KROOT/tools/selfhost/mkimage.c" misc/create_inode.o misc/create_inode_libarchive.o \
    lib/libsupport.a lib/libext2fs.a lib/libcom_err.a lib/libe2p.a lib/libuuid.a -L"$PWD" -lkcompat -o mkimage.kxe
k_program mkimage.kxe mkimage
