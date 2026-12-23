/* Watchdog: a separate OS thread that notices a task running too long
 * without yielding (ADR-0003). Verified code always has fuel checks, so this
 * only fires on runtime bugs or blocking syscalls inside a task.
 *
 * The worker bumps wd_seq and publishes wd_task on every switch (two relaxed
 * stores, see watchdog_note). The watchdog samples every watchdog_ms/4; if
 * wd_seq has not changed for >= watchdog_ms while a task is published, that
 * task is stalled. wd_lock is held while reading the task's name; task_free
 * takes the lock before freeing, so the name cannot vanish under us.
 *
 * Future domain kill: the hook may request preemption, e.g. by setting the
 * domain's fuel to 0 (the next fuel check then yields) or by marking the
 * domain dead; it must not touch the task's stack or the scheduler. */
#include "sched/sched_impl.h"

#include <string.h>
#include <time.h>

void sched_on_watchdog(sched_t *s, sched_watchdog_fn fn, void *ud) {
    pthread_mutex_lock(&s->wd_lock);
    s->wd_fn = fn;
    s->wd_ud = ud;
    pthread_mutex_unlock(&s->wd_lock);
}

static void *watchdog_main(void *arg) {
    sched_t *s = arg;
    u64 period_ns = (u64)s->watchdog_ms * 1000000ull / 4;
    if (period_ns < 1000000ull) period_ns = 1000000ull;
    u64 last_seq = ~0ull, since = 0;
    bool warned = false;

    pthread_mutex_lock(&s->wd_lock);
    while (!s->wd_quit) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        u64 when = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec + period_ns;
        ts.tv_sec = (time_t)(when / 1000000000ull);
        ts.tv_nsec = (long)(when % 1000000000ull);
        pthread_cond_timedwait(&s->wd_cond, &s->wd_lock, &ts);
        if (s->wd_quit) break;

        u64 now = k_now_ns();
        u64 seq = atomic_load_explicit(&s->wd_seq, memory_order_acquire);
        sched_task *t = atomic_load_explicit(&s->wd_task, memory_order_relaxed);
        if (seq != last_seq) {
            last_seq = seq;
            since = now;
            warned = false;
            continue;
        }
        u64 stalled_ms = (now - since) / 1000000ull;
        if (!t || warned || stalled_ms < s->watchdog_ms) continue;
        warned = true;
        /* t cannot be freed while we hold wd_lock (task_free) */
        char name[sizeof t->name];
        memcpy(name, t->name, sizeof name);
        u64 id = t->id;
        sched_watchdog_fn fn = s->wd_fn;
        void *ud = s->wd_ud;
        pthread_mutex_unlock(&s->wd_lock);
        if (fn) fn(s, id, name, stalled_ms, ud);
        else K_WARN("watchdog", "task '%s' (id %llu) has not yielded for %llu ms",
                    name, (unsigned long long)id, (unsigned long long)stalled_ms);
        pthread_mutex_lock(&s->wd_lock);
    }
    pthread_mutex_unlock(&s->wd_lock);
    return NULL;
}

void watchdog_start(sched_t *s) {
    if (!s->watchdog_ms) return;
    s->wd_quit = false;
    if (pthread_create(&s->wd_thread, NULL, watchdog_main, s))
        k_panic("cannot start watchdog thread");
    s->wd_started = true;
}

void watchdog_stop(sched_t *s) {
    if (!s->wd_started) return;
    pthread_mutex_lock(&s->wd_lock);
    s->wd_quit = true;
    pthread_cond_signal(&s->wd_cond);
    pthread_mutex_unlock(&s->wd_lock);
    pthread_join(s->wd_thread, NULL);
    s->wd_started = false;
}
