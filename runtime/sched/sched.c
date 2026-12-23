/* Scheduler core: tasks, run queue, context switching, timers, run loop. */
#include "sched/sched_impl.h"

#include "verifier/verifier.h" /* KV_WINDOW_SIZE, KV_CODE_OFF: ABI constants */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if SCHED_ASAN
#include <sanitizer/common_interface_defs.h>
#endif

#define DEFAULT_STACK   (256u * 1024u)
#define DEFAULT_GUARD   (16u * 1024u)
#define DEFAULT_POOL    64u
#define DEFAULT_FUEL    100000
/* while tasks are runnable, poll fds at most this often */
#define BUSY_POLL_NS    1000000ull
/* Private runtime stack of a TCB (yield stub, fuel yield, fault kill). */
#define TC_STACK_SIZE   (1024u * 1024u) /* lazily committed; nested program calls (setjmp) need depth */
#define TC_GUARD_SIZE   (16u * 1024u)

/* Per worker thread: the scheduler it runs and the task currently running on
 * it. Owned by the worker; set in sched_run / dispatch. */
static __thread sched_t *t_sched;
static __thread sched_task *t_task;

__attribute__((noinline)) sched_t *sched__tls_sched(void) { return t_sched; }
__attribute__((noinline)) sched_task *sched__tls_task(void) { return t_task; }

sched_task *sched_current(void) { return sched__tls_task(); }
sched_t *sched_current_sched(void) { return sched__tls_sched(); }
const char *sched_task_name(const sched_task *t) { return t->name; }
u64 sched_task_id(const sched_task *t) { return t->id; }
void sched_task_set_dcb(sched_task *t, k_tcb *dcb) {
    if (dcb) tcb_ensure_private(dcb);
    t->dcb = dcb;
}

sched_task *sched__require_task(const char *what) {
    sched_task *t = sched__tls_task();
    if (!t) k_panic("%s must be called from a task", what);
    return t;
}

u64 sched__deadline_from_ms(i64 timeout_ms) {
    if (timeout_ms < 0) return UINT64_MAX;
    return k_now_ns() + (u64)timeout_ms * 1000000ull;
}

/* ---- context switching ---------------------------------------------------- */

static inline void switch_into_task(sched_t *s, sched_task *t) {
#if SCHED_ASAN
    __sanitizer_start_switch_fiber(&s->asan_fake, t->stack.lo, (usize)(t->stack.hi - t->stack.lo));
#endif
    u64 t0 = t->domain ? k_now_ns() : 0;
    sched_domain *dom = t->domain; /* t may be gone when it comes back */
    k_ctx_switch(&s->main_sp, t->sp);
    if (dom) dom->cpu_ns += k_now_ns() - t0;
#if SCHED_ASAN
    __sanitizer_finish_switch_fiber(s->asan_fake, NULL, NULL);
#endif
}

u64 sched_domain_cpu_ns(const sched_domain *d) { return d ? d->cpu_ns : 0; }

static inline void switch_to_sched(sched_t *s, sched_task *t, bool exiting) {
#if SCHED_ASAN
    __sanitizer_start_switch_fiber(exiting ? NULL : &t->asan_fake,
                                   s->asan_main_bottom, s->asan_main_size);
#else
    (void)exiting;
#endif
    k_ctx_switch(&t->sp, s->main_sp);
#if SCHED_ASAN
    __sanitizer_finish_switch_fiber(t->asan_fake, &s->asan_main_bottom, &s->asan_main_size);
#endif
}

K_NORETURN void task_finish(sched_task *t) {
    t->state = TASK_DONE;
    switch_to_sched(t->sched, t, true);
    k_panic("finished task '%s' resumed", t->name);
}

static K_NORETURN void task_entry(sched_task *t) {
#if SCHED_ASAN
    __sanitizer_finish_switch_fiber(NULL, &t->sched->asan_main_bottom, &t->sched->asan_main_size);
#endif
    t->fn(t->arg);
    task_finish(t);
}

