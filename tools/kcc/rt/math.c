/* C23 math that wasi-libc lacks; wasm has them as instructions (f64.nearest),
 * natively they are rint in the default rounding mode, which rounds halves
 * to even. JavaScriptCore's WebAssembly interpreter uses them. */
#include <math.h>

double roundeven(double x) { return rint(x); }
float roundevenf(float x) { return rintf(x); }

/* wasi-libc's fmin/fmax (and code written for wasm) call wasm's min/max
 * instructions as __builtin_wasm_*; natively they are plain functions.
 * IEEE 754-2019 minimum/maximum: NaN wins, -0 is less than +0. */
float __builtin_wasm_min_f32(float, float);
float __builtin_wasm_max_f32(float, float);
double __builtin_wasm_min_f64(double, double);
double __builtin_wasm_max_f64(double, double);
float __builtin_wasm_min_f32(float x, float y) { if (x != x || y != y) return x + y; if (x == y) return signbit(x) ? x : y; return x < y ? x : y; }
float __builtin_wasm_max_f32(float x, float y) { if (x != x || y != y) return x + y; if (x == y) return signbit(x) ? y : x; return x > y ? x : y; }
double __builtin_wasm_min_f64(double x, double y) { if (x != x || y != y) return x + y; if (x == y) return signbit(x) ? x : y; return x < y ? x : y; }
double __builtin_wasm_max_f64(double x, double y) { if (x != x || y != y) return x + y; if (x == y) return signbit(x) ? y : x; return x > y ? x : y; }
