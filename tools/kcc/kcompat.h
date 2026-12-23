/* kestrel-cc (KST-88): included before every file. The few WebAssembly
 * builtins wasi-libc uses, for native Kestrel programs. The heap (linear
 * memory) starts at window offset 0x40000000 and pointers are window offsets,
 * so a page count of the heap becomes an address by adding that offset. */
#ifndef KESTREL_KCOMPAT_H
#define KESTREL_KCOMPAT_H
#ifndef __ASSEMBLER__
/* clang predefines the printf formats of the integer types and wasi-libc's
 * <inttypes.h> uses them: here for gcc's x32 types (generated) */
#define __INT16_FMTd__ "hd"
#define __INT16_FMTi__ "hi"
#define __INT32_FMTd__ "d"
#define __INT32_FMTi__ "i"
#define __INT64_FMTd__ "lld"
#define __INT64_FMTi__ "lli"
#define __INT8_FMTd__ "hhd"
#define __INT8_FMTi__ "hhi"
#define __INTMAX_FMTd__ "lld"
#define __INTMAX_FMTi__ "lli"
#define __INTPTR_FMTd__ "d"
#define __INTPTR_FMTi__ "i"
#define __INT_FAST16_FMTd__ "d"
#define __INT_FAST16_FMTi__ "i"
#define __INT_FAST32_FMTd__ "d"
#define __INT_FAST32_FMTi__ "i"
#define __INT_FAST64_FMTd__ "lld"
#define __INT_FAST64_FMTi__ "lli"
#define __INT_FAST8_FMTd__ "hhd"
#define __INT_FAST8_FMTi__ "hhi"
#define __INT_LEAST16_FMTd__ "hd"
#define __INT_LEAST16_FMTi__ "hi"
#define __INT_LEAST32_FMTd__ "d"
#define __INT_LEAST32_FMTi__ "i"
#define __INT_LEAST64_FMTd__ "lld"
#define __INT_LEAST64_FMTi__ "lli"
#define __INT_LEAST8_FMTd__ "hhd"
#define __INT_LEAST8_FMTi__ "hhi"
#define __UINT16_FMTo__ "ho"
#define __UINT16_FMTu__ "hu"
#define __UINT16_FMTx__ "hx"
#define __UINT16_FMTX__ "hX"
#define __UINT32_FMTo__ "o"
#define __UINT32_FMTu__ "u"
#define __UINT32_FMTx__ "x"
#define __UINT32_FMTX__ "X"
#define __UINT64_FMTo__ "llo"
#define __UINT64_FMTu__ "llu"
#define __UINT64_FMTx__ "llx"
#define __UINT64_FMTX__ "llX"
#define __UINT8_FMTo__ "hho"
#define __UINT8_FMTu__ "hhu"
#define __UINT8_FMTx__ "hhx"
#define __UINT8_FMTX__ "hhX"
#define __UINTMAX_FMTo__ "llo"
#define __UINTMAX_FMTu__ "llu"
#define __UINTMAX_FMTx__ "llx"
#define __UINTMAX_FMTX__ "llX"
#define __UINTPTR_FMTo__ "o"
#define __UINTPTR_FMTu__ "u"
#define __UINTPTR_FMTx__ "x"
#define __UINTPTR_FMTX__ "X"
#define __UINT_FAST16_FMTo__ "o"
#define __UINT_FAST16_FMTu__ "u"
#define __UINT_FAST16_FMTx__ "x"
#define __UINT_FAST16_FMTX__ "X"
#define __UINT_FAST32_FMTo__ "o"
#define __UINT_FAST32_FMTu__ "u"
#define __UINT_FAST32_FMTx__ "x"
#define __UINT_FAST32_FMTX__ "X"
#define __UINT_FAST64_FMTo__ "llo"
#define __UINT_FAST64_FMTu__ "llu"
#define __UINT_FAST64_FMTx__ "llx"
#define __UINT_FAST64_FMTX__ "llX"
#define __UINT_FAST8_FMTo__ "hho"
#define __UINT_FAST8_FMTu__ "hhu"
#define __UINT_FAST8_FMTx__ "hhx"
#define __UINT_FAST8_FMTX__ "hhX"
#define __UINT_LEAST16_FMTo__ "ho"
#define __UINT_LEAST16_FMTu__ "hu"
#define __UINT_LEAST16_FMTx__ "hx"
#define __UINT_LEAST16_FMTX__ "hX"
#define __UINT_LEAST32_FMTo__ "o"
#define __UINT_LEAST32_FMTu__ "u"
#define __UINT_LEAST32_FMTx__ "x"
#define __UINT_LEAST32_FMTX__ "X"
#define __UINT_LEAST64_FMTo__ "llo"
#define __UINT_LEAST64_FMTu__ "llu"
#define __UINT_LEAST64_FMTx__ "llx"
#define __UINT_LEAST64_FMTX__ "llX"
#define __UINT_LEAST8_FMTo__ "hho"
#define __UINT_LEAST8_FMTu__ "hhu"
#define __UINT_LEAST8_FMTx__ "hhx"
#define __UINT_LEAST8_FMTX__ "hhX"
#ifdef __cplusplus /* the C11 spellings in C headers (clang accepts them in C++, g++ does not) */
#define _Static_assert static_assert
#define _Alignof alignof
#define _Alignas alignas
#define _Thread_local thread_local
#endif
#define __KESTREL_HEAP_PAGES0 (0x40000000 / 65536)
#ifndef __KCC_PREPROCESS_ONLY /* -E output (gperf, ...) is text: macros only; compiling it includes this again */
int __kestrel_mem_grow(int pages) __asm__("__kimp_kestrel.mem__grow");
static inline __attribute__((unused)) long __kestrel_wasm_grow(long n)
{
    int r = __kestrel_mem_grow((int)n);
    return r < 0 ? -1 : r + __KESTREL_HEAP_PAGES0;
}
#define __builtin_wasm_memory_grow(idx, n) __kestrel_wasm_grow(n)
#define __builtin_wasm_memory_size(idx) __kestrel_wasm_grow(0)

