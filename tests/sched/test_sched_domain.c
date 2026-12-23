/* KST-85 / KST-86: tasks of a domain run on a loader-provided stack inside
 * the domain's window (r15 = B, r14 = TCB). The fuel yield stub must survive a
 * hostile task of the same domain that rewrites every byte of the yielded
 * task's stack (return address included) and forged return addresses: the
 * task resumes at B + (ra & ~31) or is killed, the runtime is never entered
 * at an attacker-chosen address. One fault kills every task of the domain.
 *
 * The test maps a 4 GiB window itself (PROT_NONE reserve, 8 GiB of virtual
 * address space), copies a position-independent hand-written "isolated" loop
 * into its code page and runs it on an in-window stack through
 * sched_spawn_domain(). */
#include "ktest.h"
#include "sched/sched.h"
#include "verifier/verifier.h"

#include <sys/mman.h>
#include <unistd.h>

_Static_assert(offsetof(k_dcb_hdr, tp) == 32, "thread pointer at offset 32");
_Static_assert(offsetof(k_tcb, hdr) == 0, "TCB starts with k_dcb_hdr");

#define STACK_TOP_OFF 0x01000000u /* window offset of the task stack top */
#define STACK_SIZE    (64u * 1024u)
#define CODE_PAGE     4096u

/* ---- window ----------------------------------------------------------------- */
static uint8_t *g_map;
static size_t g_map_len;
static uintptr_t g_B;

