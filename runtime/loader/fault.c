/* Fault containment (KST-25, KST-106; isolation-abi.md §10): a fault in domain
 * code ends only that domain.
 *
 * Every fault signal of a task -- SIGSEGV/SIGBUS (guard pages, writes to
 * read-only pages) and the trap signals SIGILL (ud2), SIGFPE (division),
 * SIGTRAP (int3) -- is taken by the scheduler's fault path (runtime/sched/
 * fault.c), on the sigaltstack, which asks this module's hook what to do. The
 * hook attributes the fault to the current task's domain when the faulting pc
 * is inside its window or inside a loader trampoline before the stack switch
 * (isolation-abi.md §10.2) and returns SCHED_FAULT_KILL_TASK: the scheduler
 * kills every task of the domain, the reaper of the domain releases the
 * window. A fault anywhere else is a runtime bug and keeps the default
 * behaviour (previous handler, crash report), so a loader bug is never
 * silently blamed on a program. */
#include "loader/loader_impl.h"

#include "core/core.h"

#include <signal.h>
#include <sys/uio.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

/* ---- trampoline ranges (trampoline.S, runtime/sched/switch.S) ------------ */
extern const uint8_t kld_slot_entries[];   /* trampoline.S */
extern const uint8_t kld_slot_common_end[]; /* trampoline.S */

static inline bool in_range(uintptr_t pc, uintptr_t lo, uintptr_t hi)
{
    return pc >= lo && pc < hi;
}

bool kld_fault_in_trampoline(uintptr_t pc)
{
    if (in_range(pc, (uintptr_t)kld_slot_entries, (uintptr_t)kld_slot_common_end)) return true; /* entries + common code */
    if (in_range(pc, (uintptr_t)k_fuel_yield_stub, (uintptr_t)k_domain_enter)) return true;      /* yield stub prologue */
    return false;
}

/* Faulting pc is domain code of d: inside its window, or a trampoline. */
static bool domain_fault(kld_domain *d, uintptr_t pc)
{
    return (pc >= d->base && pc < d->base + KV_WINDOW_SIZE) || kld_fault_in_trampoline(pc);
}

void kld_domain_mark_killed(kld_domain *d, int code)
{
    d->state = KLD_KILLED;
    d->exit_code = code;
}

/* ---- scheduler fault hook (SIGSEGV / SIGBUS / SIGILL / SIGFPE / SIGTRAP, on
 * the sigaltstack) ---- */
sched_fault_action kld_fault_hook(const sched_fault_info *fi, void *ud)
{
    (void)ud;
    if (!fi->domain || fi->kind == SCHED_FAULT_STACK_OVERFLOW) return SCHED_FAULT_DEFAULT;
    kld_domain *d = sched_domain_get_ud(fi->domain);
    if (!d || !domain_fault(d, fi->pc)) return SCHED_FAULT_DEFAULT;
    d->fault_sig = fi->signo;
    d->fault_pc = fi->pc;
    d->fault_addr = fi->addr;
    /* a backtrace without frame pointers: words on the stack that point into
     * the domain's code (return addresses, some stale), nearest first */
    d->fault_ntrace = 0;
    uintptr_t code = d->base + KV_CODE_OFF, code_end = d->base + d->k.code_end_win;
    /* domain code runs on its own stack in the window, which is mapped
     * from sp up to the task's stack top */
    if (fi->sp && fi->stack_hi > fi->sp && fi->sp >= d->base && fi->stack_hi <= d->base + KV_WINDOW_SIZE) {
        /* read through the kernel: sp may lie below the stack, in memory that
         * is not mapped (a runaway stack probe), and a fault here would take
         * the whole runtime down; unreadable pages are skipped */
        uintptr_t end = fi->stack_hi - fi->sp > 0x40000 ? fi->sp + 0x40000 : fi->stack_hi;
        static uintptr_t chunk[512]; /* on the sigaltstack: one fault at a time per thread is enough here */
        for (uintptr_t p = fi->sp & ~(uintptr_t)7; p < end && d->fault_ntrace < 12;) {
            uintptr_t next = (p | 4095) + 1, n = (K_MIN(next, end) - p) / 8;
            struct iovec lo = {chunk, n * 8}, re = {(void *)p, n * 8};
            if (n && process_vm_readv(getpid(), &lo, 1, &re, 1, 0) == (ssize_t)(n * 8))
                for (uintptr_t i = 0; i < n && d->fault_ntrace < 12; i++)
                    if (chunk[i] > code && chunk[i] < code_end) d->fault_trace[d->fault_ntrace++] = (u32)(chunk[i] - code);
            p = next;
        }
    }
    kld_domain_mark_killed(d, -EFAULT);
    return SCHED_FAULT_KILL_TASK;
}

/* One-line description of the fault that killed a domain, for the reaper's
 * log line (worker thread, after the fact). */
void kld_fault_describe(const kld_domain *d, char *buf, usize n) /* loader.c logs with this */
{
    if (d->kill_requested) { snprintf(buf, n, "killed by request"); return; }
    const char *what = d->fault_sig == SIGILL ? "ud2 / illegal instruction" :
                       d->fault_sig == SIGFPE ? "division fault" :
                       d->fault_sig == SIGTRAP ? "int3" :
                       d->fault_sig == SIGBUS ? "bus error" : "guard page / invalid access";
    uintptr_t code = d->base + KV_CODE_OFF;
    if (d->fault_pc >= code && d->fault_pc < d->base + d->k.code_end_win) /* kestrel-iso --map names it */
    {
        int k = snprintf(buf, n, "%s at pc %#lx (code+%#lx, addr %#lx)", what, (unsigned long)d->fault_pc,
                         (unsigned long)(d->fault_pc - code), (unsigned long)d->fault_addr);
        for (u32 i = 0; i < d->fault_ntrace && k > 0 && (usize)k < n; i++)
            k += snprintf(buf + k, n - (usize)k, "%s%#x", i ? " " : "; stack code+", d->fault_trace[i]);
    }
    else
        snprintf(buf, n, "%s at pc %#lx (addr %#lx)", what, (unsigned long)d->fault_pc,
                 (unsigned long)d->fault_addr);
}
