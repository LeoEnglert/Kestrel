/* make bench (KST-60/61): what things cost inside Kestrel, measured by a
 * verified native program. Prints "BENCH name value unit" lines, as the
 * Linux counterpart (linux.c) does for the same operations there. */
#include <stdio.h>
#include "kestrel.h"

static volatile unsigned sink;

/* the same loop as linux.c: a data-dependent loop gcc cannot fold; here
 * every backward branch carries the fuel check of verified code */
static unsigned loop(unsigned n) {
    unsigned a = 1, b = 2;
    for (unsigned i = 0; i < n; i++) {
        a = a * 1664525u + b;
        b ^= a >> 7;
    }
    return a ^ b;
}

static double ms_per(int64_t t0, double n) { return (double)(k_now_ms() - t0) * 1e6 / n; } /* ns each */

int main(void) {
    const int calls = 20000000;
    int64_t t0 = k_now_ms();
    for (int i = 0; i < calls; i++) sink += (unsigned)k_fp_mode(-1);
    printf("BENCH kestrel_runtime_call %.1f ns\n", ms_per(t0, calls));

    const int yields = 5000000;
    t0 = k_now_ms();
    for (int i = 0; i < yields; i++) k_yield();
    printf("BENCH kestrel_yield_alone %.1f ns\n", ms_per(t0, yields));

    const unsigned n = 1000000000u;
    t0 = k_now_ms();
    sink = loop(n);
    printf("BENCH kestrel_loop_iteration %.3f ns\n", ms_per(t0, n));
    return 0;
}