/* Build the initial k_ctx_switch frame (see switch.S). */
static void task_init_stack(sched_task *t) {
    u64 *sp = (u64 *)t->stack.hi; /* page aligned */
    *--sp = (u64)(uintptr_t)k_ctx_trampoline; /* at hi-8: rsp = hi after ret */
    *--sp = 0;                                /* rbp */
    *--sp = 0;                                /* rbx */
    *--sp = (u64)(uintptr_t)t;                /* r12: argument */
    *--sp = (u64)(uintptr_t)task_entry;       /* r13: entry */
    *--sp = 0;                                /* r14 */
    *--sp = 0;                                /* r15 */
    *--sp = 0x1f80ull | (0x037full << 32);    /* MXCSR, x87 CW defaults */
    t->sp = sp;
}

/* ---- timer heap ------------------------------------------------------------ */

static inline bool timer_less(const sched_task *a, const sched_task *b) {
    return a->deadline < b->deadline || (a->deadline == b->deadline && a->timer_seq < b->timer_seq);
}

static void heap_set(sched_t *s, usize i, sched_task *t) {
    s->heap[i] = t;
    t->timer_idx = (i64)i;
}

static void heap_up(sched_t *s, usize i) {
    sched_task *t = s->heap[i];
    while (i > 0) {
        usize p = (i - 1) / 2;
        if (!timer_less(t, s->heap[p])) break;
        heap_set(s, i, s->heap[p]);
        i = p;
    }
    heap_set(s, i, t);
}

static void heap_down(sched_t *s, usize i) {
    sched_task *t = s->heap[i];
    for (;;) {
        usize l = 2 * i + 1, m = i;
        sched_task *best = t;
        if (l < s->heap_len && timer_less(s->heap[l], best)) { m = l; best = s->heap[l]; }
        if (l + 1 < s->heap_len && timer_less(s->heap[l + 1], best)) { m = l + 1; best = s->heap[l + 1]; }
        if (m == i) break;
        heap_set(s, i, best);
        i = m;
    }
    heap_set(s, i, t);
}

static void timer_arm(sched_t *s, sched_task *t, u64 deadline) {
    if (s->heap_len == s->heap_cap) {
        s->heap_cap = s->heap_cap ? s->heap_cap * 2 : 64;
        s->heap = k_xrealloc(s->heap, s->heap_cap * sizeof *s->heap);
    }
    t->deadline = deadline;
    t->timer_seq = s->timer_seq++;
    heap_set(s, s->heap_len++, t);
    heap_up(s, (usize)t->timer_idx);
}

static void timer_disarm(sched_t *s, sched_task *t) {
    usize i = (usize)t->timer_idx;
    t->timer_idx = -1;
    sched_task *last = s->heap[--s->heap_len];
    if (i == s->heap_len) return;
    heap_set(s, i, last);
    heap_down(s, i);
    heap_up(s, (usize)last->timer_idx);
}

/* Wake tasks whose deadline passed; returns number woken. */
static usize fire_timers(sched_t *s, u64 now) {
    usize n = 0;
    while (s->heap_len && s->heap[0]->deadline <= now) {
        task_unpark(s->heap[0], -ETIMEDOUT); /* disarms */
        n++;
    }
    return n;
}

/* ---- park / unpark ---------------------------------------------------------- */

int task_park(sched_task *t, u64 deadline_ns) {
    sched_t *s = t->sched;
    K_ASSERT(t->state == TASK_RUNNING);
    if (t->domain && t->domain->dead) return -EFAULT; /* killed: finish the runtime call, never wait again */
    t->state = TASK_BLOCKED;
    if (deadline_ns != UINT64_MAX) timer_arm(s, t, deadline_ns);
    switch_to_sched(s, t, false);
    return t->wake_value;
}

bool task_unpark(sched_task *t, int value) {
    if (t->state != TASK_BLOCKED) return false;
    sched_t *s = t->sched;
    if (t->timer_idx >= 0) timer_disarm(s, t);
    t->wake_value = value;
    t->state = TASK_RUNNABLE;
    slist_add_tail(&s->runq, &t->link);
    return true;
}

void k_yield(void) {
    sched_task *t = sched__tls_task();
    if (!t) return;
    sched_t *s = t->sched;
    t->state = TASK_RUNNABLE;
    slist_add_tail(&s->runq, &t->link);
    switch_to_sched(s, t, false);
}

void sched_sleep_until(u64 deadline_ns) {
    sched_task *t = sched__require_task("sched_sleep");
    if (deadline_ns <= k_now_ns()) { k_yield(); return; }
    for (;;) {
        int rc = task_park(t, deadline_ns);
        /* killed with its domain: end the sleep, the runtime call returns and
         * the task ends at the boundary (sched_exit_if_killed) */
        if (rc == -ETIMEDOUT || rc == -EFAULT) return;
    }
}

