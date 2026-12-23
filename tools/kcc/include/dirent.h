/* kestrel-cc (KST-204): wasi-libc has its own opendirat(int, const char *)
 * (in libc.a's at_fdcwd.o, beside other functions), a name gnulib uses for
 * another function (tar, patch): the program's opendirat is renamed, so the
 * two never meet at the link. */
#include_next <dirent.h>
#ifndef KCC_DIRENT_H
#define KCC_DIRENT_H
#define opendirat kcc_gnulib_opendirat
#endif
