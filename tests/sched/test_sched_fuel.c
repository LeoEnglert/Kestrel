/* KST-7: fuel accounting. A hand-written assembly "hostile loop" that never
 * yields voluntarily but carries the isolator's fuel check must not starve
 * other tasks, and k_fuel_yield_stub must preserve every register (saved on
 * the TCB's private runtime stack, KST-85). */
#include "ktest.h"
#include "sched/sched.h"

typedef struct hostile_state {
    volatile u64 iterations; /* +0 */
    volatile u64 errors;     /* +8: register corruption detected */
    volatile int stop;       /* +16 */
} hostile_state;

/* void hostile_loop(k_dcb_hdr *dcb, hostile_state *st)
 *
 * Mimics isolated code: r14 = DCB, fuel check at the loop back-edge, every
 * other GPR and all 16 xmm registers hold canaries that are verified after
 * every iteration (i.e. after every trip through k_fuel_yield_stub). */
#define STR_(x) #x
#define STR(x) STR_(x)
__asm__(
    "    .text\n"
    "    .globl hostile_loop\n"
    "    .type hostile_loop, @function\n"
    "hostile_loop:\n"
    "    pushq %rbx\n pushq %rbp\n pushq %r12\n pushq %r13\n pushq %r14\n pushq %r15\n"
    "    subq $24, %rsp\n"
    "    movq %rdi, %r14\n"            /* DCB */
    "    movq %rsi, %r12\n"            /* state */
    "    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
    "    movq $(0x5a5a0100 + \\n), %r15\n"
    "    movq %r15, %xmm\\n\n"
    "    punpcklqdq %xmm\\n, %xmm\\n\n" /* canary in both halves */
    "    .endr\n"
    "    movq $0x5a5a0010, %rax\n"
    "    movq $0x5a5a0011, %rbx\n"
    "    movq $0x5a5a0012, %rcx\n"
    "    movq $0x5a5a0013, %rdx\n"
    "    movq $0x5a5a0014, %rsi\n"
    "    movq $0x5a5a0015, %rdi\n"
    "    movq $0x5a5a0016, %rbp\n"
    "    movq $0x5a5a0018, %r8\n"
    "    movq $0x5a5a0019, %r9\n"
    "    movq $0x5a5a001a, %r10\n"
    "    movq $0x5a5a001b, %r11\n"
    "    movq $0x5a5a001d, %r13\n"
    "1:\n"
    /* ---- isolator fuel check ---- */
    "    subq $1, " STR(K_DCB_FUEL) "(%r14)\n"
    "    jns 2f\n"
    "    call *" STR(K_DCB_FUEL_YIELD) "(%r14)\n"
    "2:\n"
    /* ---- verify canaries ---- */
    "    cmpq $0x5a5a0010, %rax\n jne 8f\n"
    "    cmpq $0x5a5a0011, %rbx\n jne 8f\n"
    "    cmpq $0x5a5a0012, %rcx\n jne 8f\n"
    "    cmpq $0x5a5a0013, %rdx\n jne 8f\n"
    "    cmpq $0x5a5a0014, %rsi\n jne 8f\n"
    "    cmpq $0x5a5a0015, %rdi\n jne 8f\n"
    "    cmpq $0x5a5a0016, %rbp\n jne 8f\n"
    "    cmpq $0x5a5a0018, %r8\n jne 8f\n"
    "    cmpq $0x5a5a0019, %r9\n jne 8f\n"
    "    cmpq $0x5a5a001a, %r10\n jne 8f\n"
    "    cmpq $0x5a5a001b, %r11\n jne 8f\n"
    "    cmpq $0x5a5a001d, %r13\n jne 8f\n"
    "    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
    "    movdqu %xmm\\n, (%rsp)\n"
    "    cmpq $(0x5a5a0100 + \\n), (%rsp)\n jne 8f\n"
    "    cmpq $(0x5a5a0100 + \\n), 8(%rsp)\n jne 8f\n"
    "    .endr\n"
    "    jmp 3f\n"
    "8:  incq 8(%r12)\n"
    "3:  incq (%r12)\n"
    "    cmpl $0, 16(%r12)\n"
    "    je 1b\n"
    "    addq $24, %rsp\n"
    "    popq %r15\n popq %r14\n popq %r13\n popq %r12\n popq %rbp\n popq %rbx\n"
    "    ret\n"
    "    .size hostile_loop, .-hostile_loop\n");
void hostile_loop(k_dcb_hdr *dcb, hostile_state *st);

static k_tcb g_tcb;
static hostile_state g_hs;
static int g_good_done;
static u64 g_good_rounds;

