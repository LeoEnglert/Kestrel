/* Kestrel scheduler: cooperative coroutine tasks (KST-5), timers, sleep, wait
 * queues, channels, fd readiness (KST-6) and fuel-based yielding for isolated
 * code (KST-7). Design notes: docs/spec/scheduler.md.
 *
 * Model
 * -----
 * A scheduler (`sched_t`) is driven by one OS thread (the *worker*) that calls
 * sched_run(). Tasks are stackful coroutines with their own mmap'ed, guarded
 * stack. A task runs until it yields (k_yield), blocks (sleep, wait queue,
 * channel, fd) or exits. When nothing is runnable the worker sleeps in
 * epoll_wait until the next timer deadline, fd readiness or a remote wakeup, so
 * an idle desktop uses no CPU.
 *
 * Threading rules
 * ---------------
 * All functions must be called on the worker thread (from a task, or before /
 * after sched_run on the thread that will run / ran it), EXCEPT the ones marked
 * "thread-safe": sched_stop, sched_post, sched_wake. Other OS threads (platform
 * input thread, watchdog, future M:N workers) talk to a scheduler via
 * sched_post().
 *
 * Blocking functions (marked "blocks") must be called from a task. Timeouts are
 * `i64 timeout_ms`: < 0 waits forever, 0 polls without blocking.
 *
 * Error convention: 0 / non-negative on success, negative errno on failure:
 *   -ETIMEDOUT  timeout expired          -EAGAIN  would block (timeout 0)
 *   -EPIPE      channel closed           -EFAULT  task was killed (join)
 */
#ifndef KESTREL_SCHED_H
#define KESTREL_SCHED_H

#include "core/core.h"
#include "sched/dcb.h"

#include <errno.h>

typedef struct sched sched_t;
typedef struct sched_task sched_task;
typedef void (*sched_fn)(void *arg);

/* Intrusive doubly linked list node (public only because sched_waitq is
 * embedded in caller structs). An unlinked node has next == prev == NULL. */
typedef struct sched_list { struct sched_list *next, *prev; } sched_list;

/* ---- scheduler lifecycle ------------------------------------------------ */

typedef struct sched_config {
    usize stack_size;     /* default task stack, 0 = 256 KiB (rounded to pages) */
    usize guard_size;     /* PROT_NONE guard below each stack, 0 = 16 KiB */
    usize stack_pool_max; /* stacks kept for reuse, 0 = 64 */
    i64 fuel_quantum;     /* fuel per time slice for isolated tasks, 0 = 100000 */
    u32 watchdog_ms;      /* warn if a task runs this long without yielding; 0 = off */
} sched_config;

/* cfg may be NULL for defaults. Never returns NULL (panics on failure). */
sched_t *sched_create(const sched_config *cfg);
/* Frees the scheduler. Tasks still alive (after sched_stop) and unjoined
 * zombies are freed without being resumed. Must not be called while running. */
void sched_destroy(sched_t *s);

enum { SCHED_RUN_IDLE = 0, SCHED_RUN_STOPPED = 1 };
/* Run tasks on the calling thread. Returns SCHED_RUN_IDLE when no tasks are
 * left, SCHED_RUN_STOPPED after sched_stop(). May be called again later. */
int sched_run(sched_t *s);
/* Thread-safe: make sched_run return after the current task yields. */
void sched_stop(sched_t *s);
/* Thread-safe: run fn(arg) on the worker thread, in scheduler context (not in
 * a task: fn must not block, but may spawn tasks, wake waiters, send on
 * channels with try_send, ...). Wakes the worker if it is idle (eventfd). */
void sched_post(sched_t *s, void (*fn)(void *arg), void *arg);
/* Thread-safe: just wake the worker out of epoll_wait (no-op if busy). */
void sched_wake(sched_t *s);

/* ---- tasks -------------------------------------------------------------- */

typedef struct sched_spawn_opts {
    const char *name;  /* copied, truncated to 31 chars; NULL = "task" */
    usize stack_size;  /* 0 = scheduler default */
    bool joinable;     /* if true, exactly one sched_join() must follow */
    k_tcb *tcb;        /* fuel counter for trusted code that uses the fuel
                        * pattern (tests); k_tcb_init'ed by the caller. The
                        * scheduler fills the private fields. NULL = none */
} sched_spawn_opts;

