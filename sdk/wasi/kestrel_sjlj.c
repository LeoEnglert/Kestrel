/* Kestrel SDK: setjmp/longjmp for WASI programs (KST-148).
 *
 * Programs are compiled with LLVM's Emscripten-style SjLj lowering
 * (-mllvm -enable-emscripten-sjlj, set by the SDK): a function that calls
 * setjmp records it with __wasm_setjmp and makes every call that might
 * longjmp through an import env.invoke_<sig>(fn, args...). The runtime runs
 * fn as a nested call (isolation-abi.md 8.4). longjmp sets __THREW__ and asks
 * the runtime to end the innermost invoke (kestrel.krt.krt_unwind); the
 * lowered code then sees __THREW__ and continues after the matching setjmp,
 * or passes the jump further out. The isolator needs no exception support:
 * unwinding is the runtime abandoning domain stack frames. */
#include <stdint.h>

#ifndef K_IMPORT
#ifdef __kestrel_native__
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif
#endif
void kestrel_unwind_import(void) K_IMPORT("kestrel.krt", "krt_unwind");

/* per thread in the threads build: a longjmp in one thread must not be seen
 * by another */
#ifdef _REENTRANT
#define SJLJ_TLS _Thread_local
#else
#define SJLJ_TLS
#endif
SJLJ_TLS uintptr_t __THREW__;
SJLJ_TLS int __threwValue;
static int temp_ret0;

void setThrew(uintptr_t threw, int value)
{
    if (__THREW__ == 0) {
        __THREW__ = threw;
        __threwValue = value;
    }
}

void setTempRet0(int v) { temp_ret0 = v; }
int getTempRet0(void) { return temp_ret0; }

/* jmp_buf contents (at least 16 bytes) */
struct kestrel_jmp {
    void *func_invocation_id;
    uint32_t label;
};

void __wasm_setjmp(void *env, uint32_t label, void *func_invocation_id)
{
    struct kestrel_jmp *jb = env;
    jb->func_invocation_id = func_invocation_id;
    jb->label = label;
}

uint32_t __wasm_setjmp_test(void *env, void *func_invocation_id)
{
    struct kestrel_jmp *jb = env;
    return jb->func_invocation_id == func_invocation_id ? jb->label : 0;
}

_Noreturn void emscripten_longjmp(uintptr_t env, int val)
{
    setThrew(env, val ? val : 1); /* longjmp(env, 0) makes setjmp return 1 */
    kestrel_unwind_import();
    __builtin_trap(); /* the runtime ends the program: no setjmp in progress */
}
