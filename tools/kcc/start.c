/* kestrel-cc (KST-88): program start. Copies the initial data into the heap
 * (kestrel.ld), runs the constructors, then main through wasi-libc's
 * __main_void (arguments from the runtime) and exit. */
#include <stddef.h>
extern char __data_start[], __data_end[], __data_lma[];
typedef void (*kfn)(void);
extern kfn __init_array_start[], __init_array_end[];
int main(int argc, char **argv, char **envp); /* envp too: GNU make reads it (a two-argument main ignores it) */
extern char **__wasilibc_environ;
int __main_argc_argv(int argc, char **argv) { return main(argc, argv, __wasilibc_environ); }
void __wasi_init_tp(void);
int __main_void(void);                   /* wasi-libc: arguments from the runtime, then main */
void __wasilibc_initialize_environ(void); /* wasi-libc: the environment from the runtime */
/* __wasilibc_environ unset: -1 (lazy) or NULL (environ used: filled by a later constructor) */
__attribute__((noreturn)) void exit(int code);
/* TLS of the main task (x86-64 variant II): the block lies below the thread
 * pointer, which points at itself; the runtime keeps it at [r14+32]. */
extern char __tdata_start[], __tdata_end[], __tls_size[], __tls_align[];
void __kestrel_set_tp(long long tp) __asm__("__kimp_kestrel.thread__set_tp");
static char tls_main[4096] __attribute__((aligned(64)));
void *__kestrel_tls_init(char *mem, size_t memsize)
{
    size_t align = __kestrel_tls_align(), size = __kestrel_tls_aligned();
    if (size + 64 + align > memsize) return 0;
    char *blk = (char *)(((size_t)mem + align - 1) & ~(align - 1));
    char *tp = blk + size;
    for (size_t i = 0; i < size; i++) blk[i] = 0;
    for (size_t i = 0; i < (size_t)(__tdata_end - __tdata_start); i++) blk[i] = __tdata_start[i];
    *(void **)tp = tp;
    return tp;
}

__attribute__((section(".text.kentry"))) int _start(void)
{
    char *d = __data_start, *s = __data_lma;
    for (size_t n = (size_t)(__data_end - __data_start); n; n--) *d++ = *s++; /* bss: the heap starts zeroed */
    void *tp = __kestrel_tls_init(tls_main, sizeof tls_main);
    if (!tp) return 70;
    __kestrel_set_tp((long long)(size_t)tp);
    __wasi_init_tp(); /* the main thread's struct pthread (a TLS variable) */
    /* the environment before the constructors: the SDK's first one moves
     * to $PWD, and wasi-libc fills environ only in a later one when the
     * program uses environ (getenv found nothing: every program that starts
     * others stayed in "/") */
    if (!__wasilibc_environ || __wasilibc_environ == (char **)-1) __wasilibc_initialize_environ();
    for (kfn *f = __init_array_start; f < __init_array_end; f++) (*f)();
    exit(__main_void());
}
