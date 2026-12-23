/* Threads of a program (KST-194, E23 route A): POSIX threads as tasks of one
 * domain. All of a program's threads share its window (memory, files) and run
 * cooperatively on the scheduler's worker like every other task; each has
 * its own stack in the stack area and its own block of Wasm globals at its
 * thread pointer (isolator: shared memory images, manifest
 * "wasm.thread_block").
 *
 *   wasi.thread-spawn(start_arg)            new task at the image's $thread
 *                                           export; tid or -errno
 *   kestrel.thread.wait32/wait64(addr, expected, timeout_ns)
 *                                           0 woken, 1 not equal, 2 timed out
 *   kestrel.thread.notify(addr, count)      number of threads woken
 *
 * A thread that returns ends only itself; the program ends when its main
 * thread returns or any thread calls exit (the others are stopped). */
#include "loader/loader_impl.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define MAX_THREADS 64 /* besides the main thread; the stack area holds ~60 */
#define MAX_FUTEX   64

typedef struct {
    uint64_t addr;
    uint32_t waiting;
    sched_waitq wq;
} futex_slot;

struct kld_threads {
    uint32_t next_tid, live;
    struct { sched_task *t; uint64_t stack_off; } list[MAX_THREADS];
    uint64_t free_stack[MAX_THREADS];
    uint32_t nfree;
    futex_slot fx[MAX_FUTEX];
};

static struct kld_threads *threads_of(kld_domain *d)
{
    if (!d->thr) {
        d->thr = calloc(1, sizeof *d->thr);
        if (d->thr) d->thr->next_tid = 1;
    }
    return d->thr;
}

/* The task's initial thread pointer: the globals block sits just below the
 * stack top, which moves down by its size. */
void kld_thread_block(kld_domain *d, uintptr_t *top, uint64_t *tp)
{
    *tp = 0;
    if (!d->thread_block) return;
    *top -= ((uintptr_t)d->thread_block + 15u) & ~(uintptr_t)15u;
    *tp = *top - d->base;
}

bool kld_thread_is_main(kld_domain *d) { return !d->thr || sched_current() == d->task; }
uint32_t kld_thread_count(const kld_domain *d) { return d->thr ? d->thr->live : 0; }

/* The calling thread returned (not the main thread): its stack is free again. */
void kld_thread_end(kld_domain *d)
{
    struct kld_threads *th = d->thr;
    sched_task *me = sched_current();
    for (uint32_t i = 0; th && i < MAX_THREADS; i++) {
        if (th->list[i].t != me) continue;
        th->list[i].t = NULL;
        if (th->nfree < MAX_THREADS) th->free_stack[th->nfree++] = th->list[i].stack_off;
        th->live--;
        break;
    }
}

void kld_threads_free(kld_domain *d)
{
    free(d->thr);
    d->thr = NULL;
}

/* ---- wasi.thread-spawn ------------------------------------------------------ */
static uint32_t thread_entry(kld_domain *d)
{
    for (uint32_t i = 0; i < d->k.n_exports; i++) {
        kv_kxe_export e;
        if (kv_kxe_get_export(&d->k, i, &e).err == KV_KXE_OK && (e.flags & KV_KXE_EXP_THREAD)) return e.code_off;
    }
    return 0xffffffffu;
}