static void hostile_task(void *arg) {
    (void)arg;
    hostile_loop(&g_tcb.hdr, &g_hs);
}

/* Trash every register the stub must preserve, so that a missing restore in
 * k_fuel_yield_stub is caught by the hostile loop's canary checks. */
static void clobber_regs(void) {
    __asm__ volatile(
        ".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
        "pcmpeqd %%xmm\\n, %%xmm\\n\n"
        ".endr\n"
        "movq $-1, %%rax\n movq $-1, %%rcx\n movq $-1, %%rdx\n movq $-1, %%rsi\n"
        "movq $-1, %%rdi\n movq $-1, %%r8\n movq $-1, %%r9\n movq $-1, %%r10\n movq $-1, %%r11\n"
        ::: "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory",
            "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8",
            "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}

static void good_task(void *arg) {
    for (int i = 0; i < 200; i++) {
        g_good_rounds++;
        clobber_regs();
        k_yield();
    }
    if (++g_good_done == (int)(intptr_t)arg) g_hs.stop = 1;
}

static int g_timer_fired;
static void timer_task(void *arg) {
    (void)arg;
    sched_sleep_ms(20); /* timers must fire although the run queue never drains */
    g_timer_fired = 1;
}

KTEST(hostile_loop_cannot_starve_others) {
    sched_t *s = sched_create(NULL);
    k_tcb_init(&g_tcb, 1000);
    g_hs = (hostile_state){0};
    g_good_done = 0;
    g_good_rounds = 0;
    g_timer_fired = 0;
    KCHECK(g_tcb.hdr.fuel_yield == k_fuel_yield_stub);
    KCHECK(g_tcb.private_map != NULL && g_tcb.hdr.tp == 0);
    sched_spawn_opts o = {.name = "hostile", .tcb = &g_tcb};
    sched_spawn_ex(s, &o, hostile_task, NULL); /* runs first */
    sched_spawn(s, "timer", timer_task, NULL);
    for (int i = 0; i < 3; i++) sched_spawn(s, "good", good_task, (void *)3);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_good_done, 3);
    KCHECK_EQ(g_good_rounds, 600);
    KCHECK_EQ(g_hs.errors, 0);
    KCHECK(g_hs.iterations >= 200 * 1000);
    KCHECK(g_tcb.hdr.fuel_yields >= 200);
    KCHECK_EQ(g_timer_fired, 1);
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK_EQ(st.fuel_yields, g_tcb.hdr.fuel_yields);
    fprintf(stderr, "  hostile loop: %llu iterations, %llu fuel yields, %llu errors\n",
            (unsigned long long)g_hs.iterations, (unsigned long long)g_tcb.hdr.fuel_yields,
            (unsigned long long)g_hs.errors);
    sched_destroy(s);
}

/* The hostile loop runs until a timer-driven task stops it: proves sleeping
 * tasks are woken while an isolated loop keeps the CPU busy. */
static void stopper_after_sleep(void *arg) {
    (void)arg;
    sched_sleep_ms(30);
    g_timer_fired = 1;
    g_hs.stop = 1;
}

KTEST(hostile_loop_vs_timer) {
    sched_t *s = sched_create(&(sched_config){.fuel_quantum = 5000});
    k_tcb_init(&g_tcb, 0); /* scheduler default quantum */
    g_hs = (hostile_state){0};
    g_timer_fired = 0;
    sched_spawn_opts o = {.name = "hostile", .tcb = &g_tcb};
    sched_spawn_ex(s, &o, hostile_task, NULL);
    sched_spawn(s, "stopper", stopper_after_sleep, NULL);
    u64 t0 = k_now_ns();
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    u64 ms = (k_now_ns() - t0) / 1000000;
    KCHECK_EQ(g_timer_fired, 1);
    KCHECK(ms >= 30 && ms < 2000);
    KCHECK_EQ(g_hs.errors, 0);
    KCHECK(g_tcb.hdr.fuel_yields > 10);
    sched_destroy(s);
}

/* Called outside any task the stub just refills. */
KTEST(fuel_stub_outside_scheduler) {
    k_tcb_init(&g_tcb, 50);
    g_hs = (hostile_state){0};
    g_hs.stop = 1; /* one iteration */
    g_tcb.hdr.fuel = 0;
    hostile_loop(&g_tcb.hdr, &g_hs); /* fuel 0 -> -1 -> stub */
    KCHECK_EQ(g_hs.errors, 0);
    KCHECK_EQ(g_hs.iterations, 1);
    KCHECK_EQ(g_tcb.hdr.fuel_yields, 1);
    KCHECK_EQ(g_tcb.hdr.fuel, 50);
    k_tcb_fini(&g_tcb);
}

KTEST_MAIN()
