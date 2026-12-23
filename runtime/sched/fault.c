/* Synchronous fault handling for tasks: SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGTRAP
 * on a sigaltstack (KST-25, KST-106).
 *
 * A stack overflow runs into the PROT_NONE guard below the task's stack; the
 * handler cannot run on the overflowed stack, hence the per-worker
 * sigaltstack. The trap signals (ud2, division, int3) arrive here directly
 * since KST-106: a domain task is killed through the same audited path as for
 * a guard-page fault, a runtime bug is passed on to the previous handler. The
 * handler classifies the fault, asks the sched_on_fault hook what to do, and then
 *   - PANIC: writes "task 'X' stack overflow" with write(2) and aborts;
 *   - KILL_TASK: rewrites the signal context so that returning from the
 *     handler resumes in fault_kill_entry() on the top of the task's (dead)
 *     private stack, which finishes the task like sched_exit(); for a task
 *     with a domain this kills the whole domain (sched_domain_kill);
 *   - DEFAULT for non-stack faults: re-installs the previous handler (e.g.
 *     ASan's or SIG_DFL) and returns, so the fault repeats and is reported
 *     the usual way. */
#include "sched/sched_impl.h"

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define ALTSTACK_SIZE (64u * 1024u)
#define NEAR_GUARD (1u << 20) /* large frames may skip the guard */

/* Process-wide, written once under g_fault_once before any fault can be
 * handled by us; read-only afterwards (and in the handler). */
static pthread_once_t g_fault_once = PTHREAD_ONCE_INIT;
enum { NF_FAULT_SIGS = 5 };
static const int g_fault_sigs[NF_FAULT_SIGS] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
static struct sigaction g_prev[NF_FAULT_SIGS];

static bool trap_signal(int sig) { return sig == SIGILL || sig == SIGFPE || sig == SIGTRAP; }

static int sig_index(int sig)
{
    for (int i = 0; i < NF_FAULT_SIGS; i++) if (g_fault_sigs[i] == sig) return i;
    return -1;
}

/* ---- async-signal-safe message formatting -------------------------------- */
typedef struct { char buf[512]; usize len; } sbuf;

static void sb_str(sbuf *b, const char *s) {
    while (*s && b->len < sizeof b->buf - 1) b->buf[b->len++] = *s++;
}

