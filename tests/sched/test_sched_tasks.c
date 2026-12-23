/* KST-5/6: tasks, yield, join/exit, sleep ordering, wait queues, cross-thread
 * posts, stop, many tasks. */
#include "ktest.h"
#include "sched/sched.h"

#include <pthread.h>
#include <time.h>
#include <unistd.h>

static sched_t *g_s;

/* ---- ping-pong with k_yield ------------------------------------------------ */
static char g_log[64];
static int g_log_len;

static void pp_task(void *arg) {
    for (int i = 0; i < 5; i++) {
        g_log[g_log_len++] = *(const char *)arg;
        k_yield();
    }
}

KTEST(yield_ping_pong) {
    sched_t *s = sched_create(NULL);
    g_log_len = 0;
    sched_spawn(s, "a", pp_task, "a");
    sched_spawn(s, "b", pp_task, "b");
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    g_log[g_log_len] = 0;
    KCHECK_STR(g_log, "ababababab");
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK_EQ(st.tasks_live, 0);
    KCHECK_EQ(st.tasks_spawned, 2);
    KCHECK(st.switches >= 10);
    sched_destroy(s);
}

KTEST(run_without_tasks_returns) {
    sched_t *s = sched_create(NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK(sched_current() == NULL);
    k_yield(); /* no-op outside tasks */
    sched_destroy(s);
}

/* ---- names, current, join, exit ------------------------------------------------ */
static int g_order[16], g_order_n;

static volatile int g_really_exit = 1;
static void deep_exit(int depth) {
    if (depth == 0) {
        if (g_really_exit) sched_exit();
        return;
    }
    deep_exit(depth - 1);
    g_order[g_order_n++] = -1; /* never reached */
}

static void child_task(void *arg) {
    KCHECK_STR(sched_task_name(sched_current()), "child");
    KCHECK(sched_current_sched() == g_s);
    sched_sleep_ms(5);
    g_order[g_order_n++] = (int)(intptr_t)arg;
    if ((intptr_t)arg == 2) deep_exit(10);
}

static void parent_task(void *arg) {
    (void)arg;
    sched_spawn_opts o = {.name = "child", .joinable = true};
    sched_task *c1 = sched_spawn_ex(g_s, &o, child_task, (void *)1);
    sched_task *c2 = sched_spawn_ex(g_s, &o, child_task, (void *)2);
    KCHECK(sched_task_id(c1) != sched_task_id(c2));
    KCHECK_EQ(sched_join(c2), 0);
    KCHECK_EQ(sched_join(c1), 0);
    g_order[g_order_n++] = 3;
}

KTEST(join_and_exit) {
    g_s = sched_create(NULL);
    g_order_n = 0;
    sched_spawn(g_s, "parent", parent_task, NULL);
    sched_spawn_opts o = {.name = "child", .joinable = true};
    sched_task *late = sched_spawn_ex(g_s, &o, child_task, (void *)4);
    KCHECK_EQ(sched_run(g_s), SCHED_RUN_IDLE);
    KCHECK_EQ(sched_join(late), 0); /* join after run, outside tasks */
    KCHECK_EQ(g_order_n, 4);
    KCHECK_EQ(g_order[3], 3);
    sched_destroy(g_s);
}

/* ---- sleep ordering ---------------------------------------------------------------- */
typedef struct { int id; u64 ms; u64 start; } sleeper;
static int g_wake[16], g_wake_n;
static int g_too_early;

static void sleep_task(void *arg) {
    sleeper *sl = arg;
    sched_sleep_ms(sl->ms);
    if (k_now_ns() - sl->start < sl->ms * 1000000ull) g_too_early++;
    g_wake[g_wake_n++] = sl->id;
}

KTEST(sleep_ordering) {
    sched_t *s = sched_create(NULL);
    static sleeper sl[] = {{3, 30, 0}, {1, 10, 0}, {5, 50, 0}, {2, 20, 0}, {4, 40, 0}, {0, 0, 0}};
    g_wake_n = 0;
    g_too_early = 0;
    u64 now = k_now_ns();
    for (usize i = 0; i < K_ARRAY_LEN(sl); i++) {
        sl[i].start = now;
        sched_spawn(s, "sleeper", sleep_task, &sl[i]);
    }
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_wake_n, 6);
    for (int i = 0; i < g_wake_n; i++) KCHECK_EQ(g_wake[i], i);
    KCHECK_EQ(g_too_early, 0);
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK(st.idle_waits >= 1); /* slept in epoll, did not spin */
    sched_destroy(s);
}

