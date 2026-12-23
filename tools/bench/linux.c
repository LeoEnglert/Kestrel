/* make bench (KST-61): the Linux counterparts of Kestrel's micro
 * benchmarks: a system call, a thread switch (two threads handing a turn
 * over through futex-backed condition variables), a pipe round trip between
 * two processes, process creation, and the loop of kbench.c without fuel
 * checks. Prints "BENCH name value unit". */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}

static volatile unsigned sink;

__attribute__((noinline)) static unsigned loop(unsigned n) {
    unsigned a = 1, b = 2;
    for (unsigned i = 0; i < n; i++) {
        a = a * 1664525u + b;
        b ^= a >> 7;
    }
    return a ^ b;
}

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int turn, rounds;

static void *other(void *arg) {
    (void)arg;
    for (int i = 0; i < rounds; i++) {
        pthread_mutex_lock(&mu);
        while (turn != 1) pthread_cond_wait(&cv, &mu);
        turn = 0;
        pthread_cond_signal(&cv);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

int main(void) {
    /* both threads and processes on one core (the last: builds tend to use
     * the first ones): a switch, not two cores talking */
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(sysconf(_SC_NPROCESSORS_ONLN) - 1, &one);
    sched_setaffinity(0, sizeof one, &one);

    const int calls = 5000000;
    double t0 = now_ns();
    for (int i = 0; i < calls; i++) sink += (unsigned)syscall(SYS_getppid);
    printf("BENCH linux_syscall %.1f ns\n", (now_ns() - t0) / calls);

    t0 = now_ns();
    for (int i = 0; i < calls; i++) sched_yield();
    printf("BENCH linux_yield_alone %.1f ns\n", (now_ns() - t0) / calls);

    rounds = 200000;
    pthread_t th;
    pthread_create(&th, NULL, other, NULL);
    t0 = now_ns();
    for (int i = 0; i < rounds; i++) {
        pthread_mutex_lock(&mu);
        turn = 1;
        pthread_cond_signal(&cv);
        while (turn != 0) pthread_cond_wait(&cv, &mu);
        pthread_mutex_unlock(&mu);
    }
    printf("BENCH linux_thread_switch %.1f ns\n", (now_ns() - t0) / (2.0 * rounds));
    pthread_join(th, NULL);

    int ab[2], ba[2];
    if (pipe(ab) || pipe(ba)) return 1;
    const int trips = 100000;
    pid_t pid = fork();
    if (pid == 0) {
        char c;
        for (int i = 0; i < trips; i++) {
            if (read(ab[0], &c, 1) != 1 || write(ba[1], &c, 1) != 1) _exit(1);
        }
        _exit(0);
    }
    t0 = now_ns();
    for (int i = 0; i < trips; i++) {
        char c = 'x';
        if (write(ab[1], &c, 1) != 1 || read(ba[0], &c, 1) != 1) return 1;
    }
    printf("BENCH linux_pipe_round_trip %.1f ns\n", (now_ns() - t0) / trips);
    waitpid(pid, NULL, 0);

    const int spawns = 2000;
    t0 = now_ns();
    for (int i = 0; i < spawns; i++) {
        pid_t p = fork();
        if (p == 0) _exit(0);
        waitpid(p, NULL, 0);
    }
    printf("BENCH linux_process_spawn_exit %.1f ns\n", (now_ns() - t0) / spawns);

    const unsigned n = 1000000000u;
    t0 = now_ns();
    sink = loop(n);
    printf("BENCH linux_loop_iteration %.3f ns\n", (now_ns() - t0) / n);
    return 0;
}