void sched_sleep_ns(u64 ns) {
    if (!ns) { sched__require_task("sched_sleep"); k_yield(); return; }
    sched_sleep_until(k_now_ns() + ns);
}

void sched_sleep_ms(u64 ms) { sched_sleep_ns(ms * 1000000ull); }

/* ---- fuel (KST-7) ------------------------------------------------------------ */

static inline i64 fuel_refill_amount(const sched_t *s, const k_dcb_hdr *d) {
    if (d->fuel_quantum > 0) return d->fuel_quantum;
    return s ? s->fuel_quantum : DEFAULT_FUEL;
}

/* ---- TCBs (KST-85) ----------------------------------------------------------- */

void tcb_ensure_private(k_tcb *tcb) {
    if (tcb->private_map) return;
    usize total = TC_GUARD_SIZE + TC_STACK_SIZE;
    u8 *map = mmap(NULL, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (map == MAP_FAILED) k_panic("TCB private stack mmap failed: %s", strerror(errno));
    if (mprotect(map, TC_GUARD_SIZE, PROT_NONE))
        k_panic("TCB private stack guard failed: %s", strerror(errno));
    tcb->private_map = map;
    tcb->private_map_size = total;
}

void k_tcb_init(k_tcb *tcb, int64_t quantum) {
    u8 *map = tcb->private_map;
    usize map_size = tcb->private_map_size;
    memset(tcb, 0, sizeof *tcb);
    tcb->private_map = map;
    tcb->private_map_size = map_size;
    tcb_ensure_private(tcb);
    tcb->private_top = (uint64_t *)(tcb->private_map + tcb->private_map_size);
    tcb->hdr.fuel_quantum = quantum;
    tcb->hdr.fuel = quantum > 0 ? quantum : DEFAULT_FUEL;
    tcb->hdr.fuel_yield = k_fuel_yield_stub;
}

void k_tcb_set_window(k_tcb *tcb, uintptr_t base) {
    K_ASSERT(base == 0 || (base & (KV_WINDOW_ALIGN - 1)) == 0);
    tcb->base = base;
}

void k_tcb_fini(k_tcb *tcb) {
    if (tcb->private_map) munmap(tcb->private_map, tcb->private_map_size);
    memset(tcb, 0, sizeof *tcb);
}

/* ---- domains (KST-85/86) ----------------------------------------------------- */

sched_domain *sched_domain_create(sched_t *s, u64 window_base) {
    K_ASSERT(s && window_base && (window_base & (KV_WINDOW_ALIGN - 1)) == 0);
    sched_domain *d = K_NEW(sched_domain);
    d->sched = s;
    d->base = window_base;
    return d;
}

void *sched_domain_get_ud(const sched_domain *d) { return d->ud; }
void sched_domain_set_ud(sched_domain *d, void *ud) { d->ud = ud; }
bool sched_domain_dead(const sched_domain *d) { return d->dead; }

void sched_domain_kill(sched_domain *d) {
    if (d->dead) return;
    d->dead = true;
    sched_t *s = d->sched;
    /* Single worker: we run on it (task, scheduler or fault-handler context),
     * so no other task of the domain is running right now. Make every alive
     * task of the domain end at its next dispatch: runnable ones are reaped
     * there, blocked ones are woken with -EFAULT, and the fuel of every TCB
     * is set to 0 so a running task (M:N future) yields at its next check. */
    sched_list *n = s->all_tasks.next;
    while (n != &s->all_tasks) {
        sched_task *t = K_CONTAINER_OF(n, sched_task, all_link);
        n = n->next;
        if (t->domain != d || t->state == TASK_DONE) continue;
        if (t->dcb) t->dcb->hdr.fuel = 0;
        if (t->state == TASK_BLOCKED) task_unpark(t, -EFAULT);
    }
}

usize sched_domain_live(const sched_domain *d) { return d ? d->live : 0; }

void sched_domain_destroy(sched_domain *d) {
    if (!d) return;
    K_ASSERT(d->live == 0);
    free(d);
}

sched_domain *sched_task_domain(const sched_task *t) { return t->domain; }
const k_tcb *sched_task_tcb(const sched_task *t) { return t->dcb; }
void sched_task_set_tp(sched_task *t, u64 tp) {
    if (t->dcb) t->dcb->hdr.tp = tp;
}

/* Runtime side of a domain task (runs on the task's scheduler stack): hand
 * control to the domain on its in-window stack; never returns. The task ends
 * through the fault kill path (-EFAULT) or the RETURN trampoline of the
 * loader (not yet available: it must switch to the private stack before
 * saving anything, like the yield stub). */
static void domain_task_entry(void *arg) {
    sched_task *t = arg;
    k_domain_enter(t->dcb);
}

sched_task *sched_spawn_domain_ex(sched_t *s, const sched_domain_entry *e, bool joinable) {
    K_ASSERT(s && e && e->domain && e->domain->sched == s && !e->domain->dead);
    sched_domain *d = e->domain;
    uintptr_t base = (uintptr_t)d->base, top = (uintptr_t)e->stack_top, entry = (uintptr_t)e->entry;
    K_ASSERT(entry >= base && entry - base < KV_WINDOW_SIZE && (entry & (KV_BUNDLE_SIZE - 1)) == 0);
    K_ASSERT(top >= base + 16 && top - base <= KV_WINDOW_SIZE && (top & (e->resume ? 7 : 15)) == 0);
    k_tcb *tcb = K_NEW(k_tcb);
    k_tcb_init(tcb, 0);
    k_tcb_set_window(tcb, base);
    tcb->domain = d;
    tcb->entry = entry;
    tcb->arg = (uintptr_t)e->arg;
    for (int i = 0; i < 4; i++) tcb->init_regs[i] = e->regs[i];
    if (e->resume) {
        tcb->dom_rsp = (uint64_t *)top;               /* a copied stack: resume as is */
    } else {
        tcb->dom_rsp = (uint64_t *)(top - 8);        /* the CALL-style return slot */
        *(uint64_t *)(top - 8) = base + KV_CODE_OFF;  /* bundle 0: RETURN landing pad */
    }
    tcb->hdr.tp = e->tp;
    sched_spawn_opts o = {.name = "domain", .joinable = joinable, .tcb = tcb};
    sched_task *t = sched_spawn_ex(s, &o, domain_task_entry, NULL);
    t->domain = d;
    t->dom_stack_top = top;
    t->arg = t;                 /* domain_task_entry(t) */
    t->dcb = tcb;               /* scheduler-owned: task_free releases it */
    d->live++;
    return t;
}

sched_task *sched_spawn_domain(sched_t *s, const char *name, const sched_domain_entry *e) {
    sched_task *t = sched_spawn_domain_ex(s, e, false);
    snprintf(t->name, sizeof t->name, "%s", name ? name : "domain");
    return t;
}

/* Called from k_fuel_yield_stub with the C ABI established. */
void k_fuel_exhausted(k_dcb_hdr *dcb) {
    dcb->fuel_yields++;
    sched_task *t = sched__tls_task();
    sched_t *s = t ? t->sched : NULL;
    if (t) {
        s->st.fuel_yields++;
        k_yield(); /* dispatch refills t->dcb */
        sched_exit_if_killed();
    }
    if (dcb->fuel < 0) dcb->fuel = fuel_refill_amount(s, dcb);
}

/* ---- tasks -------------------------------------------------------------------- */

static void task_free(sched_t *s, sched_task *t) {
    if (s->watchdog_ms) { /* see wd_lock in sched_impl.h */
        pthread_mutex_lock(&s->wd_lock);
        pthread_mutex_unlock(&s->wd_lock);
    }
    if (t->stack.map) stack_release(s, &t->stack);
    slist_del(&t->all_link);
    if (t->domain) { /* scheduler-owned TCB */
        k_tcb_fini(t->dcb);
        free(t->dcb);
    }
    free(t);
}

void domain_task_reap(sched_t *s, sched_task *t) {
    if (t->domain) t->domain->live--;
    (void)s;
}

static void task_reap(sched_t *s, sched_task *t) {
    s->live--;
    stack_release(s, &t->stack);
    domain_task_reap(s, t);
    sched_wake_all(&t->join_wq);
    if (!t->joinable) task_free(s, t);
}

sched_task *sched_spawn_ex(sched_t *s, const sched_spawn_opts *o, sched_fn fn, void *arg) {
    K_ASSERT(fn);
    sched_task *t = K_NEW(sched_task);
    snprintf(t->name, sizeof t->name, "%s", o && o->name ? o->name : "task");
    t->sched = s;
    t->fn = fn;
    t->arg = arg;
    t->id = ++s->next_id;
    t->timer_idx = -1;
    t->joinable = o && o->joinable;
    if (o && o->tcb) sched_task_set_dcb(t, o->tcb);
    sched_waitq_init(&t->join_wq);
    stack_alloc(s, o && o->stack_size ? o->stack_size : s->stack_size, &t->stack);
    task_init_stack(t);
    t->state = TASK_RUNNABLE;
    slist_add_tail(&s->runq, &t->link);
    slist_add_tail(&s->all_tasks, &t->all_link);
    s->live++;
    s->st.tasks_spawned++;
    return t;
}

sched_task *sched_spawn(sched_t *s, const char *name, sched_fn fn, void *arg) {
    sched_spawn_opts o = {.name = name};
    return sched_spawn_ex(s, &o, fn, arg);
}

int sched_join(sched_task *t) {
    K_ASSERT(t->joinable);
    sched_task *cur = sched__tls_task();
    K_ASSERT(cur != t);
    if (t->state != TASK_DONE) {
        if (!cur) k_panic("sched_join('%s') outside a task on an unfinished task", t->name);
        while (t->state != TASK_DONE) sched_wait(&t->join_wq, -1);
    }
    int status = t->exit_status;
    task_free(t->sched, t);
    return status;
}

K_NORETURN void sched_exit(void) {
    task_finish(sched__require_task("sched_exit"));
}

void sched_exit_if_killed(void) {
    sched_task *t = sched__tls_task();
    if (!t || !t->domain || !t->domain->dead) return;
    t->killed = true;
    t->exit_status = -EFAULT;
    task_finish(t);
}

bool sched_killed(void) {
    sched_task *t = sched__tls_task();
    return t && t->domain && t->domain->dead;
}

/* ---- run loop -------------------------------------------------------------------- */

static void dispatch(sched_t *s, sched_task *t) {
    if (t->domain && t->domain->dead && !t->has_run) {
        /* Killed with the domain before it ever ran: it must never run domain
         * code. A task that has run is paused inside the runtime (a wait or a
         * fuel yield; scheduling is cooperative): it resumes there, so the
         * runtime call cleans up after itself (waiter records on its stack),
         * and ends at the boundary instead of returning to domain code
         * (sched_exit_if_killed). */
        t->state = TASK_DONE;
        t->killed = true;
        t->exit_status = -EFAULT;
        task_reap(s, t);
        return;
    }
    t->state = TASK_RUNNING;
    t->has_run = true;
    s->current = t;
    t_task = t;
    if (t->dcb) t->dcb->hdr.fuel = fuel_refill_amount(s, &t->dcb->hdr);
    s->st.switches++;
    watchdog_note(s, t);
    switch_into_task(s, t);
    watchdog_note(s, NULL);
    t_task = NULL;
    s->current = NULL;
    if (t->state == TASK_DONE) task_reap(s, t);
}

static void run_remote(sched_t *s) {
    atomic_store(&s->remote_pending, 0);
    pthread_mutex_lock(&s->remote_lock);
    sched_remote *r = s->remote_head;
    s->remote_head = s->remote_tail = NULL;
    pthread_mutex_unlock(&s->remote_lock);
    while (r) {
        sched_remote *next = r->next;
        r->fn(r->arg);
        free(r);
        r = next;
    }
}

int sched_run(sched_t *s) {
    K_ASSERT(!s->running);
    K_ASSERT(!t_sched);
    t_sched = s;
    s->running = true;
    fault_worker_enter(s);
    watchdog_start(s);

    int ret;
    for (;;) {
        if (atomic_load_explicit(&s->remote_pending, memory_order_acquire)) run_remote(s);
        if (atomic_load_explicit(&s->stop, memory_order_relaxed) && atomic_exchange(&s->stop, 0)) {
            ret = SCHED_RUN_STOPPED;
            break;
        }
        if (slist_empty(&s->runq)) {
            if (!s->live) { ret = SCHED_RUN_IDLE; break; }
            u64 timeout = UINT64_MAX;
            if (s->heap_len) {
                u64 now = k_now_ns();
                if (fire_timers(s, now)) continue;
                timeout = s->heap[0]->deadline - now;
            } else if (!s->fd_waiters && !s->deadlock_warned) {
                s->deadlock_warned = true;
                K_WARN("sched", "all %zu tasks blocked without timers or fds; "
                       "waiting for remote wakeups", s->live);
            }
            atomic_store(&s->idle, 1); /* seq_cst: pairs with sched_wake */
            if (!atomic_load(&s->remote_pending) && !atomic_load(&s->stop)) io_poll(s, timeout);
            atomic_store(&s->idle, 0);
            continue;
        }
        s->deadlock_warned = false;

        /* Run every task that is runnable now, once; tasks made runnable
         * meanwhile go to the next batch. */
        sched_list batch;
        batch.next = s->runq.next;
        batch.prev = s->runq.prev;
        batch.next->prev = &batch;
        batch.prev->next = &batch;
        slist_init(&s->runq);
        sched_list *n;
        while ((n = slist_pop(&batch))) dispatch(s, K_CONTAINER_OF(n, sched_task, link));

        if (s->heap_len || s->fd_waiters) {
            u64 now = k_now_ns();
            fire_timers(s, now);
            if (s->fd_waiters && now - s->last_poll_ns >= BUSY_POLL_NS) io_poll(s, 0);
        }
    }

    watchdog_stop(s);
    fault_worker_leave(s);
    s->running = false;
    t_sched = NULL;
    return ret;
}

void sched_stop(sched_t *s) {
    atomic_store(&s->stop, 1);
    sched_wake(s);
}

void sched_post(sched_t *s, void (*fn)(void *), void *arg) {
    sched_remote *r = k_xmalloc(sizeof *r);
    r->next = NULL;
    r->fn = fn;
    r->arg = arg;
    pthread_mutex_lock(&s->remote_lock);
    if (s->remote_tail) s->remote_tail->next = r;
    else s->remote_head = r;
    s->remote_tail = r;
    pthread_mutex_unlock(&s->remote_lock);
    atomic_store(&s->remote_pending, 1);
    sched_wake(s);
}

/* ---- create / destroy -------------------------------------------------------------- */

sched_t *sched_create(const sched_config *cfg) {
    sched_config c = cfg ? *cfg : (sched_config){0};
    sched_t *s = K_NEW(sched_t);
    usize page = (usize)sysconf(_SC_PAGESIZE);
    s->stack_size = K_ALIGN_UP(c.stack_size ? c.stack_size : DEFAULT_STACK, page);
    s->guard_size = K_ALIGN_UP(c.guard_size ? c.guard_size : DEFAULT_GUARD, page);
    s->pool_max = c.stack_pool_max ? c.stack_pool_max : DEFAULT_POOL;
    s->fuel_quantum = c.fuel_quantum > 0 ? c.fuel_quantum : DEFAULT_FUEL;
    s->watchdog_ms = c.watchdog_ms;
    slist_init(&s->runq);
    slist_init(&s->all_tasks);
    pthread_mutex_init(&s->remote_lock, NULL);
    pthread_mutex_init(&s->wd_lock, NULL);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&s->wd_cond, &ca);
    pthread_condattr_destroy(&ca);
    io_init(s);
    return s;
}

void sched_destroy(sched_t *s) {
    if (!s) return;
    K_ASSERT(!s->running);
    sched_list *n;
    usize forced = 0;
    while ((n = slist_pop(&s->all_tasks))) {
        sched_task *t = K_CONTAINER_OF(n, sched_task, all_link);
        forced += t->state != TASK_DONE;
        n->next = n->prev = n; /* task_free unlinks again */
        if (t->timer_idx >= 0) t->timer_idx = -1;
        task_free(s, t);
    }
    if (forced) K_DEBUG("sched", "destroy: freed %zu unfinished tasks", forced);
    /* posts that never ran are dropped (not run: nothing may run any more) */
    for (sched_remote *r = s->remote_head, *next; r; r = next) {
        next = r->next;
        free(r);
    }
    stack_pool_drain(s);
    io_destroy(s);
    free(s->heap);
    pthread_mutex_destroy(&s->remote_lock);
    pthread_mutex_destroy(&s->wd_lock);
    pthread_cond_destroy(&s->wd_cond);
    free(s);
}

void sched_get_stats(const sched_t *s, sched_stats *out) {
    *out = s->st;
    out->tasks_live = s->live;
    out->stacks_pooled = s->pool_len;
}