/* Spawn a detached task. The returned pointer is only valid until the task
 * exits; use it for naming/logging, not for joining. */
sched_task *sched_spawn(sched_t *s, const char *name, sched_fn fn, void *arg);
sched_task *sched_spawn_ex(sched_t *s, const sched_spawn_opts *o, sched_fn fn, void *arg);

/* ---- domains (tasks running isolated code in a window; KST-85/86) ----------
 * A domain is everything the tasks of one verified image share: the window
 * (4 GiB at a 4 GiB-aligned base, r15, mapped by the loader, never by the
 * scheduler), the slot table and the fate: a fault in any task of a domain
 * kills all of them. The scheduler owns the TCB of every domain task
 * (runtime-private memory outside all windows) and runs all runtime code
 * entered from domain code (fuel yield, fault kill) on a private runtime
 * stack, so nothing the domain can write is ever read back by the runtime
 * except the single return-address read of the yield stub. */
typedef struct sched_domain sched_domain;
/* window_base must be 4 GiB aligned and non-zero. */
sched_domain *sched_domain_create(sched_t *s, u64 window_base);
/* Loader's own handle (image pointer, ...). */
void *sched_domain_get_ud(const sched_domain *d);
void sched_domain_set_ud(sched_domain *d, void *ud);
/* how long the domain's tasks have run (ns) */
u64 sched_domain_cpu_ns(const sched_domain *d);
bool sched_domain_dead(const sched_domain *d);
/* No task of d runs again: tasks of d that are still alive end with -EFAULT
 * at their next dispatch (blocked ones are woken for that). Called by the
 * fault path automatically when a domain task is killed; may also be called
 * from a task, from sched_post() or from the fault hook. */
void sched_domain_kill(sched_domain *d);
/* Tasks of the domain not yet reaped (threads: the reaper waits for 0). */
usize sched_domain_live(const sched_domain *d);
/* Frees the domain. Every task of d must have finished. */
void sched_domain_destroy(sched_domain *d);

/* Start a task of a domain on a loader-provided stack inside the window. */
typedef struct sched_domain_entry {
    sched_domain *domain;
    uintptr_t entry;    /* first instruction: inside the window and 32-byte
                         * aligned (a bundle start) */
    void *stack_top;    /* one past the top of the task's stack, inside the
                         * window, 16-byte aligned; the runtime pushes
                         * B + CODE_OFF as return address below it */
    void *arg;          /* rdi */
    u64 tp;             /* initial thread pointer ([r14+32]) */
    bool resume;        /* fork (KST-195): enter at `entry` with rsp =
                         * stack_top exactly (the frames of a copied stack),
                         * nothing pushed; rax = 0 like every register */
    u64 regs[4];        /* rbx, rbp, r12, r13 at entry (resume: a native
                         * program's callee-saved registers, KST-203) */
} sched_domain_entry;
/* The task runs until it faults (killed: -EFAULT) or returns through the
 * RETURN slot (loader trampoline). joinable via sched_spawn_domain_ex(). */
sched_task *sched_spawn_domain(sched_t *s, const char *name, const sched_domain_entry *e);
sched_task *sched_spawn_domain_ex(sched_t *s, const sched_domain_entry *e, bool joinable);
sched_domain *sched_task_domain(const sched_task *t);
const k_tcb *sched_task_tcb(const sched_task *t);
/* Thread pointer of the task's TCB (readable by domain code as [r14+32]). */
void sched_task_set_tp(sched_task *t, u64 tp);

/* Wait for a joinable task to finish and free it. Blocks when called from a
 * task; outside tasks the target must already be finished. Returns 0 if the
 * task returned / called sched_exit, -EFAULT if it was killed by a fault. */
int sched_join(sched_task *t);
/* Terminate the calling task (its stack is not unwound). */
K_NORETURN void sched_exit(void);
/* At the runtime/domain boundary: if the calling task's domain was killed,
 * finish the task (killed, -EFAULT) instead of returning to domain code. */
