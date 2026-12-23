/* KST-6: fd readiness via epoll, idle CPU use, wakeups from other threads. */
#include "ktest.h"
#include "sched/sched.h"

#include <fcntl.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <time.h>
#include <unistd.h>

static int g_pipe[2];
static int g_got;

static void pipe_reader(void *arg) {
    (void)arg;
    KCHECK_EQ(sched_wait_fd(g_pipe[0], EPOLLIN, 0), -EAGAIN); /* empty */
    int r = sched_wait_fd(g_pipe[0], EPOLLIN, 2000);
    KCHECK(r > 0 && (r & EPOLLIN));
    char c = 0;
    KCHECK_EQ(read(g_pipe[0], &c, 1), 1);
    KCHECK_EQ(c, 'x');
    g_got++;
}

static void pipe_writer(void *arg) {
    (void)arg;
    KCHECK(sched_wait_fd(g_pipe[1], EPOLLOUT, -1) & EPOLLOUT);
    sched_sleep_ms(10);
    KCHECK_EQ(write(g_pipe[1], "x", 1), 1);
}

KTEST(wait_fd_pipe) {
    sched_t *s = sched_create(NULL);
    KCHECK_EQ(pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK), 0);
    g_got = 0;
    sched_spawn(s, "reader", pipe_reader, NULL);
    sched_spawn(s, "writer", pipe_writer, NULL);
    KCHECK_EQ(sched_run(s), SCHED_RUN_IDLE);
    KCHECK_EQ(g_got, 1);
    close(g_pipe[0]);
    close(g_pipe[1]);
    sched_destroy(s);
}

static void timeout_reader(void *arg) {
    (void)arg;
    u64 t0 = k_now_ns();
    KCHECK_EQ(sched_wait_fd(g_pipe[0], EPOLLIN, 20), -ETIMEDOUT);
    KCHECK(k_now_ns() - t0 >= 20000000ull);
    KCHECK_EQ(sched_wait_fd(-1, EPOLLIN, 10), -EBADF);
    int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC); /* regular file */
    KCHECK_EQ(sched_wait_fd(fd, EPOLLIN, 10), -EPERM);
    close(fd);
}

KTEST(wait_fd_timeout_and_errors) {
    sched_t *s = sched_create(NULL);
    KCHECK_EQ(pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK), 0);
    sched_spawn(s, "reader", timeout_reader, NULL);
    sched_run(s);
    close(g_pipe[0]);
    close(g_pipe[1]);
    sched_destroy(s);
}

/* several tasks on the same fd; HUP wakes everyone */
static int g_hups;
static void hup_waiter(void *arg) {
    (void)arg;
    int r = sched_wait_fd(g_pipe[0], EPOLLIN, 2000);
    if (r > 0 && (r & EPOLLHUP)) g_hups++;
}

static void hup_closer(void *arg) {
    (void)arg;
    sched_sleep_ms(5);
    close(g_pipe[1]);
}

KTEST(wait_fd_many_waiters_hup) {
    sched_t *s = sched_create(NULL);
    KCHECK_EQ(pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK), 0);
    g_hups = 0;
    for (int i = 0; i < 4; i++) sched_spawn(s, "w", hup_waiter, NULL);
    sched_spawn(s, "closer", hup_closer, NULL);
    sched_run(s);
    KCHECK_EQ(g_hups, 4);
    close(g_pipe[0]);
    sched_destroy(s);
}

/* fd readiness noticed while other tasks keep the CPU busy */
static volatile int g_busy_stop;
static void busy(void *arg) {
    (void)arg;
    while (!g_busy_stop) k_yield();
}

static void busy_reader(void *arg) {
    (void)arg;
    int r = sched_wait_fd(g_pipe[0], EPOLLIN, 5000);
    KCHECK(r > 0);
    g_busy_stop = 1;
}

static void *thread_writer(void *arg) {
    (void)arg;
    usleep(20000);
    ssize_t r = write(g_pipe[1], "y", 1);
    (void)r;
    return NULL;
}

KTEST(wait_fd_while_busy_and_cross_thread) {
    sched_t *s = sched_create(NULL);
    KCHECK_EQ(pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK), 0);
    g_busy_stop = 0;
    sched_spawn(s, "busy", busy, NULL);
    sched_spawn(s, "reader", busy_reader, NULL);
    pthread_t th;
    pthread_create(&th, NULL, thread_writer, NULL);
    u64 t0 = k_now_ns();
    sched_run(s);
    KCHECK(k_now_ns() - t0 < 2000000000ull);
    pthread_join(th, NULL);
    close(g_pipe[0]);
    close(g_pipe[1]);
    sched_destroy(s);
}

/* An idle scheduler must block in epoll_wait, not spin. */
static void idle_sleeper(void *arg) {
    (void)arg;
    sched_sleep_ms(200);
}

static u64 cpu_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

KTEST(idle_uses_no_cpu) {
    sched_t *s = sched_create(NULL);
    sched_spawn(s, "sleeper", idle_sleeper, NULL);
    u64 c0 = cpu_ns(), t0 = k_now_ns();
    sched_run(s);
    u64 cpu = cpu_ns() - c0, wall = k_now_ns() - t0;
    fprintf(stderr, "  idle: %llu ms wall, %llu us cpu\n",
            (unsigned long long)(wall / 1000000), (unsigned long long)(cpu / 1000));
    KCHECK(wall >= 200000000ull);
    KCHECK(cpu < 20000000ull);
    sched_stats st;
    sched_get_stats(s, &st);
    KCHECK(st.polls <= 5);
    sched_destroy(s);
}

KTEST_MAIN()
