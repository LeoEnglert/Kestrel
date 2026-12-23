/* kestrel-cc (KST-204): wasi-libc's open flags are casts
 * ((__wasi_fdflags_t)(1 << 2)), which `#if O_NONBLOCK` cannot read (gzip,
 * coreutils' gnulib): the same values as plain numbers. */
#include_next <fcntl.h>
#undef O_APPEND
#undef O_DSYNC
#undef O_NONBLOCK
#undef O_RSYNC
#undef O_SYNC
#undef O_CREAT
#undef O_DIRECTORY
#undef O_EXCL
#undef O_TRUNC
#define O_APPEND    (1 << 0)
#define O_DSYNC     (1 << 1)
#define O_NONBLOCK  (1 << 2)
#define O_RSYNC     (1 << 3)
#define O_SYNC      (1 << 4)
#define O_CREAT     (1 << 12)
#define O_DIRECTORY (2 << 12)
#define O_EXCL      (4 << 12)
#define O_TRUNC     (8 << 12)
