/* Task stacks: mmap'ed, lazily committed, PROT_NONE guard below, pooled.
 *
 *   map                 lo                                        hi
 *    | guard (PROT_NONE) | usable stack (RW, MAP_NORESERVE) ...     |
 *                          grows down <-------------------------- top
 *
 * Pages are committed by the kernel on first touch, so a 256 KiB stack costs
 * only the pages a task actually uses. Released stacks of the default size
 * are kept in a per-scheduler pool (pages stay committed; see scheduler.md). */
#include "sched/sched_impl.h"

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if SCHED_ASAN
#include <sanitizer/asan_interface.h>
#endif

/* A finished task may leave ASan redzones poisoned in the shadow of its stack;
 * clear them before the memory is reused or unmapped. */
void stack_asan_unpoison(const sched_stack *st) {
#if SCHED_ASAN
    __asan_unpoison_memory_region(st->lo, (usize)(st->hi - st->lo));
#else
    (void)st;
#endif
}

void stack_alloc(sched_t *s, usize size, sched_stack *out) {
    usize page = (usize)sysconf(_SC_PAGESIZE);
    size = K_ALIGN_UP(size, page);
    if (size == s->stack_size && s->pool_len) {
        *out = s->pool[--s->pool_len];
        return;
    }
    usize total = size + s->guard_size;
    u8 *map = mmap(NULL, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (map == MAP_FAILED) k_panic("task stack mmap(%zu) failed: %s", total, strerror(errno));
    if (mprotect(map, s->guard_size, PROT_NONE))
        k_panic("stack guard mprotect failed: %s", strerror(errno));
    out->map = map;
    out->map_size = total;
    out->lo = map + s->guard_size;
    out->hi = map + total;
    s->st.stacks_mapped++;
}

void stack_release(sched_t *s, sched_stack *st) {
    if (!st->map) return;
    stack_asan_unpoison(st);
    if ((usize)(st->hi - st->lo) == s->stack_size && s->pool_len < s->pool_max) {
        if (!s->pool) s->pool = k_xcalloc(s->pool_max, sizeof *s->pool);
        s->pool[s->pool_len++] = *st;
    } else {
        munmap(st->map, st->map_size);
        s->st.stacks_mapped--;
    }
    memset(st, 0, sizeof *st);
}

void stack_pool_drain(sched_t *s) {
    while (s->pool_len) {
        sched_stack *st = &s->pool[--s->pool_len];
        munmap(st->map, st->map_size);
        s->st.stacks_mapped--;
    }
    free(s->pool);
    s->pool = NULL;
}
