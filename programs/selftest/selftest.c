/* selftest: checks that this machine runs isolated programs correctly: calls
 * through a function table, calls with many arguments (passed on the stack),
 * bulk memory (memory.copy/fill), sign extension and saturating float
 * conversion (wasm 2.0). Prints one line per check; exit code = failures. */
#include <stdio.h>
#include <string.h>

typedef int (*op_fn)(int);
static int add1(int x) { return x + 1; }
static int add2(int x) { return x + 2; }
static int add3(int x) { return x + 3; }
static int add4(int x) { return x + 4; }
static int add5(int x) { return x + 5; }
static int add6(int x) { return x + 6; }
static int add7(int x) { return x + 7; }
static op_fn volatile ops[7] = { add1, add2, add3, add4, add5, add6, add7 };

__attribute__((noinline)) static long long many(int a, int b, int c, int d, int e, int f, int g, int h, long long i)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i;
}

__attribute__((noinline)) static double fmany(int a, double x, int b, int c, int d, int e, int f, int g, int h,
                                              double y, double p, double q, double r, double s, double t, double u, double v)
{
    return a + x + b + c + d + e + f + g + h * y + p + q + r + s + t + u + v;
}

__attribute__((noinline)) static double pick(int c, double a, double b) { return c ? a : b; } /* select on f64 */

static int failures;
static void check(const char *what, long long got, long long want)
{
    printf("%-34s %s", what, got == want ? "ok\n" : "FAILED");
    if (got != want) {
        printf(" (got %lld, expected %lld)\n", got, want);
        failures++;
    }
}

static volatile int vsrc = 0x1ff, vbig = 1;
static volatile double dhuge = 1e30, dneg = -1e30, dnan;
static char buf_a[300], buf_b[300];

int main(int argc, char **argv)
{
    int sum = 0;
    for (int i = 0; i < 7; i++) sum += ops[i](10);
    check("function table (7 entries)", sum, 7 * 10 + 28);
    check("float select", (long long)(pick(vbig, 1.5, 2.5) * 10 + pick(vbig - 1, 1.5, 2.5)), 17);
    check("9 arguments (stack-passed)", many(1, 2, 3, 4, 5, 6, 7, 8, 9), 285);
    check("17 mixed arguments", (long long)fmany(1, 2, 3, 4, 5, 6, 7, 8, 9, 2, 1, 1, 1, 1, 1, 1, 1), 61);
    volatile int n = 257;
    __builtin_memset(buf_a, 'x', (size_t)n);           /* memory.fill */
    __builtin_memcpy(buf_b, buf_a, (size_t)n);          /* memory.copy */
    __builtin_memmove(buf_b + 1, buf_b, (size_t)n - 1); /* memory.copy, overlapping */
    check("memory.fill / memory.copy", buf_b[256] == 'x' && buf_b[257] == 0, 1);
    int v = vsrc * vbig; /* in a register: extend8_s, not a sign-extending load */
    check("sign extension (extend8_s)", (signed char)v, -1);
    check("saturating conversion (huge)", (int)dhuge, 2147483647);
    check("saturating conversion (negative)", (int)dneg, -2147483647 - 1);
    dnan = 0.0 / (vbig - 1);
    check("saturating conversion (NaN)", (int)dnan, 0);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    return failures;
}
