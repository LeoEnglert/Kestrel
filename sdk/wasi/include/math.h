/* Kestrel SDK overlay: wasi-libc's <math.h> plus C23's roundeven (wasm's
 * nearest: halves to even) */
#include_next <math.h>
#ifndef KESTREL_MATH_H
#define KESTREL_MATH_H
#ifndef roundeven
static inline double roundeven(double x) { return __builtin_roundeven(x); }
static inline float roundevenf(float x) { return __builtin_roundevenf(x); }
#endif
#endif