void sched_exit_if_killed(void);
/* The calling task's domain was killed: a runtime call that waits in a loop
 * returns instead of waiting again (waits end at once for such a task). */
bool sched_killed(void);

sched_task *sched_current(void);       /* NULL outside tasks */
sched_t *sched_current_sched(void);    /* scheduler running on this thread */
const char *sched_task_name(const sched_task *t);
u64 sched_task_id(const sched_task *t);
/* Attach (or detach with NULL) the TCB whose fuel is refilled each time this
 * task is scheduled (trusted code only; domain tasks get theirs at spawn). */
void sched_task_set_dcb(sched_task *t, k_tcb *dcb);

/* Give up the CPU; the task stays runnable (no-op outside tasks). Named after
 * ADR-0003 (sched_yield is taken by libc). */
void k_yield(void);

/* ---- time --------------------------------------------------------------- */

/* Blocks. Sleep for at least ms milliseconds (0 = k_yield). */
void sched_sleep_ms(u64 ms);
void sched_sleep_ns(u64 ns);
/* Blocks until k_now_ns() >= deadline_ns (frame pacing). */
void sched_sleep_until(u64 deadline_ns);

/* ---- wait queues (condition variables for cooperative tasks) ------------ */
/* With one worker, "check condition, then sched_wait" is atomic because no
 * other task can run in between. Spurious wakeups are possible in the future
 * M:N design; always re-check the condition in a loop. */
typedef struct sched_waitq { sched_list waiters; } sched_waitq;
#define SCHED_WAITQ_INIT(wq) { { &(wq).waiters, &(wq).waiters } }
void sched_waitq_init(sched_waitq *wq);
/* Blocks. 0 when woken, -ETIMEDOUT, -EAGAIN for timeout 0. */
int sched_wait(sched_waitq *wq, i64 timeout_ms);
/* blocks: runs fn(arg) on a helper OS thread while the calling task waits and
 * every other task keeps running: long work in the runtime (reading and
 * verifying a program) must not stop the system. fn must not call scheduler
 * functions. Outside a task it simply runs fn here. */
void sched_offload(void (*fn)(void *arg), void *arg);
bool sched_wake_one(sched_waitq *wq);   /* true if a task was woken */
usize sched_wake_all(sched_waitq *wq);  /* number of tasks woken */
bool sched_waitq_empty(const sched_waitq *wq);

/* ---- channels (Go semantics, value copy of elem_size bytes) ------------- */
typedef struct sched_chan sched_chan;
/* capacity 0 = unbuffered (send blocks until a receiver takes the value). */
sched_chan *sched_chan_create(usize elem_size, usize capacity);
/* No task may be blocked on the channel. */
void sched_chan_destroy(sched_chan *ch);
/* Wakes all blocked senders (-EPIPE) and receivers (-EPIPE once the buffer
 * is drained). Further sends fail with -EPIPE. Closing twice is a no-op. */
void sched_chan_close(sched_chan *ch);
/* Blocks. 0 or -EPIPE (closed). */
int sched_chan_send(sched_chan *ch, const void *elem);
/* Blocks. 0 or -EPIPE (closed and empty; *out is zeroed). */
int sched_chan_recv(sched_chan *ch, void *out);
/* Never block: -EAGAIN if the operation cannot complete right now. Usable
 * outside tasks (e.g. from sched_post callbacks). */
int sched_chan_try_send(sched_chan *ch, const void *elem);
int sched_chan_try_recv(sched_chan *ch, void *out);
/* Blocks up to timeout_ms; additionally -ETIMEDOUT / -EAGAIN. */
int sched_chan_send_timeout(sched_chan *ch, const void *elem, i64 timeout_ms);
int sched_chan_recv_timeout(sched_chan *ch, void *out, i64 timeout_ms);
usize sched_chan_len(const sched_chan *ch);
usize sched_chan_cap(const sched_chan *ch);
bool sched_chan_closed(const sched_chan *ch);

/* select over several channel operations. Cases with ch == NULL are ignored.
 * Ready cases are chosen fairly (rotating start). Returns the index of the
 * case that completed, with cases[i].status = 0 or -EPIPE (closed); or
 * -ETIMEDOUT / -EAGAIN (timeout 0) if none completed. Blocks. */
