/* Scheduler internals shared by the files in runtime/sched. Not a public API. */
#ifndef KESTREL_SCHED_IMPL_H
#define KESTREL_SCHED_IMPL_H

#include "sched/sched.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>

#if defined(__SANITIZE_ADDRESS__)
#define SCHED_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SCHED_ASAN 1
#endif
#endif
#ifndef SCHED_ASAN
#define SCHED_ASAN 0
#endif

/* ---- assembly (switch.S) ------------------------------------------------- */
void k_ctx_switch(void **save_sp, void *load_sp);
void k_ctx_trampoline(void);
void k_fuel_exhausted(k_dcb_hdr *dcb); /* called by k_fuel_yield_stub */
K_NORETURN void k_domain_enter(k_tcb *tcb);

/* ---- intrusive list ------------------------------------------------------ */
static inline void slist_init(sched_list *h) { h->next = h->prev = h; }
static inline bool slist_empty(const sched_list *h) { return h->next == h; }
static inline bool slist_linked(const sched_list *n) { return n->next != NULL; }
static inline void slist_add_tail(sched_list *h, sched_list *n) {
    n->prev = h->prev;
    n->next = h;
    h->prev->next = n;
    h->prev = n;
}
static inline void slist_del(sched_list *n) {
    n->prev->next = n->next;
    n->next->prev = n->prev;
    n->next = n->prev = NULL;
}
static inline sched_list *slist_pop(sched_list *h) {
    if (slist_empty(h)) return NULL;
    sched_list *n = h->next;
    slist_del(n);
    return n;
}

/* ---- tasks ---------------------------------------------------------------- */
typedef enum { TASK_RUNNABLE, TASK_RUNNING, TASK_BLOCKED, TASK_DONE } task_state;

/* A mapped stack: [map, map+guard) is PROT_NONE, [lo, hi) is the usable stack. */
typedef struct sched_stack {
    u8 *map;
    usize map_size;
    u8 *lo, *hi;
} sched_stack;

/* A domain: see sched.h. Kept alive by the scheduler while tasks reference
 * it (dom_live counts tasks not yet reaped). */
struct sched_domain {
    sched_t *sched;
    u64 base;               /* window base B (r15) */
    void *ud;
    bool dead;
    usize live;             /* tasks spawned and not reaped */
    u64 cpu_ns;             /* time its tasks ran (Task Manager, KST-190) */
};

struct sched_task {
    void *sp;              /* saved stack pointer while not running */
    sched_t *sched;
    task_state state;
    int wake_value;        /* value passed to task_unpark */
    sched_list link;       /* run queue */
    sched_list all_link;   /* sched->all_tasks */
    u64 deadline;          /* timer heap key (ns) */
    u64 timer_seq;         /* FIFO tie-break for equal deadlines */
    i64 timer_idx;         /* index in timer heap, -1 if not armed */
    sched_stack stack;
    sched_fn fn;
    void *arg;
    k_tcb *dcb;             /* TCB whose fuel is refilled on dispatch, or NULL */
    sched_domain *domain;   /* domain task: dcb is allocated by the scheduler */
    uintptr_t dom_stack_top; /* domain task: one past the top of its stack in the window */
    bool joinable;
    bool killed;
    bool has_run;          /* dispatched at least once */
    int exit_status;
    sched_waitq join_wq;
    u64 id;
    char name[32];
#if SCHED_ASAN
    void *asan_fake;       /* fake stack saved across switches */
#endif
};

/* ---- fd registry (io.c) --------------------------------------------------- */
typedef struct sched_fd_entry {
    sched_list waiters;    /* of fd_waiter */
    u32 mask;              /* events currently registered with epoll */
    bool registered;
} sched_fd_entry;

typedef struct sched_remote {
    struct sched_remote *next;
    void (*fn)(void *);
    void *arg;
} sched_remote;

