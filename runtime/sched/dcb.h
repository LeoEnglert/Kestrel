/* Task control block (TCB): the block addressed by r14 while isolated code
 * runs (KST-7, KST-85, KST-86; docs/spec/isolation-abi.md §6, §7.1, §8.2).
 *
 * The first K_DCB_HDR_SIZE bytes are the ABI-visible header k_dcb_hdr: the
 * only TCB offsets domain code may name are 0 (fuel), 8 (yield stub), 32
 * (thread pointer). Everything from K_TC_PRIVATE on is runtime-private: the
 * scheduler keeps the trusted window base, the private runtime stack and the
 * saved domain stack pointer there. A TCB is ALWAYS allocated outside every
 * domain window, so domain code can never write it (all its memory operands
 * are window-relative). */
#ifndef KESTREL_SCHED_DCB_H
#define KESTREL_SCHED_DCB_H

#define K_DCB_FUEL          0  /* i64: decremented by isolated code */
#define K_DCB_FUEL_YIELD    8  /* code pointer: call target when fuel < 0 */
#define K_DCB_FUEL_QUANTUM 16  /* i64: refill amount (runtime only) */
#define K_DCB_FUEL_YIELDS  24  /* u64: statistics (runtime only) */
#define K_DCB_TP            32  /* u64: thread pointer (window offset), read by
                                * `mov r64, qword ptr [r14+32]` */
#define K_DCB_HDR_SIZE     64  /* ABI-visible prefix of the TCB */

/* Runtime-private part (offsets are used from assembly, keep them small). */
#define K_TC_DOMAIN        64  /* sched_domain * (NULL: trusted fuel task) */
#define K_TC_PRIVATE_TOP   72  /* u64: top of the private runtime stack */
#define K_TC_DOM_RSP       80  /* u64: domain rsp to resume with */
#define K_TC_BASE          88  /* u64: trusted copy of the window base B; 0 = no
                                * window (trusted code), resume unmasked */
#define K_TC_RESUME        96  /* u64: resume target, read by the final
                                * `jmp qword ptr [r14+96]` (no register clobbered) */
#define K_TC_ENTRY        104  /* u64: first instruction (k_domain_enter) */
#define K_TC_ARG          112  /* u64: initial rdi (k_domain_enter) */
#define K_TC_SAVE_R10     120  /* u64: stub scratch: original r10 */
#define K_TC_SAVE_R11     128  /* u64: stub scratch: original r11 */
#define K_TC_FP_MXCSR     136  /* u32: the domain's MXCSR (KST-90, k_fp_mode); 0 = default 0x1f80 */
#define K_TC_INIT_RBX     144  /* u64 x4: rbx, rbp, r12, r13 at k_domain_enter
                                * (0 for a new task; a fork's child: the parent's, KST-203) */
#define K_TC_PRIVATE_SIZE 176  /* end of fixed fields */
#define K_TC_SIZE         200  /* sizeof(k_tcb) */

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

typedef struct k_dcb_hdr {
    /* Remaining fuel of the current time slice. Read-modify-written by
     * isolated code (`sub [r14],1`), refilled by the scheduler whenever a task
     * of this domain is dispatched. Negative = must yield. */
    volatile int64_t fuel;
    /* Always &k_fuel_yield_stub; an indirection so images need no
     * relocation against the runtime. */
    void (*fuel_yield)(void);
    /* Fuel per time slice; 0 = scheduler default (sched_config.fuel_quantum). */
    int64_t fuel_quantum;
    /* Number of forced yields (statistics). */
    uint64_t fuel_yields;
    /* Thread pointer: the task's TLS base as a window offset, set by the
     * loader on behalf of the domain (import kestrel.thread.set_tp). */
    uint64_t tp;
    uint64_t reserved[3];
} k_dcb_hdr;
_Static_assert(offsetof(k_dcb_hdr, fuel) == K_DCB_FUEL, "K_DCB_FUEL");
_Static_assert(offsetof(k_dcb_hdr, fuel_yield) == K_DCB_FUEL_YIELD, "K_DCB_FUEL_YIELD");
_Static_assert(offsetof(k_dcb_hdr, fuel_quantum) == K_DCB_FUEL_QUANTUM, "K_DCB_FUEL_QUANTUM");
_Static_assert(offsetof(k_dcb_hdr, fuel_yields) == K_DCB_FUEL_YIELDS, "K_DCB_FUEL_YIELDS");
_Static_assert(offsetof(k_dcb_hdr, tp) == K_DCB_TP, "K_DCB_TP");
_Static_assert(sizeof(k_dcb_hdr) == K_DCB_HDR_SIZE, "K_DCB_HDR_SIZE");

