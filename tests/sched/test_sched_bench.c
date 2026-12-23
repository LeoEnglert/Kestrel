/* KST-5 micro-benchmarks (results go to the test log on stderr):
 *   raw k_ctx_switch, k_yield between two tasks, unbuffered channel round
 *   trip, task spawn+exit. Target: < 50 ns per context switch at -O2. */
#include "ktest.h"
#include "sched/sched_impl.h"

#include <stdlib.h>

#if SCHED_ASAN
#define SCALE 10
#else
#define SCALE 1
#endif

/* ---- raw switch: two contexts bouncing, no scheduler ----------------------- */
#if !SCHED_ASAN
static void *g_main_sp, *g_co_sp;

static K_NORETURN void co_entry(void *arg) {
    (void)arg;
    for (;;) k_ctx_switch(&g_co_sp, g_main_sp);
}
#endif

KTEST(bench_raw_ctx_switch) {
#if SCHED_ASAN
    fprintf(stderr, "  raw k_ctx_switch: skipped under ASan (needs fiber annotations)\n");
#else
    usize size = 64 * 1024;
    u8 *stack = aligned_alloc(4096, size);
    u64 *sp = (u64 *)(stack + size);
    *--sp = (u64)(uintptr_t)k_ctx_trampoline;
    *--sp = 0;                                /* rbp */
    *--sp = 0;                                /* rbx */
    *--sp = 0;                                /* r12: arg */
    *--sp = (u64)(uintptr_t)co_entry;         /* r13 */
    *--sp = 0;                                /* r14 */
    *--sp = 0;                                /* r15 */
    *--sp = 0x1f80ull | (0x037full << 32);
    g_co_sp = sp;
    const u64 n = 10000000;
    for (int i = 0; i < 1000; i++) k_ctx_switch(&g_main_sp, g_co_sp); /* warm up */
    u64 t0 = k_now_ns();
    for (u64 i = 0; i < n; i++) k_ctx_switch(&g_main_sp, g_co_sp);
    u64 dt = k_now_ns() - t0;
    double ns = (double)dt / (double)(2 * n);
    fprintf(stderr, "  BENCH raw k_ctx_switch: %.2f ns/switch\n", ns);
    KCHECK(ns < 1000); /* sanity only; the target (<50) is reported, not enforced */
    free(stack);
#endif
}

/* ---- k_yield ping-pong through the scheduler ----------------------------------- */
static u64 g_n;
static void yielder(void *arg) {
    (void)arg;
    for (u64 i = 0; i < g_n; i++) k_yield();
}

KTEST(bench_yield) {
    sched_t *s = sched_create(NULL);
    g_n = 2000000 / SCALE;
    sched_spawn(s, "y1", yielder, NULL);
    sched_spawn(s, "y2", yielder, NULL);
    u64 t0 = k_now_ns();
    sched_run(s);
    u64 dt = k_now_ns() - t0;
    double ns = (double)dt / (double)(2 * g_n);
    fprintf(stderr, "  BENCH k_yield (task->scheduler->task, 2 switches): %.2f ns/yield = %.2f ns/switch%s\n",
            ns, ns / 2, SCHED_ASAN ? " [ASan]" : "");
    sched_destroy(s);
}

/* ---- unbuffered channel round trip ------------------------------------------------ */
static sched_chan *g_ping, *g_pong;
static void chan_pinger(void *arg) {
    (void)arg;
    for (u64 i = 0; i < g_n; i++) {
        sched_chan_send(g_ping, &i);
        u64 v;
        sched_chan_recv(g_pong, &v);
    }
    sched_chan_close(g_ping);
}

static void chan_ponger(void *arg) {
    (void)arg;
    u64 v;
    while (sched_chan_recv(g_ping, &v) == 0) sched_chan_send(g_pong, &v);
}

KTEST(bench_channel_round_trip) {
    sched_t *s = sched_create(NULL);
    g_n = 500000 / SCALE;
    g_ping = sched_chan_create(sizeof(u64), 0);
    g_pong = sched_chan_create(sizeof(u64), 0);
    sched_spawn(s, "ping", chan_pinger, NULL);
    sched_spawn(s, "pong", chan_ponger, NULL);
    u64 t0 = k_now_ns();
    sched_run(s);
    u64 dt = k_now_ns() - t0;
    fprintf(stderr, "  BENCH unbuffered channel round trip: %.2f ns%s\n",
            (double)dt / (double)g_n, SCHED_ASAN ? " [ASan]" : "");
    sched_chan_destroy(g_ping);
    sched_chan_destroy(g_pong);
    sched_destroy(s);
}

/* ---- spawn + run + exit ------------------------------------------------------------ */
static void nop_task(void *arg) { (void)arg; }

KTEST(bench_spawn_exit) {
    sched_t *s = sched_create(NULL);
    const int batches = 100 / SCALE, per = 1000;
    u64 t0 = k_now_ns();
    for (int b = 0; b < batches; b++) {
        for (int i = 0; i < per; i++) sched_spawn(s, "nop", nop_task, NULL);
        sched_run(s);
    }
    u64 dt = k_now_ns() - t0;
    fprintf(stderr, "  BENCH spawn+run+exit (1000 concurrent, fresh mmaps): %.2f ns/task%s\n",
            (double)dt / (double)(batches * per), SCHED_ASAN ? " [ASan]" : "");
    const int n = 200000 / SCALE;
    t0 = k_now_ns();
    for (int b = 0; b < n / 32; b++) {
        for (int i = 0; i < 32; i++) sched_spawn(s, "nop", nop_task, NULL);
        sched_run(s);
    }
    dt = k_now_ns() - t0;
    fprintf(stderr, "  BENCH spawn+run+exit (32 concurrent, pooled stacks): %.2f ns/task%s\n",
            (double)dt / (double)n, SCHED_ASAN ? " [ASan]" : "");
    sched_destroy(s);
}

KTEST_MAIN()
