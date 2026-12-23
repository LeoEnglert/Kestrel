/* KST-5: guard-page stack overflow detection (in a forked child so the test
 * binary survives), the sched_on_fault kill path, and the watchdog. */
#include "ktest.h"
#include "sched/sched.h"

#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile int g_never; /* keeps the recursion "finite" for the compiler */

static __attribute__((noinline)) int recurse(int depth) {
    volatile char buf[600];
    buf[0] = (char)depth;
    if (g_never == depth) return 0;
    return recurse(depth + 1) + buf[0];
}

static void overflow_task(void *arg) {
    (void)arg;
    g_never = -1;
    recurse(0);
}

/* Run fn in a child; capture its stderr; return wait status. */
static int run_child(void (*fn)(void), char *out, usize cap) {
    int p[2];
    if (pipe(p)) return -1;
    fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[1], STDERR_FILENO);
        close(p[0]);
        fn();
        _exit(0);
    }
    close(p[1]);
    usize n = 0;
    ssize_t r;
    while (n + 1 < cap && (r = read(p[0], out + n, cap - 1 - n)) > 0) n += (usize)r;
    out[n] = 0;
    close(p[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return status;
}

static void child_overflow(void) {
    sched_t *s = sched_create(&(sched_config){.stack_size = 64 * 1024});
    sched_spawn(s, "deep-recursion", overflow_task, NULL);
    sched_run(s);
}

KTEST(guard_page_overflow_panics_in_child) {
    static char out[8192];
    int st = run_child(child_overflow, out, sizeof out);
    KCHECK(WIFSIGNALED(st));
    if (WIFSIGNALED(st)) KCHECK_EQ(WTERMSIG(st), SIGABRT);
    KCHECK(strstr(out, "task 'deep-recursion'") != NULL);
    KCHECK(strstr(out, "stack overflow") != NULL);
    if (!strstr(out, "stack overflow")) fprintf(stderr, "child output:\n%s\n", out);
}

/* A non-stack fault in a task is passed on to the previous handler (here the
 * default action or ASan's report), not misreported as an overflow. */
static void null_task(void *arg) {
    (void)arg;
    static volatile uintptr_t addr = 16;
    *(volatile int *)addr = 1;
}

static void child_null(void) {
    sched_t *s = sched_create(NULL);
    sched_spawn(s, "null-deref", null_task, NULL);
    sched_run(s);
}

KTEST(other_faults_are_chained) {
    static char out[16384];
    int st = run_child(child_null, out, sizeof out);
    KCHECK(!(WIFEXITED(st) && WEXITSTATUS(st) == 0));
    KCHECK(strstr(out, "stack overflow") == NULL);
}

/* Domain-kill path: the hook asks to kill only the faulting task. */
static volatile int g_hook_calls;
static volatile sched_fault_kind g_hook_kind;

static sched_fault_action kill_hook(const sched_fault_info *fi, void *ud) {
    (void)ud;
    g_hook_calls++;
    g_hook_kind = fi->kind;
    return fi->kind == SCHED_FAULT_STACK_OVERFLOW ? SCHED_FAULT_KILL_TASK : SCHED_FAULT_DEFAULT;
}

static int g_survivor_rounds;
static void survivor(void *arg) {
    (void)arg;
    for (int i = 0; i < 100; i++) {
        g_survivor_rounds++;
        k_yield();
    }
}

static int g_after_kill_ok;
static void after_kill(void *arg) {
    (void)arg;
    volatile char buf[8192]; /* reuses the killed task's pooled stack */
    buf[0] = 1;
    buf[8191] = 2;
    g_after_kill_ok = buf[0] + buf[8191];
}

KTEST(fault_hook_kills_only_the_task) {
    sched_t *s = sched_create(&(sched_config){.stack_size = 64 * 1024});
    sched_on_fault(s, kill_hook, NULL);
    g_hook_calls = 0;
    g_survivor_rounds = 0;
    g_after_kill_ok = 0;
    sched_spawn(s, "survivor", survivor, NULL);
    sched_spawn_opts o = {.name = "doomed", .joinable = true};
    sched_task *doomed = sched_spawn_ex(s, &o, overflow_task, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(sched_join(doomed), -EFAULT);
    KCHECK_EQ(g_hook_calls, 1);
    KCHECK_EQ(g_hook_kind, SCHED_FAULT_STACK_OVERFLOW);
    KCHECK_EQ(g_survivor_rounds, 100);
    sched_spawn(s, "after", after_kill, NULL);
    sched_run(s);
    KCHECK_EQ(g_after_kill_ok, 3);
    sched_destroy(s);
}

/* ---- watchdog ------------------------------------------------------------------ */
static pthread_mutex_t g_wd_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_wd_name[32];
static int g_wd_calls;
static u64 g_wd_ms;

static void wd_hook(sched_t *s, u64 id, const char *name, u64 stalled_ms, void *ud) {
    (void)s;
    (void)id;
    (void)ud;
    pthread_mutex_lock(&g_wd_mu);
    g_wd_calls++;
    snprintf(g_wd_name, sizeof g_wd_name, "%s", name);
    g_wd_ms = stalled_ms;
    pthread_mutex_unlock(&g_wd_mu);
}

static void hog(void *arg) {
    (void)arg;
    u64 end = k_now_ns() + 200000000ull; /* 200 ms without yielding */
    while (k_now_ns() < end) {}
}

static void polite(void *arg) {
    (void)arg;
    u64 end = k_now_ns() + 200000000ull; /* 200 ms, but yielding */
    while (k_now_ns() < end) sched_sleep_ms(1);
}

KTEST(watchdog_reports_stalled_task) {
    sched_t *s = sched_create(&(sched_config){.watchdog_ms = 40});
    sched_on_watchdog(s, wd_hook, NULL);
    g_wd_calls = 0;
    sched_spawn(s, "polite", polite, NULL);
    sched_spawn(s, "cpu-hog", hog, NULL);
    sched_run(s);
    pthread_mutex_lock(&g_wd_mu);
    KCHECK_EQ(g_wd_calls, 1);
    KCHECK_STR(g_wd_name, "cpu-hog");
    KCHECK(g_wd_ms >= 40);
    pthread_mutex_unlock(&g_wd_mu);
    sched_destroy(s);
}

KTEST(watchdog_default_logs) {
    sched_t *s = sched_create(&(sched_config){.watchdog_ms = 20});
    sched_spawn(s, "hog-logged", hog, NULL); /* default: K_WARN to stderr */
    sched_run(s);
    sched_destroy(s);
}

KTEST_MAIN()