struct sched {
    void *main_sp;               /* scheduler context while a task runs */
    sched_task *current;
    sched_list runq;
    sched_list all_tasks;        /* every task not yet freed */
    usize live;                  /* spawned, not DONE */
    u64 next_id;

    /* timer heap (min-heap on deadline, timer_seq) */
    sched_task **heap;
    usize heap_len, heap_cap;
    u64 timer_seq;

    /* epoll + eventfd */
    int epfd, evfd;
    sched_fd_entry **fds;
    usize fds_cap;
    usize fd_waiters;
    u64 last_poll_ns;

    /* cross-thread: protected by remote_lock / atomics */
    pthread_mutex_t remote_lock;
    sched_remote *remote_head, *remote_tail;
    atomic_int remote_pending;
    atomic_int stop;
    atomic_int idle;             /* worker is (about to be) in epoll_wait */

    /* stacks */
    usize stack_size, guard_size;
    sched_stack *pool;
    usize pool_len, pool_max;

    i64 fuel_quantum;

    /* faults */
    sched_fault_fn fault_fn;
    void *fault_ud;
    void *altstack;
    usize altstack_size;
    stack_t old_altstack;
    bool running;
    bool deadlock_warned;

    /* watchdog (watchdog.c). wd_seq/wd_task are written by the worker on
     * every switch and read by the watchdog thread; wd_lock keeps a task
     * from being freed while the watchdog reads its name. */
    u32 watchdog_ms;
    atomic_ullong wd_seq;
    _Atomic(sched_task *) wd_task;
    pthread_mutex_t wd_lock;
    pthread_cond_t wd_cond;
    pthread_t wd_thread;
    bool wd_started;
    bool wd_quit;                /* protected by wd_lock */
    sched_watchdog_fn wd_fn;
    void *wd_ud;

    sched_stats st;

#if SCHED_ASAN
    void *asan_fake;
    const void *asan_main_bottom;
    usize asan_main_size;
#endif
};

/* thread-local current scheduler/task (sched.c). Access through these
 * noinline accessors only: with M:N a task may resume on another thread and
 * a cached TLS address would be stale. */
sched_t *sched__tls_sched(void);
sched_task *sched__tls_task(void);

/* sched.c */
/* Block the current task until task_unpark (returns its value) or until the
 * timeout (returns -ETIMEDOUT). deadline_ns == UINT64_MAX: no timeout. */
int task_park(sched_task *t, u64 deadline_ns);
/* Make a BLOCKED task runnable with `value`; false if it was not blocked. */
bool task_unpark(sched_task *t, int value);
u64 sched__deadline_from_ms(i64 timeout_ms);
K_NORETURN void task_finish(sched_task *t);
sched_task *sched__require_task(const char *what);

/* sched.c */
void tcb_ensure_private(k_tcb *tcb); /* map the private runtime stack if needed */
void domain_task_reap(sched_t *s, sched_task *t); /* decrements domain live count */

/* stack.c */
void stack_alloc(sched_t *s, usize size, sched_stack *out);
void stack_release(sched_t *s, sched_stack *st);
void stack_pool_drain(sched_t *s);
void stack_asan_unpoison(const sched_stack *st);

/* io.c */
void io_init(sched_t *s);
void io_destroy(sched_t *s);
void io_poll(sched_t *s, u64 timeout_ns); /* UINT64_MAX = forever */

/* fault.c */
void fault_worker_enter(sched_t *s);
void fault_worker_leave(sched_t *s);

/* watchdog.c */
void watchdog_start(sched_t *s);
void watchdog_stop(sched_t *s);
static inline void watchdog_note(sched_t *s, sched_task *t) {
    if (!s->watchdog_ms) return;
    atomic_store_explicit(&s->wd_task, t, memory_order_relaxed);
    atomic_store_explicit(&s->wd_seq,
                          atomic_load_explicit(&s->wd_seq, memory_order_relaxed) + 1,
                          memory_order_release);
}

#endif
