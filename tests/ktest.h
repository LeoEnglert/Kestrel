/* Minimal unit test framework. Each test file defines tests with KTEST(name)
 * and ends with KTEST_MAIN(). Failing checks print file:line and fail the test. */
#ifndef KESTREL_KTEST_H
#define KESTREL_KTEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*ktest_fn)(void);
struct ktest_case { const char *name; ktest_fn fn; };
extern struct ktest_case ktest_cases[];
extern int ktest_count, ktest_failed_checks;

#define KTEST(name)                                                         \
    static void ktest_##name(void);                                         \
    __attribute__((constructor)) static void ktest_reg_##name(void) {       \
        ktest_cases[ktest_count++] = (struct ktest_case){#name, ktest_##name}; \
    }                                                                       \
    static void ktest_##name(void)

#define KCHECK(cond) do { if (!(cond)) { ktest_failed_checks++;             \
    fprintf(stderr, "  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define KCHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { ktest_failed_checks++; fprintf(stderr,                  \
    "  %s:%d: CHECK_EQ failed: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define KCHECK_STR(a, b) do { const char *_a = (a), *_b = (b);              \
    if (strcmp(_a, _b)) { ktest_failed_checks++; fprintf(stderr,             \
    "  %s:%d: CHECK_STR failed: \"%s\" vs \"%s\"\n", __FILE__, __LINE__, _a, _b); } } while (0)

#define KTEST_MAIN()                                                        \
    struct ktest_case ktest_cases[512]; int ktest_count, ktest_failed_checks; \
    int main(void) {                                                        \
        int failed = 0;                                                     \
        for (int i = 0; i < ktest_count; i++) {                             \
            int before = ktest_failed_checks;                               \
            ktest_cases[i].fn();                                            \
            int ok = ktest_failed_checks == before;                         \
            fprintf(stderr, "%s %s\n", ok ? "  ok  " : "  FAIL", ktest_cases[i].name); \
            failed += !ok;                                                  \
        }                                                                   \
        fprintf(stderr, "%d/%d tests passed\n", ktest_count - failed, ktest_count); \
        return failed ? 1 : 0;                                              \
    }
#endif