static u64 g_deadline;
static void same_deadline_task(void *arg) {
    sched_sleep_until(g_deadline);
    g_wake[g_wake_n++] = (int)(intptr_t)arg;
}

KTEST(equal_deadlines_fifo) {
    sched_t *s = sched_create(NULL);
    g_wake_n = 0;
    g_deadline = k_now_ns() + 10000000ull;
    for (intptr_t i = 0; i < 8; i++) sched_spawn(s, "same", same_deadline_task, (void *)i);
    sched_run(s);
    KCHECK_EQ(g_wake_n, 8);
    for (int i = 0; i < 8; i++) KCHECK_EQ(g_wake[i], i);
    sched_destroy(s);
}

/* ---- wait queues --------------------------------------------------------------------- */
static sched_waitq g_wq;
static int g_items, g_consumed, g_woken, g_timeouts;

static void consumer(void *arg) {
    (void)arg;
    for (;;) {
        while (g_items == 0) {
            if (g_items < 0) return;
            sched_wait(&g_wq, -1);
        }
        if (g_items < 0) return;
        g_items--;
        g_consumed++;
    }
}

static void producer(void *arg) {
    (void)arg;
    for (int i = 0; i < 100; i++) {
        g_items++;
        sched_wake_one(&g_wq);
        if (i % 7 == 0) k_yield();
    }
    while (g_items > 0) k_yield();
    g_items = -1;
    sched_wake_all(&g_wq);
}

static void timeout_waiter(void *arg) {
    (void)arg;
    sched_waitq wq = SCHED_WAITQ_INIT(wq);
    u64 t0 = k_now_ns();
    if (sched_wait(&wq, 15) == -ETIMEDOUT && k_now_ns() - t0 >= 15000000ull) g_timeouts++;
    if (sched_wait(&wq, 0) == -EAGAIN) g_timeouts++;
    KCHECK(sched_waitq_empty(&wq));
}

static void wake_all_waiter(void *arg) {
    (void)arg;
    if (sched_wait(&g_wq, -1) == 0) g_woken++;
}

static void wake_all_waker(void *arg) {
    (void)arg;
    KCHECK_EQ(sched_wake_all(&g_wq), 5);
    KCHECK(!sched_wake_one(&g_wq));
}

KTEST(wait_queues) {
    sched_t *s = sched_create(NULL);
    sched_waitq_init(&g_wq);
    g_items = g_consumed = g_woken = g_timeouts = 0;
    for (int i = 0; i < 3; i++) sched_spawn(s, "consumer", consumer, NULL);
    sched_spawn(s, "producer", producer, NULL);
    sched_spawn(s, "timeout", timeout_waiter, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_consumed, 100);
    KCHECK_EQ(g_timeouts, 2);

    for (int i = 0; i < 5; i++) sched_spawn(s, "w", wake_all_waiter, NULL);
    sched_spawn(s, "waker", wake_all_waker, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_woken, 5);
    sched_destroy(s);
}

/* ---- cross-thread: post, wake, stop ------------------------------------------------- */
static int g_posted;
static void post_cb(void *arg) {
    g_posted++;
    sched_wake_one((sched_waitq *)arg);
}

static void *poster_thread(void *arg) {
    usleep(20000);
    sched_post(g_s, post_cb, arg);
    return NULL;
}

static void wait_for_post(void *arg) {
    KCHECK_EQ(sched_wait((sched_waitq *)arg, 2000), 0);
}

KTEST(post_from_other_thread) {
    g_s = sched_create(NULL);
    sched_waitq wq = SCHED_WAITQ_INIT(wq);
    g_posted = 0;
    sched_spawn(g_s, "waiter", wait_for_post, &wq);
    pthread_t th;
    pthread_create(&th, NULL, poster_thread, &wq);
    u64 t0 = k_now_ns();
    KCHECK_EQ(sched_run(g_s), SCHED_RUN_IDLE);
    KCHECK(k_now_ns() - t0 < 1000000000ull); /* woken by eventfd, not timeout */
    pthread_join(th, NULL);
    KCHECK_EQ(g_posted, 1);
    sched_destroy(g_s);
}

