/* Kestrel glue for xcc's wcc (forced into every wcc source file): temporary
 * files go to $TMPDIR or the user's appdata/wcc folder, not /tmp (a Linux
 * folder programs cannot see). The host build (a build tool) keeps /tmp. */
#ifndef KESTREL_WCC_H
#define KESTREL_WCC_H
#include <stddef.h>
#include <stdio.h>
#ifdef __wasm__
FILE *kestrel_tmpfile(void);
void kestrel_tmpname(char *buf, size_t n); /* "DIR/xcc-XXXXXX.o", for mkstemps(buf, 2) */
#define tmpfile kestrel_tmpfile
#else
static inline void kestrel_tmpname(char *buf, size_t n) { snprintf(buf, n, "/tmp/xcc-XXXXXX.o"); }
#endif
#endif
