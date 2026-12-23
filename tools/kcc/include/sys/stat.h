/* kestrel-cc (KST-204): umask, which wasi-libc leaves out (tools/kcc/rt/posix.c) */
#include_next <sys/stat.h>
#ifndef KCC_UMASK_DECLARED
#define KCC_UMASK_DECLARED
#ifdef __cplusplus
extern "C"
#endif
mode_t umask(mode_t);
#endif
