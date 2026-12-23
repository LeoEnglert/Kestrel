/* KESTREL_PROF=FILE: a sampling profiler for porting and speed work. Every
 * millisecond of CPU time the running thread's instruction address is
 * noted; at exit FILE gets the window layout, the host's mappings and the
 * samples ("rip tid"), for tools/prof.py to name (a program's functions from
 * its .map, the runtime's from its symbols). Off unless asked for. */
#include "loader/loader_impl.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

#define MAX_SAMPLES (8u << 20)
static uint64_t *g_rip;
static uint32_t *g_tid;
static uint64_t *g_ret; /* [rsp]: the caller, for leaf functions (memcpy) */
static atomic_uint g_n;
static const char *g_out;
static uintptr_t g_first;

static void on_prof(int sig, siginfo_t *si, void *ctx)
{
    (void)sig, (void)si;
    unsigned i = atomic_fetch_add_explicit(&g_n, 1, memory_order_relaxed);
    if (i >= MAX_SAMPLES) return;
    g_rip[i] = (uint64_t)((ucontext_t *)ctx)->uc_mcontext.gregs[REG_RIP];
    g_tid[i] = (uint32_t)syscall(SYS_gettid);
    /* read without faulting: the stack pointer may be anywhere mid-switch */
    uint64_t ret = 0;
    struct iovec l = {&ret, 8}, r = {(void *)((ucontext_t *)ctx)->uc_mcontext.gregs[REG_RSP], 8};
    g_ret[i] = process_vm_readv(getpid(), &l, 1, &r, 1, 0) == 8 ? ret : 0;
}

static void dump(void)
{
    struct itimerval off = {0};
    setitimer(ITIMER_PROF, &off, NULL);
    FILE *f = fopen(g_out, "w");
    if (!f) return;
    fprintf(f, "windows %#lx %#llx %#x\n", (unsigned long)g_first, (unsigned long long)KV_WINDOW_STRIDE, KV_CODE_OFF);
    FILE *m = fopen("/proc/self/maps", "r");
    char line[512];
    while (m && fgets(line, sizeof line, m)) fprintf(f, "map %s", line);
    if (m) fclose(m);
    unsigned n = atomic_load(&g_n);
    if (n > MAX_SAMPLES) n = MAX_SAMPLES;
    for (unsigned i = 0; i < n; i++) fprintf(f, "%lx %u %lx\n", (unsigned long)g_rip[i], g_tid[i], (unsigned long)g_ret[i]);
    fclose(f);
}

/* KESTREL_PROF_AFTER=MS: start sampling that much later (to look at one part) */
static void *start_later(void *arg)
{
    (void)arg;
    const char *a = getenv("KESTREL_PROF_AFTER");
    if (a) usleep((useconds_t)atoi(a) * 1000);
    struct itimerval t = {{0, 1000}, {0, 1000}};
    setitimer(ITIMER_PROF, &t, NULL);
    const char *f = getenv("KESTREL_PROF_FOR"); /* MS: and stop after that long */
    if (f) {
        usleep((useconds_t)atoi(f) * 1000);
        struct itimerval off = {0};
        setitimer(ITIMER_PROF, &off, NULL);
    }
    return NULL;
}

void kld_prof_start(uintptr_t first_window)
{
    g_out = getenv("KESTREL_PROF");
    if (!g_out || g_rip) return;
    g_first = first_window;
    g_rip = malloc(MAX_SAMPLES * sizeof *g_rip);
    g_tid = malloc(MAX_SAMPLES * sizeof *g_tid);
    g_ret = malloc(MAX_SAMPLES * sizeof *g_ret);
    if (!g_rip || !g_tid || !g_ret) return;
    struct sigaction sa = {0};
    sa.sa_sigaction = on_prof;
    sa.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, NULL);
    atexit(dump);
    pthread_t th;
    if (pthread_create(&th, NULL, start_later, NULL) == 0) pthread_detach(th);
}
