/* Kestrel SDK: setjmp/longjmp (KST-148). The SDK compiles with LLVM's
 * Emscripten-style SjLj lowering, which turns these calls into runtime
 * nested calls (sdk/wasi/kestrel_sjlj.c); no wasm exception handling. */
#ifdef __kestrel_native__ /* kestrel-cc: real setjmp/longjmp (tools/kcc/rt/setjmp.s) */
#include_next <setjmp.h>
#elif !defined(KESTREL_SETJMP_H)
#define KESTREL_SETJMP_H
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned long long __kestrel_jmp_buf[4];
typedef __kestrel_jmp_buf jmp_buf;
typedef __kestrel_jmp_buf sigjmp_buf;
int setjmp(jmp_buf) __attribute__((__returns_twice__));
_Noreturn void longjmp(jmp_buf, int);
/* no signals to save on Kestrel */
#define _setjmp(b) setjmp(b)
#define _longjmp(b, v) longjmp(b, v)
#define sigsetjmp(b, s) setjmp(b)
#define siglongjmp(b, v) longjmp(b, v)
#ifdef __cplusplus
}
#endif
#endif
