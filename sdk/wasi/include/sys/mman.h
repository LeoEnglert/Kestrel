/* Kestrel SDK overlay: memory mappings (sdk/wasi/kestrel_ipc.c, KST-196).
 * mmap gives zeroed memory, copies of files, and shared memory: a memfd
 * mapped with MAP_SHARED is the same memory in every program that maps it.
 * Protections are not enforced (mprotect succeeds). */
#ifndef _WASI_EMULATED_MMAN
#define _WASI_EMULATED_MMAN
#endif
#include_next <sys/mman.h>
#ifndef KESTREL_SYS_MMAN_H
#define KESTREL_SYS_MMAN_H
#ifndef MREMAP_MAYMOVE
#define MREMAP_MAYMOVE 1
#define MREMAP_FIXED 2
#endif
#ifndef F_SEAL_SEAL
#define F_SEAL_SEAL   0x0001
#define F_SEAL_SHRINK 0x0002
#define F_SEAL_GROW   0x0004
#define F_SEAL_WRITE  0x0008
#endif
#ifdef __cplusplus
extern "C" {
#endif
int memfd_create(const char *name, unsigned flags);
int madvise(void *addr, size_t len, int advice);
void *mremap(void *old, size_t old_len, size_t new_len, int flags, ...);
int mincore(void *addr, size_t len, unsigned char *vec);
#ifdef __cplusplus
}
#endif
#endif
