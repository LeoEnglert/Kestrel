/* KST-6: channels (unbuffered, buffered, close, try, timeout, select). */
#include "ktest.h"
#include "sched/sched.h"

static void run1(const char *name, sched_fn fn, void *arg) {
    sched_t *s = sched_create(NULL);
    sched_spawn(s, name, fn, arg);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    sched_destroy(s);
}

/* ---- unbuffered: rendezvous ----------------------------------------------- */
static sched_chan *g_ch;
static int g_sent_flag, g_flag_seen_before_recv, g_recv_sum;

static void ub_sender(void *arg) {
    (void)arg;
    int v = 42;
    KCHECK_EQ(sched_chan_send(g_ch, &v), 0);
    g_sent_flag = 1;
    for (int i = 1; i <= 100; i++) KCHECK_EQ(sched_chan_send(g_ch, &i), 0);
    sched_chan_close(g_ch);
}

static void ub_receiver(void *arg) {
    (void)arg;
    for (int i = 0; i < 10; i++) k_yield(); /* sender must be blocked meanwhile */
    g_flag_seen_before_recv = g_sent_flag;
    int v;
    KCHECK_EQ(sched_chan_recv(g_ch, &v), 0);
    KCHECK_EQ(v, 42);
    int expect = 1;
    while (sched_chan_recv(g_ch, &v) == 0) {
        KCHECK_EQ(v, expect);
        expect++;
        g_recv_sum += v;
    }
    KCHECK_EQ(v, 0); /* zeroed on close */
}

KTEST(unbuffered_rendezvous) {
    sched_t *s = sched_create(NULL);
    g_ch = sched_chan_create(sizeof(int), 0);
    g_sent_flag = g_recv_sum = 0;
    g_flag_seen_before_recv = -1;
    int v = 1;
    KCHECK_EQ(sched_chan_try_send(g_ch, &v), -EAGAIN); /* nobody receiving */
    KCHECK_EQ(sched_chan_try_recv(g_ch, &v), -EAGAIN);
    sched_spawn(s, "sender", ub_sender, NULL);
    sched_spawn(s, "receiver", ub_receiver, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_flag_seen_before_recv, 0);
    KCHECK_EQ(g_recv_sum, 5050);
    KCHECK(sched_chan_closed(g_ch));
    sched_chan_destroy(g_ch);
    sched_destroy(s);
}

/* ---- buffered ---------------------------------------------------------------- */
KTEST(buffered_try_and_fifo) {
    sched_chan *ch = sched_chan_create(sizeof(u64), 4);
    KCHECK_EQ(sched_chan_cap(ch), 4);
    for (u64 i = 0; i < 4; i++) KCHECK_EQ(sched_chan_try_send(ch, &i), 0);
    u64 v = 99;
    KCHECK_EQ(sched_chan_try_send(ch, &v), -EAGAIN);
    KCHECK_EQ(sched_chan_len(ch), 4);
    for (u64 i = 0; i < 2; i++) {
        KCHECK_EQ(sched_chan_try_recv(ch, &v), 0);
        KCHECK_EQ(v, i);
    }
    u64 w = 4;
    KCHECK_EQ(sched_chan_try_send(ch, &w), 0); /* wraps around */
    w = 5;
    KCHECK_EQ(sched_chan_try_send(ch, &w), 0);
    for (u64 i = 2; i < 6; i++) {
        KCHECK_EQ(sched_chan_try_recv(ch, &v), 0);
        KCHECK_EQ(v, i);
    }
    KCHECK_EQ(sched_chan_try_recv(ch, &v), -EAGAIN);
    sched_chan_destroy(ch);
}

/* ---- close semantics ----------------------------------------------------------- */
static int g_res[8];

static void blocked_recv(void *arg) {
    int v = 7;
    g_res[(intptr_t)arg] = sched_chan_recv(g_ch, &v);
    if (v != 0) g_res[(intptr_t)arg] = 1000; /* must be zeroed */
}

static void blocked_send(void *arg) {
    int v = 7;
    g_res[(intptr_t)arg] = sched_chan_send(g_ch, &v);
}

static void closer(void *arg) {
    (void)arg;
    k_yield(); /* let everyone block */
    sched_chan_close(g_ch);
    sched_chan_close(g_ch); /* no-op */
}

