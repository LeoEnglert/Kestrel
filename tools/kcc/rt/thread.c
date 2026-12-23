/* Native threads for kestrel-cc programs (KST-88), the wasi-threads model of
 * wasi-libc: pthread_create gives the runtime (wasi.thread-spawn) a block of
 * start arguments; the runtime starts a task with its own stack at the
 * image's $thread export, __kestrel_thread, with rdi = tid | args << 32. */
#include <stdint.h>
#include <string.h>

struct start_args { void *stack; void *tls_base; void *(*start_func)(void *); void *start_arg; };
extern volatile int __thread_list_lock;
void __wasi_thread_start_C(int tid, void *p);
void __kestrel_set_tp(long long tp) __asm__("__kimp_kestrel.thread__set_tp");
extern char __tdata_start[], __tdata_end[];

/* a new thread's TLS block at mem (aligned): the initial image, zeros, and
 * the thread pointer right after the block, pointing at itself */
void __wasm_init_tls(void *mem)
{
    char *blk = mem;
    unsigned long size = __kestrel_tls_aligned(), init = (unsigned long)(__tdata_end - __tdata_start);
    memcpy(blk, __tdata_start, init);
    memset(blk + init, 0, size - init);
    *(void **)(blk + size) = blk + size;
}

__attribute__((used)) void __kestrel_thread(unsigned long long a)
{
    int tid = (int)(uint32_t)a;
    struct start_args *s = (struct start_args *)(uintptr_t)(a >> 32);
    __kestrel_set_tp((long long)(uintptr_t)((char *)s->tls_base + __kestrel_tls_aligned()));
    __wasi_thread_start_C(tid, s);
    __atomic_store_n(&__thread_list_lock, 0, __ATOMIC_SEQ_CST); /* as wasi_thread_start does */
    __builtin_wasm_memory_atomic_notify((int *)&__thread_list_lock, 1);
}

/* pthread_create refers to it so that the wasm export is linked */
void wasi_thread_start(int tid, void *p) { (void)tid; (void)p; }