static void spinner(void *arg) {
    (void)arg;
    for (;;) k_yield();
}

static void blocker(void *arg) {
    (void)arg;
    sched_waitq wq = SCHED_WAITQ_INIT(wq);
    sched_wait(&wq, -1);
}

static void *stopper_thread(void *arg) {
    usleep(20000);
    sched_stop(arg);
    return NULL;
}

KTEST(stop_from_other_thread) {
    sched_t *s = sched_create(NULL);
    sched_spawn(s, "spinner", spinner, NULL);
    sched_spawn(s, "blocker", blocker, NULL);
    pthread_t th;
    pthread_create(&th, NULL, stopper_thread, s);
    KCHECK_EQ(sched_run(s), SCHED_RUN_STOPPED);
    pthread_join(th, NULL);
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK_EQ(st.tasks_live, 2);
    sched_destroy(s); /* frees the unfinished tasks */
}

/* ---- many tasks: 10k tasks ping-pong in pairs and exit ------------------------------- */
#define NPAIRS 5000
typedef struct { sched_chan *ping, *pong; int rounds; } pair;
static long g_pp_sum;

static void pinger(void *arg) {
    pair *p = arg;
    for (int i = 0; i < p->rounds; i++) {
        int v = i, r;
        sched_chan_send(p->ping, &v);
        sched_chan_recv(p->pong, &r);
        g_pp_sum += r;
    }
    sched_chan_close(p->ping);
}

static void ponger(void *arg) {
    pair *p = arg;
    int v;
    while (sched_chan_recv(p->ping, &v) == 0) {
        v++;
        sched_chan_send(p->pong, &v);
    }
}

KTEST(ten_thousand_tasks) {
    sched_t *s = sched_create(NULL);
    pair *pairs = k_xcalloc(NPAIRS, sizeof *pairs);
    g_pp_sum = 0;
    for (int i = 0; i < NPAIRS; i++) {
        pairs[i] = (pair){sched_chan_create(sizeof(int), 0), sched_chan_create(sizeof(int), 0), 10};
        sched_spawn(s, "ping", pinger, &pairs[i]);
        sched_spawn(s, "pong", ponger, &pairs[i]);
    }
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_pp_sum, (long)NPAIRS * 55); /* sum of 1..10 per pair */
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK_EQ(st.tasks_live, 0);
    KCHECK_EQ(st.tasks_spawned, 2 * NPAIRS);
    KCHECK(st.stacks_pooled <= 64);
    KCHECK_EQ(st.stacks_mapped, st.stacks_pooled); /* everything else unmapped */

    /* second wave reuses pooled stacks */
    for (int i = 0; i < 10; i++) {
        sched_chan_destroy(pairs[i].ping);
        sched_chan_destroy(pairs[i].pong);
        pairs[i] = (pair){sched_chan_create(sizeof(int), 0), sched_chan_create(sizeof(int), 0), 3};
        sched_spawn(s, "ping", pinger, &pairs[i]);
        sched_spawn(s, "pong", ponger, &pairs[i]);
    }
    sched_stats st2;
    sched_get_stats(s, &st2);
    KCHECK_EQ(st2.stacks_mapped, st.stacks_mapped); /* no new mmaps */
    sched_run(s);
    for (int i = 0; i < NPAIRS; i++) {
        sched_chan_destroy(pairs[i].ping);
        sched_chan_destroy(pairs[i].pong);
    }
    free(pairs);
    sched_destroy(s);
}

/* ---- custom stack size ----------------------------------------------------------------- */
static void big_frame(void *arg) {
    volatile char buf[48 * 1024];
    buf[0] = 1;
    buf[sizeof buf - 1] = 2;
    *(int *)arg = buf[0] + buf[sizeof buf - 1];
}

KTEST(custom_stack_size) {
    sched_t *s = sched_create(&(sched_config){.stack_size = 16 * 1024});
    int r = 0;
    sched_spawn_opts o = {.name = "big", .stack_size = 1024 * 1024};
    sched_spawn_ex(s, &o, big_frame, &r);
    sched_run(s);
    KCHECK_EQ(r, 3);
    sched_destroy(s);
}

KTEST_MAIN()