/* TLS (x86-64 variant II): a thread's block lies just below its thread
 * pointer, which the runtime keeps at [r14+32] (the one allowed read of it).
 * wasi-libc's "TLS base" is the start of that block. */
extern char __tls_size[], __tls_align[];
static inline __attribute__((unused)) unsigned long __kestrel_tls_align(void)
{
    unsigned long a = (unsigned long)__tls_align;
    return a < 16 ? 16 : a;
}
/* the block's size as the linker computes thread-pointer offsets: the TLS
 * size rounded up to the TLS segment's own alignment */
static inline __attribute__((unused)) unsigned long __kestrel_tls_aligned(void)
{
    unsigned long a = (unsigned long)__tls_align ? (unsigned long)__tls_align : 1;
    return ((unsigned long)__tls_size + a - 1) & ~(a - 1);
}
static inline __attribute__((unused)) void *__kestrel_tp(void)
{
    unsigned long long tp;
    __asm__ volatile("movq 32(%%r14), %0" : "=r"(tp));
    return (void *)(unsigned long)tp;
}
#define __builtin_wasm_tls_size() (__kestrel_tls_aligned() + 64)
#define __builtin_wasm_tls_align() __kestrel_tls_align()
#define __builtin_wasm_tls_base() ((void *)((char *)__kestrel_tp() - __kestrel_tls_aligned()))
/* futexes: the runtime's wait/notify (0 woken, 1 not equal, 2 timed out) */
int __kestrel_wait32(long long addr, int expected, long long timeout_ns) __asm__("__kimp_kestrel.thread__wait32");
int __kestrel_notify(long long addr, int count) __asm__("__kimp_kestrel.thread__notify");
#define __builtin_wasm_memory_atomic_wait32(p, v, t) __kestrel_wait32((long long)(unsigned long)(p), (v), (t))
#define __builtin_wasm_memory_atomic_notify(p, c) __kestrel_notify((long long)(unsigned long)(p), (int)(c))
#endif /* __KCC_PREPROCESS_ONLY */
#endif
#endif