static void window_setup(void) {
    /* [map, map + 8 GiB + page) PROT_NONE; the 4 GiB-aligned B lies inside. */
    g_map_len = (size_t)KV_WINDOW_SIZE * 2 + CODE_PAGE;
    g_map = mmap(NULL, g_map_len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    KCHECK(g_map != MAP_FAILED);
    g_B = K_ALIGN_UP((uintptr_t)g_map, KV_WINDOW_SIZE);
    KCHECK(g_B + KV_WINDOW_SIZE <= (uintptr_t)g_map + g_map_len);
}

static void window_teardown(void) { munmap(g_map, g_map_len); }

/* Copy `code` (len bytes, position independent) to window offset `off` and
 * make the page read+execute. */
static void *put_code(uintptr_t off, const void *code, size_t len) {
    uintptr_t page = off & ~(uintptr_t)(CODE_PAGE - 1);
    uint8_t *p = (uint8_t *)(g_B + page);
    KCHECK(mprotect(p, CODE_PAGE, PROT_READ | PROT_WRITE) == 0);
    memcpy(p + (off - page), code, len);
    memset(p + (off - page) + len, 0xcc, CODE_PAGE - (off - page) - len);
    KCHECK(mprotect(p, CODE_PAGE, PROT_READ | PROT_EXEC) == 0);
    return p;
}

/* ---- shared state written by the domain code (through the TCB's arg field) --- */
typedef struct dom_state {
    u64 rsp_off;        /* +0  rsp - r15 after the frame setup */
    u64 r15;            /* +8  r15 at entry */
    u64 tp;             /* +16 [r14+32] at entry */
    u64 rounds_wanted;  /* +24 */
    u64 reserved;       /* +32 */
    u64 errors;         /* +40 canary mismatches after yields */
    u64 finished;       /* +48 set when the loop completed normally */
    u64 iterations;     /* +56 */
} dom_state;

static volatile u64 g_compromised; /* set by compromise(): must never run */
static void compromise(void) { g_compromised = 1; }

/* void domain_body(void): the "isolated" program. r14 = TCB, r15 = B.
 * Uses only r14/r15-relative memory, the fuel pattern and the thread
 * pointer; the state pointer comes from the private TCB (test shortcut). */
__asm__(
    "    .text\n"
    "    .globl domain_body\n"
    "    .type domain_body, @function\n"
    "domain_body:\n"
    "    pushq %rbx\n pushq %rbp\n pushq %r12\n pushq %r13\n"
    "    subq $32, %rsp\n"
    "    movq 112(%r14), %r12\n"          /* K_TC_ARG: dom_state* */
    "    movq %rsp, %rax\n"
    "    subq %r15, %rax\n"
    "    movq %rax, 0(%r12)\n"           /* rsp - B */
    "    movq %r15, 8(%r12)\n"
    "    movq 32(%r14), %rax\n"          /* K_DCB_TP */
    "    movq %rax, 16(%r12)\n"
    "    xorl %r13d, %r13d\n"
    "    movq $0x4c01001, %rax\n movq $0x4c01002, %rbx\n movq $0x4c01003, %rbp\n"
    "    movq $0x4c01004, %rdx\n movq $0x4c01005, %rsi\n movq $0x4c01006, %rdi\n"
    "    movq $0x4c01007, %r8\n movq $0x4c01008, %r9\n movq $0x4c01009, %r10\n"
    "    movq $0x4c0100a, %r11\n"
    "    movq $0x4c010100, %rcx\n movq %rcx, %xmm15\n punpcklqdq %xmm15, %xmm15\n"
    "    .p2align 5\n"                    /* bundle boundary: the yield resumes at ra & ~31 */
    "1:\n"
    "    subq $1, 0(%r14)\n"             /* fuel check */
    "    jns 2f\n"
    "    call *8(%r14)\n"                /* yield stub: ra on the domain stack */
    "2:\n"
    "    cmpq $0x4c01001, %rax\n jne 91f\n"
    "    jmp 31f\n 91: movq $1, 32(%r12)\n jmp 9f\n 31:\n"
    "    cmpq $0x4c01002, %rbx\n jne 92f\n"
    "    jmp 32f\n 92: movq $2, 32(%r12)\n jmp 9f\n 32:\n"
    "    cmpq $0x4c01003, %rbp\n jne 93f\n"
    "    jmp 33f\n 93: movq $3, 32(%r12)\n jmp 9f\n 33:\n"
    "    cmpq $0x4c01004, %rdx\n jne 94f\n"
    "    jmp 34f\n 94: movq $4, 32(%r12)\n jmp 9f\n 34:\n"
    "    cmpq $0x4c01005, %rsi\n jne 95f\n"
    "    jmp 35f\n 95: movq $5, 32(%r12)\n jmp 9f\n 35:\n"
    "    cmpq $0x4c01006, %rdi\n jne 96f\n"
    "    jmp 36f\n 96: movq $6, 32(%r12)\n jmp 9f\n 36:\n"
    "    cmpq $0x4c01007, %r8\n jne 97f\n"
    "    jmp 37f\n 97: movq $7, 32(%r12)\n jmp 9f\n 37:\n"
    "    cmpq $0x4c01008, %r9\n jne 98f\n"
    "    jmp 38f\n 98: movq $8, 32(%r12)\n jmp 9f\n 38:\n"
    "    cmpq $0x4c01009, %r10\n jne 99f\n"
    "    jmp 39f\n 99: movq $9, 32(%r12)\n jmp 9f\n 39:\n"
    "    cmpq $0x4c0100a, %r11\n jne 910f\n"
    "    jmp 310f\n 910: movq $10, 32(%r12)\n jmp 9f\n 310:\n"
    "    movdqu %xmm15, (%rsp)\n"
    "    cmpq $0x4c010100, (%rsp)\n jne 201f\n"
    "    cmpq $0x4c010100, 8(%rsp)\n jne 202f\n"
    "    jmp 3f\n"
    "201: movq $11, 32(%r12)\n jmp 9f\n 202: movq $12, 32(%r12)\n jmp 9f\n"
    "9:  incq 40(%r12)\n"
    "3:  incq %r13\n"
    "    incq 56(%r12)\n"
    "    cmpq 24(%r12), %r13\n"
    "    jb 1b\n"
    "    movq $1, 48(%r12)\n"
    /* The program has no way back yet (RETURN trampoline is loader work):
     * end by touching the guard page below the window: the domain is killed. */
    "    movq -8(%r15), %rax\n"
    "    ud2\n"
    "domain_body_end:\n"
    "    .size domain_body, .-domain_body\n");
extern const uint8_t domain_body[], domain_body_end[];

/* void landing(void): where a forged return address lands after masking. */
__asm__(
    "    .text\n"
    "    .globl landing\n"
    "landing:\n"
    "    movq 112(%r14), %rax\n"         /* K_TC_ARG: marker address */
    "    movq $1, (%rax)\n"
    "    movq -8(%r15), %rax\n"         /* fault: killed */
    "    ud2\n"
    "landing_end:\n");
extern const uint8_t landing[], landing_end[];

/* void forge_yield(uintptr_t forged_ra): enters k_fuel_yield_stub with a
 * forged return address, as a racing attacker would arrange it. */
k_tcb *g_forge_tcb;
uintptr_t g_forged_ra;
__asm__(
    "    .text\n"
    "    .globl forge_yield\n"
    "forge_yield:\n"
    "    pushq %rbx\n"
    "    movq g_forge_tcb(%rip), %r14\n"
    "    movq 80(%r14), %rsp\n"         /* K_TC_DOM_RSP: domain stack, top-8 */
    "    pushq g_forged_ra(%rip)\n"   /* [rsp] = forged ra (as a racing call would leave it) */
    "    jmp k_fuel_yield_stub\n"
    "    ud2\n");

/* ---- fault hook: domain tasks are killed with their domain --------------- */
static sched_fault_action hook(const sched_fault_info *fi, void *ud) {
    (void)ud;
    return fi->domain || fi->dcb ? SCHED_FAULT_KILL_TASK : SCHED_FAULT_DEFAULT;
}

/* ---- the hostile sibling: rewrites the yielded task's stack ------------- */
static uintptr_t g_stack_top;
static u64 g_attack_writes;

static void attacker(void *arg) {
    volatile uint64_t *lo = (volatile uint64_t *)(g_stack_top - STACK_SIZE / 2);
    volatile uint64_t *frame = (volatile uint64_t *)(g_stack_top - 72); /* victim's rsp */
    for (int round = 0; round < 400; round++) {
        for (volatile uint64_t *p = lo; p < frame; p++) {
            *p = (uintptr_t)compromise;  /* where the OLD stub saved registers */
        }
        *(volatile uint64_t *)(g_stack_top - 8) = (uintptr_t)compromise + 3; /* ra slot */
        g_attack_writes++;
        k_yield();
    }
    (void)arg;
}

static int g_survivor_rounds;
static void survivor(void *arg) {
    for (int i = 0; i < 300; i++) {
        g_survivor_rounds++;
        k_yield();
    }
    (void)arg;
}

static void domain_check_entry_state(const dom_state *st) {
    KCHECK_EQ(st->rsp_off, STACK_TOP_OFF - 8 - 64); /* after 4 pushes and sub rsp,32 */
    KCHECK_EQ(st->r15, g_B);
}

/* Yielding domain task on an in-window stack under a stack-rewriting
 * sibling: registers intact, resume inside the window, runtime untouched. */
KTEST(stack_tamper_during_yield_cannot_compromise_runtime) {
    window_setup();
    put_code(KV_CODE_OFF + 32, domain_body, (size_t)(domain_body_end - domain_body));
    KCHECK(mprotect((void *)(g_B + STACK_TOP_OFF - STACK_SIZE), STACK_SIZE,
                    PROT_READ | PROT_WRITE) == 0);
    sched_t *s = sched_create(&(sched_config){.fuel_quantum = 7});
    sched_on_fault(s, hook, NULL);
    sched_domain *d = sched_domain_create(s, g_B);
    static dom_state st;
    memset(&st, 0, sizeof st);
    st.rounds_wanted = 60;
    g_stack_top = g_B + STACK_TOP_OFF;
    g_attack_writes = 0;
    g_compromised = 0;
    g_survivor_rounds = 0;

    sched_domain_entry e = {.domain = d, .entry = g_B + KV_CODE_OFF + 32  /* bundle 1 */,
                            .stack_top = (void *)g_stack_top, .arg = &st, .tp = 0x12345678};
    sched_task *victim = sched_spawn_domain_ex(s, &e, true);
    sched_spawn(s, "attacker", attacker, NULL);
    sched_spawn(s, "survivor", survivor, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);

    domain_check_entry_state(&st);
    KCHECK_EQ(st.tp, 0x12345678);
    KCHECK_EQ(sched_join(victim), -EFAULT); /* guard-page fault at the end: killed */
    KCHECK(g_attack_writes >= 300);
    KCHECK(st.iterations >= 60 && st.errors == 0 && st.finished == 1);
    KCHECK_EQ(g_compromised, 0);
    KCHECK_EQ(g_survivor_rounds, 300);
    KCHECK(sched_domain_dead(d));
    sched_domain_destroy(d);
    sched_destroy(s);
    window_teardown();
}

/* Forged return address (runtime address, unaligned): the resume lands at
 * B + (ra & ~31) inside the window, never at the runtime. */
static void forge_task(void *arg) {
    g_forged_ra = (uintptr_t)arg;
    __asm__ volatile("call forge_yield" : : :
                     "rax", "rcx", "rdx", "rsi", "rdi", "rbx",
                     "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory");
    g_compromised = 2; /* returned here: the stub must never do that */
}

static void run_forged(bool runtime_address) {
    window_setup();
    uintptr_t forged = runtime_address ? (uintptr_t)compromise + 3   /* a runtime address */
                                       : g_B + KV_CODE_OFF + 32 + 0x11; /* in-window, unaligned */
    /* the masked target's page (either the code page or a page reserved for it) */
    uintptr_t target = g_B + (forged & KV_BUNDLE_MASK);
    put_code((uintptr_t)target - g_B, landing, (size_t)(landing_end - landing));
    KCHECK(mprotect((void *)(g_B + STACK_TOP_OFF - STACK_SIZE), STACK_SIZE,
                    PROT_READ | PROT_WRITE) == 0);
    static u64 landed;
    static k_tcb tcb;
    sched_t *s = sched_create(NULL);
    sched_on_fault(s, hook, NULL);
    k_tcb_init(&tcb, 0);
    k_tcb_set_window(&tcb, g_B);
    tcb.arg = (uintptr_t)&landed;
    tcb.dom_rsp = (uint64_t *)(g_B + STACK_TOP_OFF - 8);
    tcb.hdr.fuel = -1;
    landed = 0;
    g_compromised = 0;
    g_forge_tcb = &tcb;
    g_stack_top = g_B + STACK_TOP_OFF;
    sched_spawn_opts o = {.name = "forged", .joinable = true, .tcb = &tcb};
    sched_task *t = sched_spawn_ex(s, &o, forge_task, (void *)forged);
    sched_spawn(s, "attacker", attacker, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(sched_join(t), -EFAULT); /* landing code faulted in the window */
    KCHECK_EQ(landed, 1);
    KCHECK_EQ(g_compromised, 0);
    KCHECK_EQ(tcb.hdr.fuel_yields, 1);
    sched_destroy(s);
    k_tcb_fini(&tcb);
    window_teardown();
}

KTEST(forged_return_address_is_masked_into_window) {
    run_forged(true);
    run_forged(false);
}

/* ---- KST-86: one fault kills every task of the domain --------------------- */
static void kill_from_task(void *arg) {
    sched_domain *d = arg;
    for (int i = 0; i < 5; i++) k_yield();
    sched_domain_kill(d);
}

static void run_domain_kill(bool by_fault) {
    window_setup();
    put_code(KV_CODE_OFF + 32, domain_body, (size_t)(domain_body_end - domain_body));
    KCHECK(mprotect((void *)(g_B + STACK_TOP_OFF - 4 * STACK_SIZE), 4 * STACK_SIZE,
                    PROT_READ | PROT_WRITE) == 0);
    sched_t *s = sched_create(&(sched_config){.fuel_quantum = 5});
    sched_on_fault(s, hook, NULL);
    sched_domain *d = sched_domain_create(s, g_B);
    static dom_state st[3];
    memset(st, 0, sizeof st);
    for (int i = 0; i < 3; i++) st[i].rounds_wanted = by_fault && i == 0 ? 3 : 1000000; /* 0 faults first */
    sched_task *t[3];
    for (int i = 0; i < 3; i++) {
        /* stacks 64 KiB apart, 16-byte aligned */
        uintptr_t top = g_B + STACK_TOP_OFF - (uintptr_t)i * STACK_SIZE;
        sched_domain_entry e = {.domain = d, .entry = g_B + KV_CODE_OFF + 32  /* bundle 1 */,
                                .stack_top = (void *)top, .arg = &st[i]};
        t[i] = sched_spawn_domain_ex(s, &e, true);
    }
    g_compromised = 0;
    g_survivor_rounds = 0;
    if (!by_fault) sched_spawn(s, "killer", kill_from_task, d);
    sched_spawn(s, "survivor", survivor, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    for (int i = 0; i < 3; i++) {
        KCHECK_EQ(sched_join(t[i]), -EFAULT);
        KCHECK_EQ(st[i].finished, by_fault && i == 0); /* task 0 completes, then faults */
        KCHECK_EQ(st[i].errors, 0);
    }
    if (by_fault) KCHECK(st[0].iterations >= 3);
    KCHECK(sched_domain_dead(d));
    KCHECK_EQ(g_survivor_rounds, 300);
    KCHECK_EQ(g_compromised, 0);
    sched_domain_destroy(d);
    sched_destroy(s);
    window_teardown();
}

KTEST(one_fault_kills_all_tasks_of_the_domain) { run_domain_kill(true); }
KTEST(domain_kill_from_a_task_stops_its_tasks) { run_domain_kill(false); }

/* ---- KST-86: thread pointer and TCB accessors ------------------------------ */
KTEST(thread_pointer_and_tcb_accessors) {
    sched_t *s = sched_create(NULL);
    k_tcb tcb;
    k_tcb_init(&tcb, 0);
    KCHECK_EQ(tcb.hdr.fuel_yield, k_fuel_yield_stub);
    KCHECK_EQ(tcb.hdr.tp, 0);
    sched_task *t = sched_spawn(s, "tp", survivor, NULL);
    KCHECK(sched_task_tcb(t) == NULL);
    sched_task_set_tp(t, 42); /* no TCB: ignored */
    sched_task_set_dcb(t, &tcb);
    KCHECK(sched_task_tcb(t) == &tcb);
    sched_task_set_tp(t, 42);
    KCHECK_EQ(sched_task_tcb(t)->hdr.tp, 42);
    KCHECK(sched_task_domain(t) == NULL);
    sched_run(s);
    k_tcb_fini(&tcb);
    sched_destroy(s);
}

KTEST_MAIN()
