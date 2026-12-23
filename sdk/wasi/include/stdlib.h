/* Kestrel SDK overlay: wasi-libc's stdlib.h plus the temporary-file
 * functions it leaves out (sdk/wasi/kestrel_stdlib.c). */
#include_next <stdlib.h>
#ifndef KESTREL_STDLIB_H
#define KESTREL_STDLIB_H
#ifdef __cplusplus
extern "C" {
#endif
int mkstemp(char *tmpl);
int mkstemps(char *tmpl, int suffixlen);
/* flags: O_CLOEXEC, O_APPEND, ... added to the open */
int mkostemp(char *tmpl, int flags);
int mkostemps(char *tmpl, int suffixlen, int flags);
char *mkdtemp(char *tmpl);
/* secure_getenv: getenv (Kestrel programs never run with raised rights) */
char *secure_getenv(const char *name);
/* system(3) runs the command with the Kestrel shell (kestrel_proc.c) */
#ifdef __cplusplus
}
#endif
#endif