typedef struct sched_domain sched_domain;

/* The full control block of one task. Allocated by the scheduler for domain
 * tasks (sched_spawn_domain) or by the caller for trusted fuel tasks; always
 * initialise it with k_tcb_init(). */
typedef struct k_tcb {
    k_dcb_hdr hdr;
    /* ---- runtime-private (K_TC_* offsets above) ---- */
    sched_domain *domain;     /* owning domain, NULL for trusted fuel tasks */
    uint64_t *private_top;    /* private runtime stack (mmap'ed by k_tcb_init) */
    uint64_t *dom_rsp;        /* domain rsp of the next resume */
    uintptr_t base;           /* trusted copy of r15 (window base), 0 = none */
    uintptr_t resume;         /* masked resume target (stub scratch) */
    uintptr_t entry;          /* k_domain_enter: first instruction */
    uintptr_t arg;            /* k_domain_enter: rdi */
    uint64_t save_r10, save_r11; /* stub scratch before the stack switch */
    uint32_t fp_mxcsr, fp_pad; /* the domain's rounding/FTZ mode; 0: the default (trampoline.S) */
    uint64_t init_regs[4];    /* rbx, rbp, r12, r13 at k_domain_enter (untrusted values, §5: only rsp has a rule) */
    /* ---- scheduler bookkeeping ---- */
    uint8_t *private_map;     /* mmap base of the private stack (guard first) */
    size_t private_map_size;
    /* ---- loader: innermost runtime->domain call in progress (kld_nest) ---- */
    void *nest;
} k_tcb;
_Static_assert(offsetof(k_tcb, domain) == K_TC_DOMAIN, "K_TC_DOMAIN");
_Static_assert(offsetof(k_tcb, private_top) == K_TC_PRIVATE_TOP, "K_TC_PRIVATE_TOP");
_Static_assert(offsetof(k_tcb, dom_rsp) == K_TC_DOM_RSP, "K_TC_DOM_RSP");
_Static_assert(offsetof(k_tcb, base) == K_TC_BASE, "K_TC_BASE");
_Static_assert(offsetof(k_tcb, resume) == K_TC_RESUME, "K_TC_RESUME");
_Static_assert(offsetof(k_tcb, entry) == K_TC_ENTRY, "K_TC_ENTRY");
_Static_assert(offsetof(k_tcb, arg) == K_TC_ARG, "K_TC_ARG");
_Static_assert(offsetof(k_tcb, save_r10) == K_TC_SAVE_R10, "K_TC_SAVE_R10");
_Static_assert(offsetof(k_tcb, save_r11) == K_TC_SAVE_R11, "K_TC_SAVE_R11");
_Static_assert(offsetof(k_tcb, fp_mxcsr) == K_TC_FP_MXCSR, "K_TC_FP_MXCSR");
_Static_assert(offsetof(k_tcb, init_regs) == K_TC_INIT_RBX, "K_TC_INIT_RBX");
_Static_assert(sizeof(k_tcb) == K_TC_SIZE, "K_TC_SIZE");

/* Assembly entry points of runtime/sched/switch.S. */
/* Fuel exhausted: entered by CALL from `call qword [r14+8]` with r14 = TCB.
 * Reads the return address from the domain stack exactly once, switches to
 * the TCB's private runtime stack before saving anything, calls
 * k_fuel_exhausted() there, then restores every register, flag and xmm
 * register from private memory and resumes with `jmp [B + (ra & ~31)]`
 * (unmasked ra when the TCB has no window) at the domain rsp. Never call
 * it from C. */
void k_fuel_yield_stub(void);
/* First domain instruction of a new task: rdi = k_tcb*, never returns. */
void k_domain_enter(k_tcb *tcb);

/* Initialise a TCB: fuel = quantum, fuel_yield = k_fuel_yield_stub, tp = 0,
 * no window, private runtime stack mapped (reused on re-init). quantum 0 =
 * scheduler default. The scheduler sets the private fields itself when it
 * spawns the task; callers only touch k_tcb_set_window(). */
void k_tcb_init(k_tcb *tcb, int64_t quantum);
/* Give the task a window: resumes go to base + (ra & ~31), r15 is reloaded
 * from this trusted copy. Must be called before the task runs. */
void k_tcb_set_window(k_tcb *tcb, uintptr_t base);
/* Release the private stack. No task may still use the TCB. */
void k_tcb_fini(k_tcb *tcb);
#endif

#endif