KTEST(close_wakes_receivers_and_senders) {
    sched_t *s = sched_create(NULL);
    g_ch = sched_chan_create(sizeof(int), 0);
    for (intptr_t i = 0; i < 3; i++) sched_spawn(s, "r", blocked_recv, (void *)i);
    sched_spawn(s, "closer", closer, NULL);
    sched_run(s);
    for (int i = 0; i < 3; i++) KCHECK_EQ(g_res[i], -EPIPE);
    sched_chan_destroy(g_ch);

    g_ch = sched_chan_create(sizeof(int), 1);
    for (intptr_t i = 0; i < 3; i++) sched_spawn(s, "s", blocked_send, (void *)i);
    sched_spawn(s, "closer", closer, NULL);
    sched_run(s);
    /* first send fills the buffer, the others block and fail on close */
    KCHECK_EQ(g_res[0], 0);
    KCHECK_EQ(g_res[1], -EPIPE);
    KCHECK_EQ(g_res[2], -EPIPE);
    int v;
    KCHECK_EQ(sched_chan_try_recv(g_ch, &v), 0); /* buffered data survives close */
    KCHECK_EQ(v, 7);
    KCHECK_EQ(sched_chan_try_recv(g_ch, &v), -EPIPE);
    KCHECK_EQ(sched_chan_try_send(g_ch, &v), -EPIPE);
    sched_chan_destroy(g_ch);
    sched_destroy(s);
}

/* ---- buffered with blocked senders/receivers -------------------------------------- */
#define NPROD 4
#define NCONS 4
#define PER_PROD 5000
static long g_total;
static int g_cons_done;

static void prod(void *arg) {
    for (int i = 1; i <= PER_PROD; i++) {
        long v = i + (long)(intptr_t)arg * 1000000;
        sched_chan_send(g_ch, &v);
        if (i % 13 == 0) k_yield();
    }
}

static void cons(void *arg) {
    (void)arg;
    long v;
    while (sched_chan_recv(g_ch, &v) == 0) g_total += v;
    g_cons_done++;
}

static void prod_closer(void *arg) {
    sched_task **ps = arg;
    for (int i = 0; i < NPROD; i++) sched_join(ps[i]);
    sched_chan_close(g_ch);
}

KTEST(mpmc_buffered_stress) {
    sched_t *s = sched_create(NULL);
    g_ch = sched_chan_create(sizeof(long), 3);
    g_total = 0;
    g_cons_done = 0;
    sched_task *ps[NPROD];
    for (int i = 0; i < NCONS; i++) sched_spawn(s, "cons", cons, NULL);
    for (intptr_t i = 0; i < NPROD; i++) {
        sched_spawn_opts o = {.name = "prod", .joinable = true};
        ps[i] = sched_spawn_ex(s, &o, prod, (void *)i);
    }
    sched_spawn(s, "closer", prod_closer, ps);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    long expect = 0;
    for (long p = 0; p < NPROD; p++) expect += (long)PER_PROD * (PER_PROD + 1) / 2 + p * 1000000L * PER_PROD;
    KCHECK_EQ(g_total, expect);
    KCHECK_EQ(g_cons_done, NCONS);
    sched_chan_destroy(g_ch);
    sched_destroy(s);
}

/* ---- timeouts -------------------------------------------------------------------- */
static void timeouts_task(void *arg) {
    (void)arg;
    sched_chan *ch = sched_chan_create(sizeof(int), 0);
    int v = 1;
    u64 t0 = k_now_ns();
    KCHECK_EQ(sched_chan_recv_timeout(ch, &v, 20), -ETIMEDOUT);
    KCHECK(k_now_ns() - t0 >= 20000000ull);
    KCHECK_EQ(sched_chan_send_timeout(ch, &v, 5), -ETIMEDOUT);
    KCHECK_EQ(sched_chan_recv_timeout(ch, &v, 0), -EAGAIN);
    sched_chan_destroy(ch); /* timed-out waiters were unlinked */
}

KTEST(timeouts) { run1("timeouts", timeouts_task, NULL); }

/* ---- zero-size elements (signal channels) ------------------------------------------ */
static void sig_waiter(void *arg) {
    KCHECK_EQ(sched_chan_recv(arg, NULL), 0);
    KCHECK_EQ(sched_chan_recv(arg, NULL), -EPIPE);
}

static void sig_sender(void *arg) {
    KCHECK_EQ(sched_chan_send(arg, NULL), 0);
    sched_chan_close(arg);
}

