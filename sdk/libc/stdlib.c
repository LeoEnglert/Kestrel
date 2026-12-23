/* Kestrel libc: <stdlib.h>. malloc is a first-fit allocator over a free
 * list kept in address order (neighbours merge on free); the heap grows with
 * memory.grow, which the runtime maps on demand. */
#include <errno.h>
#include <kestrel.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int errno;

typedef struct blk { size_t size; struct blk *next; } blk; /* size includes the header */
#define HDR sizeof(blk)
#define ALIGN(n) (((n) + 15) & ~(size_t)15)

extern unsigned char __heap_base;
static unsigned char *g_brk, *g_end;
static blk *g_free;

/* The heap is the rest of the page holding __heap_base, then pages this
 * allocator grows itself. Pages grown by anyone else stay untouched: the
 * entry grows one for the argument block before main runs (argv lives
 * there), so the memory already there is not free. */
static void *more(size_t n) {
    if (!g_brk) {
        g_brk = (unsigned char *)ALIGN((uintptr_t)&__heap_base);
        uintptr_t page_end = ((uintptr_t)&__heap_base + 65535) & ~(uintptr_t)65535;
        uintptr_t have = __builtin_wasm_memory_size(0) * 65536u;
        g_end = (unsigned char *)(page_end < have ? page_end : have);
        if (g_end < g_brk) g_end = g_brk;
    }
    if ((size_t)(g_end - g_brk) < n) {
        size_t pages = (n + 65535) / 65536;
        if (pages < 4) pages = 4;
        size_t old = __builtin_wasm_memory_grow(0, pages);
        if (old == (size_t)-1) return NULL;
        unsigned char *start = (unsigned char *)(old * 65536u);
        if (start != g_end) g_brk = start; /* a gap (someone else's pages): start after it */
        g_end = start + pages * 65536u;
    }
    void *p = g_brk;
    g_brk += n;
    return p;
}

void *malloc(size_t n) {
    if (n > (1u << 30)) { errno = ENOMEM; return NULL; }
    size_t need = ALIGN(n + HDR);
    for (blk **pp = &g_free; *pp; pp = &(*pp)->next) {
        blk *b = *pp;
        if (b->size < need) continue;
        if (b->size - need >= 64) { /* split: the tail stays free */
            blk *t = (blk *)((unsigned char *)b + need);
            t->size = b->size - need;
            t->next = b->next;
            *pp = t;
            b->size = need;
        } else *pp = b->next;
        return b + 1;
    }
    blk *b = more(need);
    if (!b) { errno = ENOMEM; return NULL; }
    b->size = need;
    return b + 1;
}

void free(void *p) {
    if (!p) return;
    blk *b = (blk *)p - 1, *prev = NULL, *cur = g_free;
    while (cur && cur < b) prev = cur, cur = cur->next;
    b->next = cur;
    if (prev) prev->next = b; else g_free = b;
    if (cur && (unsigned char *)b + b->size == (unsigned char *)cur) { b->size += cur->size; b->next = cur->next; }
    if (prev && (unsigned char *)prev + prev->size == (unsigned char *)b) { prev->size += b->size; prev->next = b->next; }
}

void *calloc(size_t n, size_t m) {
    if (m && n > (size_t)-1 / m) { errno = ENOMEM; return NULL; }
    void *p = malloc(n * m);
    if (p) memset(p, 0, n * m);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    blk *b = (blk *)p - 1;
    if (b->size - HDR >= n) return p;
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, b->size - HDR);
    free(p);
    return q;
}

extern void __kestrel_flush_all(void);
_Noreturn void exit(int code) { __kestrel_flush_all(); k_exit(code); }
_Noreturn void abort(void) { __kestrel_flush_all(); k_exit(134); }

unsigned long strtoul(const char *s, char **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') s += 2, base = 16;
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    unsigned long v = 0;
    for (;; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'z' ? (*s | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * (unsigned long)base + (unsigned long)d;
    }
    if (end) *end = (char *)s;
    return v;
}

long strtol(const char *s, char **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') return -(long)strtoul(s + 1, end, base);
    return (long)strtoul(s, end, base);
}
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }

static void swap(unsigned char *a, unsigned char *b, size_t n) { while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; } }
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    unsigned char *a = base; /* insertion sort for small n, else shell sort */
    for (size_t gap = n / 2 > 8 ? n / 2 : 1;; gap = gap > 1 ? gap / 2 : 0) {
        for (size_t i = gap; i < n; i++)
            for (size_t j = i; j >= gap && cmp(a + (j - gap) * size, a + j * size) > 0; j -= gap)
                swap(a + (j - gap) * size, a + j * size, size);
        if (gap <= 1) break;
    }
}

char *getenv(const char *name) { (void)name; return NULL; }

long long strtoll(const char *s, char **end, int base) {
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    int neg = *s == '-';
    if (*s == '-' || *s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2, base = 16;
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    long long v = 0;
    for (;; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 10 : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}

long long atoll(const char *s) { return strtoll(s, NULL, 10); }
