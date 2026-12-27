/* The verifier on macOS (tools/web/mkstore.c): BSD's qsort_r has its
 * arguments in another order than glibc's. */
#ifdef __APPLE__
#include <stdlib.h>
typedef struct { int (*cmp)(const void *, const void *, void *); void *ctx; } kq_arg;
static inline int kq_cmp(void *a, const void *x, const void *y) { return ((kq_arg *)a)->cmp(x, y, ((kq_arg *)a)->ctx); }
static inline void kq_sort(void *b, size_t n, size_t w, int (*cmp)(const void *, const void *, void *), void *ctx)
{
    kq_arg a = { cmp, ctx };
    qsort_r(b, n, w, &a, kq_cmp);
}
#define qsort_r kq_sort
#endif