typedef struct sched_select_case {
    sched_chan *ch;
    bool send;   /* true: send *elem, false: receive into *elem */
    void *elem;
    int status;  /* out */
} sched_select_case;
int sched_select(sched_select_case *cases, usize n, i64 timeout_ms);

/* ---- fd readiness (epoll) ----------------------------------------------- */
/* Blocks until fd is ready for `events` (EPOLLIN, EPOLLOUT, ...). Returns the
 * ready event mask (> 0, may include EPOLLERR/EPOLLHUP), -ETIMEDOUT, -EAGAIN,
 * or -errno from epoll_ctl (e.g. -EPERM for regular files). Several tasks may
 * wait on the same fd. Do not close an fd while a task waits on it. */
int sched_wait_fd(int fd, u32 events, i64 timeout_ms);

/* ---- faults (guard pages, traps) ----------------------------------------- */
/* One handler (installed once per process, on the worker's sigaltstack) takes
 * SIGSEGV, SIGBUS and the trap signals SIGILL, SIGFPE, SIGTRAP (ud2, division,
 * int3: a domain's "unreachable", a division fault, padding). */
typedef enum {
    SCHED_FAULT_STACK_OVERFLOW, /* access to the task's stack guard region */
    SCHED_FAULT_ACCESS,         /* other SIGSEGV/SIGBUS while a task runs */
    SCHED_FAULT_TRAP,          /* SIGILL/SIGFPE/SIGTRAP while a task runs (fi->addr = pc) */
} sched_fault_kind;

typedef enum {
    SCHED_FAULT_DEFAULT,   /* overflow: log + panic; access: previous handler */
    SCHED_FAULT_PANIC,     /* log + abort the process */
    SCHED_FAULT_KILL_TASK, /* terminate only the faulting task (domain kill path) */
} sched_fault_action;

typedef struct sched_fault_info {
    sched_fault_kind kind;
    int signo;
    sched_task *task;
    const char *task_name;
    u64 task_id;
    k_dcb_hdr *dcb;       /* task's TCB header, NULL for runtime tasks */
    sched_domain *domain;  /* NULL for runtime tasks and trusted fuel tasks */
    uintptr_t addr;       /* faulting data address */
    uintptr_t pc;         /* faulting instruction */
    uintptr_t sp, stack_hi; /* stack pointer at the fault; top of the task's stack (a
                             * domain task's: its stack in the window) */
} sched_fault_info;

/* Called IN A SIGNAL HANDLER on the worker's sigaltstack: must be
 * async-signal-safe (no malloc, no stdio). SCHED_FAULT_KILL_TASK for a task
 * with a domain (fi->domain) kills the whole domain (sched_domain_kill). */
typedef sched_fault_action (*sched_fault_fn)(const sched_fault_info *fi, void *ud);
void sched_on_fault(sched_t *s, sched_fault_fn fn, void *ud);

/* ---- watchdog ------------------------------------------------------------ */
/* Called on the watchdog thread when the running task has not yielded for
 * >= cfg.watchdog_ms. Must be thread-safe; must not touch the task. Default
 * (fn == NULL): K_WARN log. Called once per stall. */
typedef void (*sched_watchdog_fn)(sched_t *s, u64 task_id, const char *task_name,
                                  u64 stalled_ms, void *ud);
void sched_on_watchdog(sched_t *s, sched_watchdog_fn fn, void *ud);

/* ---- statistics ---------------------------------------------------------- */
typedef struct sched_stats {
    u64 switches;        /* task dispatches (scheduler -> task) */
    u64 tasks_spawned;
    u64 tasks_live;      /* spawned and not finished */
    u64 stacks_mapped;   /* stack mappings currently alive (in use + pooled) */
    u64 stacks_pooled;
    u64 fuel_yields;     /* yields forced by fuel exhaustion */
    u64 polls;           /* epoll_wait calls */
    u64 idle_waits;      /* epoll_wait calls that could block */
} sched_stats;
void sched_get_stats(const sched_t *s, sched_stats *out);

#endif