KTEST(zero_size_elements) {
    sched_t *s = sched_create(NULL);
    sched_chan *ch = sched_chan_create(0, 0);
    sched_spawn(s, "w", sig_waiter, ch);
    sched_spawn(s, "s", sig_sender, ch);
    sched_run(s);
    sched_chan_destroy(ch);
    sched_destroy(s);
}

/* ---- select ------------------------------------------------------------------------- */
static sched_chan *g_a, *g_b, *g_out;
static int g_from_a, g_from_b, g_sel_timeouts, g_sel_sent;

static void feeder(void *arg) {
    sched_chan *ch = arg;
    for (int i = 0; i < 50; i++) {
        sched_chan_send(ch, &i);
        if (i % 3 == 0) sched_sleep_ms(1);
    }
    sched_chan_close(ch);
}

static void selector(void *arg) {
    (void)arg;
    int va, vb, out = 5;
    bool a_open = true, b_open = true;
    while (a_open || b_open) {
        sched_select_case cs[] = {
            {.ch = a_open ? g_a : NULL, .elem = &va},
            {.ch = b_open ? g_b : NULL, .elem = &vb},
        };
        int r = sched_select(cs, 2, 1000);
        KCHECK(r >= 0);
        if (r < 0) break;
        if (cs[r].status == -EPIPE) {
            if (r == 0) a_open = false;
            else b_open = false;
            continue;
        }
        if (r == 0) g_from_a++;
        else g_from_b++;
    }
    /* timeout and poll */
    sched_select_case none[] = {{.ch = g_out, .send = false, .elem = &va}};
    if (sched_select(none, 1, 10) == -ETIMEDOUT) g_sel_timeouts++;
    if (sched_select(none, 1, 0) == -EAGAIN) g_sel_timeouts++;
    /* send case completes when someone receives */
    sched_select_case snd[] = {{.ch = g_out, .send = true, .elem = &out}, {.ch = NULL}};
    if (sched_select(snd, 2, -1) == 0 && snd[0].status == 0) g_sel_sent++;
}

static void out_reader(void *arg) {
    (void)arg;
    sched_sleep_ms(30);
    int v;
    KCHECK_EQ(sched_chan_recv(g_out, &v), 0);
    KCHECK_EQ(v, 5);
}

KTEST(select_multiple_channels) {
    sched_t *s = sched_create(NULL);
    g_a = sched_chan_create(sizeof(int), 0);
    g_b = sched_chan_create(sizeof(int), 2);
    g_out = sched_chan_create(sizeof(int), 0);
    g_from_a = g_from_b = g_sel_timeouts = g_sel_sent = 0;
    sched_spawn(s, "fa", feeder, g_a);
    sched_spawn(s, "fb", feeder, g_b);
    sched_spawn(s, "sel", selector, NULL);
    sched_spawn(s, "out", out_reader, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_from_a, 50);
    KCHECK_EQ(g_from_b, 50);
    KCHECK_EQ(g_sel_timeouts, 2);
    KCHECK_EQ(g_sel_sent, 1);
    sched_chan_destroy(g_a);
    sched_chan_destroy(g_b);
    sched_chan_destroy(g_out);
    sched_destroy(s);
}

/* select with many cases (heap-allocated waiter array) */
static void many_select(void *arg) {
    sched_chan **chs = arg;
    sched_select_case cs[20];
    int vals[20];
    for (int i = 0; i < 20; i++) cs[i] = (sched_select_case){.ch = chs[i], .elem = &vals[i]};
    int r = sched_select(cs, 20, -1);
    KCHECK_EQ(r, 17);
    KCHECK_EQ(vals[17], 1717);
}

static void many_sender(void *arg) {
    sched_chan **chs = arg;
    k_yield();
    int v = 1717;
    sched_chan_send(chs[17], &v);
}

KTEST(select_many_cases) {
    sched_t *s = sched_create(NULL);
    sched_chan *chs[20];
    for (int i = 0; i < 20; i++) chs[i] = sched_chan_create(sizeof(int), 0);
    sched_spawn(s, "sel", many_select, chs);
    sched_spawn(s, "snd", many_sender, chs);
    sched_run(s);
    for (int i = 0; i < 20; i++) sched_chan_destroy(chs[i]);
    sched_destroy(s);
}

KTEST_MAIN()