static int64_t api_thread_spawn(kld_domain *d, const uint64_t *a)
{
    uint32_t code = thread_entry(d);
    struct kld_threads *th = threads_of(d);
    if (code == 0xffffffffu || !d->thread_block) return -ENOSYS;
    if (!th) return -ENOMEM;
    uint32_t slot;
    for (slot = 0; slot < MAX_THREADS && th->list[slot].t; slot++) {}
    if (slot == MAX_THREADS) return -EAGAIN;
    uintptr_t top;
    uint64_t off;
    if (th->nfree) {
        off = th->free_stack[--th->nfree];
        top = d->base + off + d->k.mem.stack_guard + d->k.mem.stack_size;
    } else {
        off = d->stack_next;
        int rc = kld_stack_alloc(d, &top);
        if (rc) return rc;
    }
    uint64_t tp;
    kld_thread_block(d, &top, &tp);
    uint32_t tid = th->next_tid++ & 0x1fffffffu;
    if (!tid) tid = th->next_tid++;
    sched_domain_entry e = {
        .domain = d->sd,
        .entry = d->base + KV_CODE_OFF + code,
        .stack_top = (void *)top,
        .arg = (void *)(uintptr_t)(tid | (uint64_t)(uint32_t)a[0] << 32),
        .tp = tp,
    };
    sched_task *t = sched_spawn_domain_ex(d->sched, &e, false);
    if (!t) {
        if (th->nfree < MAX_THREADS) th->free_stack[th->nfree++] = off;
        return -EAGAIN;
    }
    th->list[slot].t = t;
    th->list[slot].stack_off = off;
    th->live++;
    return tid;
}

/* ---- wait / notify ----------------------------------------------------------- */
static futex_slot *futex(struct kld_threads *th, uint64_t addr, bool make)
{
    futex_slot *free_slot = NULL;
    for (int i = 0; i < MAX_FUTEX; i++) {
        if (th->fx[i].waiting && th->fx[i].addr == addr) return &th->fx[i];
        if (!th->fx[i].waiting && !free_slot) free_slot = &th->fx[i];
    }
    if (!make || !free_slot) return NULL;
    free_slot->addr = addr;
    sched_waitq_init(&free_slot->wq);
    return free_slot;
}

/* Wasm semantics: -1 (trap) when out of bounds or misaligned. With one
 * worker, "compare, then sleep" cannot miss a notify. */
static int64_t wait_common(kld_domain *d, uint64_t addr, uint64_t expected, int64_t timeout_ns, unsigned size)
{
    if (addr > 0xffffffffull || (addr & (size - 1))) return -1;
    void *p = kld_mem_ptr(d, (uint32_t)addr, size);
    if (!p) return -1;
    uint64_t now = 0;
    memcpy(&now, p, size);
    if (size == 4) expected = (uint32_t)expected;
    if (now != expected) return 1;
    struct kld_threads *th = threads_of(d);
    futex_slot *f = th ? futex(th, addr, true) : NULL;
    if (!f) { k_yield(); return 0; } /* table full: a spurious wakeup is allowed */
    f->waiting++;
    i64 ms = timeout_ns < 0 ? -1 : (timeout_ns + 999999) / 1000000;
    int rc = sched_wait(&f->wq, ms);
    f->waiting--;
    sched_exit_if_killed();
    return rc == -ETIMEDOUT ? 2 : 0;
}

static int64_t api_wait32(kld_domain *d, const uint64_t *a) { return wait_common(d, a[0], a[1], (int64_t)a[2], 4); }
static int64_t api_wait64(kld_domain *d, const uint64_t *a) { return wait_common(d, a[0], a[1], (int64_t)a[2], 8); }

static int64_t api_notify(kld_domain *d, const uint64_t *a)
{
    uint64_t addr = a[0];
    if (addr > 0xffffffffull || (addr & 3) || !kld_mem_ptr(d, (uint32_t)addr, 4)) return -1;
    futex_slot *f = d->thr ? futex(d->thr, addr, false) : NULL;
    uint32_t n = (uint32_t)a[1], woken = 0;
    while (f && woken < n && sched_wake_one(&f->wq)) woken++;
    return woken;
}

const krt_api kld_api_threads[] = {
    { "wasi",           "thread-spawn", "i:i",   0, api_thread_spawn },
    { "kestrel.thread", "wait32",       "i:lil", 0, api_wait32 },
    { "kestrel.thread", "wait64",       "i:lll", 0, api_wait64 },
    { "kestrel.thread", "notify",       "i:li",  0, api_notify },
};
const usize kld_api_threads_count = K_ARRAY_LEN(kld_api_threads);
