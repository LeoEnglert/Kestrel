/* Kestrel SDK: musl's Linux layout (128 bytes) instead of wasi-libc's one
 * byte, so every signal number fits (kestrel_signal.c). */
#ifndef __wasilibc___typedef_sigset_t_h
#define __wasilibc___typedef_sigset_t_h
typedef struct __sigset_t { unsigned long __bits[128 / sizeof(long)]; } sigset_t;
#endif
