/* Kestrel SDK overlay: wasi-libc's stdio.h plus popen/pclose
 * (sdk/wasi/kestrel_proc.c: the command runs in the Kestrel shell). */
#include_next <stdio.h>
#ifndef KESTREL_STDIO_H
#define KESTREL_STDIO_H
#ifdef __cplusplus
extern "C" {
#endif
FILE *popen(const char *cmd, const char *mode);
int pclose(FILE *f);
#ifdef __cplusplus
}
#endif
#endif
