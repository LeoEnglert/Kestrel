# GNU make (KST-172): make as a Kestrel program, so Kestrel's programs build
# inside Kestrel (/system/src). Native only (ndeb.py). It starts its commands
# with posix_spawn (Kestrel's kestrel.proc.spawn); its shell is Kestrel's
# shell (SHELL = shell), which runs a recipe line with -c.
# Debian's source leaves out the manual; configure still names doc/Makefile
[ -f doc/Makefile.in ] || { mkdir -p doc; printf 'all install install-strip check clean distclean mostlyclean maintainer-clean info dvi pdf html install-info uninstall:\n\t@:\n' > doc/Makefile.in; }
# wasi-libc's struct dirent ends in a flexible d_name[]: where the name starts
sed -i 's/sizeof (\*d) - sizeof (d->d_name) + len/offsetof (struct dirent, d_name) + len/' src/dir.c
grep -q 'offsetof (struct dirent, d_name)' src/dir.c
# Kestrel has no signals: with -j, make waits for a job token in pselect and
# counts on SIGCHLD to wake it when a job ends -- it would wait forever. A
# 50 ms timeout instead: make looks for ended jobs and tries again.
sed -i '/^jobserver_acquire (int timeout)/,/pselect (/{s/^  if (timeout)$/  if (1) \/* Kestrel: no SIGCHLD *\//;s/spec.tv_sec = 1;/spec.tv_sec = 0;/;s/spec.tv_nsec = 0;/spec.tv_nsec = timeout ? 1000000000 - 1 : 50000000;/}' src/posixos.c
grep -q 'if (1) /\* Kestrel: no SIGCHLD' src/posixos.c
mkdir -p kbuild && cd kbuild
cat > kcompat.c <<'C'
#include <sys/types.h>
mode_t umask(mode_t mask) { (void)mask; return 022; }
#include <stdlib.h>
char *getlogin(void) { char *u = getenv("USER"); return u ? u : "user"; }
C
"$CC" $CFLAGS -c kcompat.c -o kcompat.o
ar rc libkcompat.a kcompat.o
export LIBS="-L$PWD -lkcompat"
(cd .. && for f in $(find . -name config.sub); do cp "$KROOT/build/debian/tools/config.sub" "$f"; done)
# old K&R declarations (extern char *getenv ();): C17, not the compiler's C23
export CFLAGS="$CFLAGS -std=gnu17"
../configure --host=$HOST --build="$(sh "$KROOT/build/debian/tools/config.guess")" --prefix=/usr \
    --disable-nls --without-guile --disable-load --enable-posix-spawn MAKEINFO=true \
    ac_cv_func_fork=no ac_cv_func_vfork=no ac_cv_func_fork_works=no ac_cv_func_vfork_works=no
# the generated files are in the source; unpacking only changed their times
M="MAKEINFO=true ACLOCAL=true AUTOCONF=true AUTOMAKE=true AUTOHEADER=true"
make -j"$NPROC" -C lib $M && make -j"$NPROC" $M make
k_program make make
