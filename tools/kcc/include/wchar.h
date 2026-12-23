/* kestrel-cc (KST-204): wasi-libc gets wint_t from clang's <stddef.h>
 * (__need_wint_t), which gnulib's own stddef.h (patch, coreutils) can skip
 * under gcc: defined here first, as wasi-libc's alltypes.h does. */
#ifndef __DEFINED_wint_t
typedef unsigned wint_t;
#define __DEFINED_wint_t
#endif
#include_next <wchar.h>