static void sb_hex(sbuf *b, u64 v) {
    char tmp[19] = "0x";
    int n = 0;
    char digits[16];
    do { digits[n++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
    for (int i = 0; i < n; i++) tmp[2 + i] = digits[n - 1 - i];
    tmp[2 + n] = 0;
    sb_str(b, tmp);
}

static void sb_dec(sbuf *b, u64 v) {
    char digits[21];
    int n = 0;
    do { digits[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    char tmp[21];
    for (int i = 0; i < n; i++) tmp[i] = digits[n - 1 - i];
    tmp[n] = 0;
    sb_str(b, tmp);
}

static void sb_flush(sbuf *b) {
    b->buf[b->len++] = '\n';
    ssize_t r = write(STDERR_FILENO, b->buf, b->len);
    (void)r;
}

/* ---- kill path ------------------------------------------------------------- */

static K_NORETURN void fault_kill_entry(sched_task *t) {
    stack_asan_unpoison(&t->stack); /* frames of the dead task */
    t->killed = true;
    t->exit_status = -EFAULT;
    task_finish(t);
}

static void chain(int sig, siginfo_t *si, void *uc) {
    (void)si;
    (void)uc;
    int i = sig_index(sig);
    if (i >= 0) sigaction(sig, &g_prev[i], NULL);
    /* returning re-executes the faulting instruction under the old handler */
}

static void on_fault(int sig, siginfo_t *si, void *ucv) {
    ucontext_t *uc = ucv;
    sched_t *s = sched__tls_sched();
    sched_task *t = sched__tls_task();
    if (!s || !t || t->sched != s || !t->stack.map) {
        chain(sig, si, ucv);
        return;
    }
    uintptr_t addr = (uintptr_t)si->si_addr;
    uintptr_t rsp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    uintptr_t map = (uintptr_t)t->stack.map, lo = (uintptr_t)t->stack.lo;
    bool in_guard = addr >= map && addr < lo;
    bool below = addr < map && map - addr <= NEAR_GUARD && rsp < lo + 4096;
    bool trap = trap_signal(sig);
    sched_fault_info fi = {
        .kind = trap ? SCHED_FAULT_TRAP : (in_guard || below) ? SCHED_FAULT_STACK_OVERFLOW : SCHED_FAULT_ACCESS,
        .signo = sig,
        .task = t,
        .task_name = t->name,
        .task_id = t->id,
        .dcb = t->dcb ? &t->dcb->hdr : NULL,
        .domain = t->domain,
        .addr = trap ? (uintptr_t)uc->uc_mcontext.gregs[REG_RIP] : addr, /* traps carry no data address */
        .pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP],
        .sp = rsp,
        .stack_hi = t->domain ? t->dom_stack_top : (uintptr_t)t->stack.hi,
    };
    sched_fault_action act = s->fault_fn ? s->fault_fn(&fi, s->fault_ud) : SCHED_FAULT_DEFAULT;
    if (act == SCHED_FAULT_DEFAULT) {
        if (fi.kind != SCHED_FAULT_STACK_OVERFLOW) {
            chain(sig, si, ucv);
            return;
        }
        act = SCHED_FAULT_PANIC;
    }

    sbuf b = {.len = 0};
    sb_str(&b, act == SCHED_FAULT_KILL_TASK ? "[sched] killing task '" : "\n*** KESTREL PANIC: task '");
    sb_str(&b, t->name);
    sb_str(&b, "' (id ");
    sb_dec(&b, t->id);
    sb_str(&b, fi.kind == SCHED_FAULT_STACK_OVERFLOW ? ") stack overflow" :
               fi.kind == SCHED_FAULT_TRAP ? sig == SIGILL ? ") illegal instruction" : sig == SIGFPE ? ") arithmetic fault" : ") int3" : ") memory fault");
    sb_str(&b, ": addr ");
    sb_hex(&b, addr);
    sb_str(&b, " pc ");
    sb_hex(&b, fi.pc);
    sb_str(&b, " stack [");
    sb_hex(&b, lo);
    sb_str(&b, ", ");
    sb_hex(&b, (uintptr_t)t->stack.hi);
    sb_str(&b, ") guard ");
    sb_dec(&b, lo - map);
    sb_str(&b, " bytes");
    sb_flush(&b);

    if (act == SCHED_FAULT_KILL_TASK) {
        if (fi.domain) {
            /* One fault kills the domain: no other task of it runs again. */
            sched_domain_kill(fi.domain);
        }
        uintptr_t top = ((uintptr_t)t->stack.hi - 256) & ~(uintptr_t)15;
        uc->uc_mcontext.gregs[REG_RSP] = (greg_t)(top - 8); /* as if called */
        uc->uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)fault_kill_entry;
        uc->uc_mcontext.gregs[REG_RDI] = (greg_t)(uintptr_t)t;
        uc->uc_mcontext.gregs[REG_RBP] = 0;
        return;
    }
    abort();
}

static void fault_install(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < NF_FAULT_SIGS; i++)
        if (sigaction(g_fault_sigs[i], &sa, &g_prev[i])) k_panic("sigaction %d: %s", g_fault_sigs[i], strerror(errno));
}

void sched_on_fault(sched_t *s, sched_fault_fn fn, void *ud) {
    s->fault_fn = fn;
    s->fault_ud = ud;
}

void fault_worker_enter(sched_t *s) {
    pthread_once(&g_fault_once, fault_install);
    s->altstack_size = ALTSTACK_SIZE;
    s->altstack = mmap(NULL, s->altstack_size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (s->altstack == MAP_FAILED) k_panic("sigaltstack mmap: %s", strerror(errno));
    stack_t ss = {.ss_sp = s->altstack, .ss_size = s->altstack_size, .ss_flags = 0};
    if (sigaltstack(&ss, &s->old_altstack)) k_panic("sigaltstack: %s", strerror(errno));
}

void fault_worker_leave(sched_t *s) {
    stack_t old = s->old_altstack;
    if (old.ss_flags & SS_DISABLE) {
        old.ss_sp = NULL;
        old.ss_size = 0;
        old.ss_flags = SS_DISABLE;
    } else {
        old.ss_flags = 0; /* SS_ONSTACK is reported, not settable */
    }
    sigaltstack(&old, NULL);
    munmap(s->altstack, s->altstack_size);
    s->altstack = NULL;
}
