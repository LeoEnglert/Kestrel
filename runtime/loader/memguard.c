/* Memory guard: no program can take the system's memory.
 *
 * Kestrel is one Linux process (PID 1 on a real machine): if memory runs out,
 * the kernel has nothing it may end and panics, and everything stops. So
 * before that happens, Kestrel itself says no and, if needed, ends the
 * program that holds the most memory, like closing it in Task Manager:
 *   - a program's heap does not grow when the system would fall below the
 *     reserve (its allocation fails: its own problem, handled or not);
 *   - a watchdog thread looks at the free memory five times a second; below
 *     half the reserve it ends the largest program and logs why. */
#include "loader/loader_impl.h"
#include "core/core.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static u64 g_reserve; /* bytes kept for the system */

/* MemAvailable, in bytes (UINT64_MAX when unknown) */
static u64 mem_available(u64 *total)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return UINT64_MAX;
    char line[128];
    unsigned long long v, avail = UINT64_MAX / 1024, tot = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "MemTotal: %llu kB", &v) == 1) tot = v;
        else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) avail = v;
    }
    fclose(f);
    if (total) *total = tot * 1024;
    return avail == UINT64_MAX / 1024 ? UINT64_MAX : avail * 1024;
}

bool kld_memguard_allows(u64 add)
{
    if (!g_reserve) return true;
    u64 a = mem_available(NULL);
    return a == UINT64_MAX || (a > g_reserve && a - g_reserve >= add);
}

static u64 domain_memory(const kld_domain *d)
{
    return d->heap_cur + (d->stack_next > d->k.mem.stack_area_off ? d->stack_next - d->k.mem.stack_area_off : 0);
}

/* on the scheduler's thread */
static void end_largest(void *arg)
{
    (void)arg;
    kld_domain *big = NULL;
    for (int i = 0; i < (int)kld_window_capacity(); i++) {
        kld_domain *d = kld_domain_at(i);
        if (!d || !d->started || d->finished || d->kill_requested) continue;
        if (!big || domain_memory(d) > domain_memory(big)) big = d;
    }
    if (big && kld_domain_kill(big))
        K_WARN("memory", "the system is almost out of memory: ended '%s' (%llu MB)", big->name,
               (unsigned long long)(domain_memory(big) >> 20));
}

static void *watch(void *arg)
{
    sched_t *s = arg;
    for (;;) {
        struct timespec ts = {0, 200 * 1000 * 1000};
        nanosleep(&ts, NULL);
        u64 a = mem_available(NULL);
        if (a != UINT64_MAX && a < g_reserve / 2) {
            sched_post(s, end_largest, NULL);
            ts.tv_sec = 1; /* give the ended program time to go */
            ts.tv_nsec = 0;
            nanosleep(&ts, NULL);
        }
    }
    return NULL;
}

void kld_memguard_start(sched_t *s)
{
    u64 total = 0;
    if (mem_available(&total) == UINT64_MAX || !total) return;
    g_reserve = total / 16; /* 128 MB of 2 GB, 1 GB of 16 */
    if (g_reserve < (96ull << 20)) g_reserve = 96ull << 20;
    if (g_reserve > (1ull << 30)) g_reserve = 1ull << 30;
    const char *r = getenv("KESTREL_MEM_RESERVE_MB"); /* for tests */
    if (r && atoll(r) > 0) g_reserve = (u64)atoll(r) << 20;
    pthread_t th;
    if (pthread_create(&th, NULL, watch, s) == 0) pthread_detach(th);
    K_INFO("memory", "%llu MB, %llu MB kept for the system", (unsigned long long)(total >> 20), (unsigned long long)(g_reserve >> 20));
}
