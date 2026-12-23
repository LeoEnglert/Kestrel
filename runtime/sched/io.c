/* fd readiness through epoll, idle blocking and cross-thread wakeups (eventfd).
 *
 * Every fd that some task waits on is registered (level-triggered) with the
 * union of the waiters' events; when the last waiter leaves, the fd is removed
 * from the epoll set again, so closing an fd after waiting is always safe. */
#include "sched/sched_impl.h"

#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#define WAKE_TOKEN UINT64_MAX
#define MAX_EVENTS 64
#define WAITABLE (EPOLLIN | EPOLLOUT | EPOLLPRI | EPOLLRDHUP)

typedef struct fd_waiter {
    sched_list link;
    sched_task *task;
    u32 events;
    u32 revents;
    bool fired;
} fd_waiter;

/* Set once if the kernel lacks epoll_pwait2 (Linux < 5.11); benign race. */
static atomic_int g_no_pwait2;

void io_init(sched_t *s) {
    s->epfd = epoll_create1(EPOLL_CLOEXEC);
    if (s->epfd < 0) k_panic("epoll_create1: %s", strerror(errno));
    s->evfd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (s->evfd < 0) k_panic("eventfd: %s", strerror(errno));
    struct epoll_event ev = {.events = EPOLLIN, .data.u64 = WAKE_TOKEN};
    if (epoll_ctl(s->epfd, EPOLL_CTL_ADD, s->evfd, &ev))
        k_panic("epoll_ctl(eventfd): %s", strerror(errno));
}

void io_destroy(sched_t *s) {
    /* waiters live on (already freed) task stacks: do not walk them */
    for (usize i = 0; i < s->fds_cap; i++) free(s->fds[i]);
    free(s->fds);
    close(s->evfd);
    close(s->epfd);
}

void sched_wake(sched_t *s) {
    if (!atomic_load(&s->idle)) return; /* seq_cst: pairs with sched_run */
    u64 one = 1;
    ssize_t r = write(s->evfd, &one, sizeof one);
    (void)r; /* EAGAIN: counter saturated, worker will wake anyway */
}

static int fd_update(sched_t *s, int fd, sched_fd_entry *e) {
    u32 mask = 0;
    for (sched_list *n = e->waiters.next; n != &e->waiters; n = n->next)
        mask |= K_CONTAINER_OF(n, fd_waiter, link)->events;
    if (!mask) {
        if (e->registered) epoll_ctl(s->epfd, EPOLL_CTL_DEL, fd, NULL);
        e->registered = false;
        e->mask = 0;
        return 0;
    }
    if (e->registered && mask == e->mask) return 0;
    struct epoll_event ev = {.events = mask, .data.u64 = (u64)fd};
    if (epoll_ctl(s->epfd, e->registered ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, fd, &ev)) return -errno;
    e->registered = true;
    e->mask = mask;
    return 0;
}

static sched_fd_entry *fd_entry(sched_t *s, int fd) {
    if ((usize)fd >= s->fds_cap) {
        usize cap = K_MAX(s->fds_cap * 2, K_MAX((usize)fd + 1, (usize)64));
        s->fds = k_xrealloc(s->fds, cap * sizeof *s->fds);
        memset(s->fds + s->fds_cap, 0, (cap - s->fds_cap) * sizeof *s->fds);
        s->fds_cap = cap;
    }
    if (!s->fds[fd]) {
        sched_fd_entry *e = K_NEW(sched_fd_entry);
        slist_init(&e->waiters);
        s->fds[fd] = e;
    }
    return s->fds[fd];
}

int sched_wait_fd(int fd, u32 events, i64 timeout_ms) {
    sched_task *t = sched__require_task("sched_wait_fd");
    sched_t *s = t->sched;
    if (fd < 0) return -EBADF;
    events &= WAITABLE;
    if (timeout_ms == 0) { /* poll(2) bits equal the EPOLL* bits on Linux */
        struct pollfd p = {.fd = fd, .events = (short)events};
        int r = poll(&p, 1, 0);
        if (r < 0) return -errno;
        if (p.revents & POLLNVAL) return -EBADF;
        return r ? (int)(u16)p.revents : -EAGAIN;
    }
    sched_fd_entry *e = fd_entry(s, fd);
    fd_waiter w = {.task = t, .events = events};
    slist_add_tail(&e->waiters, &w.link);
    int r = fd_update(s, fd, e);
    if (r) {
        slist_del(&w.link);
        fd_update(s, fd, e);
        return r;
    }
    s->fd_waiters++;
    r = task_park(t, sched__deadline_from_ms(timeout_ms));
    s->fd_waiters--;
    if (slist_linked(&w.link)) {
        slist_del(&w.link);
        fd_update(s, fd, e);
    }
    return w.fired ? (int)w.revents : r;
}

static void fd_event(sched_t *s, int fd, u32 revents) {
    if ((usize)fd >= s->fds_cap || !s->fds[fd]) return;
    sched_fd_entry *e = s->fds[fd];
    for (sched_list *n = e->waiters.next, *next; n != &e->waiters; n = next) {
        next = n->next;
        fd_waiter *w = K_CONTAINER_OF(n, fd_waiter, link);
        u32 want = w->events | EPOLLERR | EPOLLHUP;
        if (!(revents & want)) continue;
        w->revents = revents & want;
        w->fired = true;
        slist_del(&w->link);
        task_unpark(w->task, 0);
    }
    fd_update(s, fd, e);
}

void io_poll(sched_t *s, u64 timeout_ns) {
    struct epoll_event evs[MAX_EVENTS];
    int n;
    s->st.polls++;
    if (timeout_ns) s->st.idle_waits++;
    if (timeout_ns == UINT64_MAX) {
        n = epoll_wait(s->epfd, evs, MAX_EVENTS, -1);
    } else if (!atomic_load_explicit(&g_no_pwait2, memory_order_relaxed)) {
        struct timespec ts = {.tv_sec = (time_t)(timeout_ns / 1000000000ull),
                              .tv_nsec = (long)(timeout_ns % 1000000000ull)};
        n = epoll_pwait2(s->epfd, evs, MAX_EVENTS, &ts, NULL);
        if (n < 0 && errno == ENOSYS) {
            atomic_store(&g_no_pwait2, 1);
            return; /* loop retries with epoll_wait */
        }
    } else {
        u64 ms = (timeout_ns + 999999ull) / 1000000ull;
        n = epoll_wait(s->epfd, evs, MAX_EVENTS, (int)K_MIN(ms, (u64)INT32_MAX));
    }
    s->last_poll_ns = k_now_ns();
    if (n < 0) {
        if (errno == EINTR) return;
        k_panic("epoll_wait: %s", strerror(errno));
    }
    for (int i = 0; i < n; i++) {
        if (evs[i].data.u64 == WAKE_TOKEN) {
            u64 v;
            ssize_t r = read(s->evfd, &v, sizeof v);
            (void)r;
            continue;
        }
        fd_event(s, (int)evs[i].data.u64, evs[i].events);
    }
}
