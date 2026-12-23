/* Wait queues and channels.
 *
 * Blocking protocol (single worker): a blocking operation links a waiter
 * record that lives on the task's own stack into a queue, parks the task, and
 * after resuming unlinks the record if it is still linked (timeout). A waker
 * pops records, skipping stale ones whose task is no longer BLOCKED (already
 * woken by a timeout or another select case), fills in the result and
 * unparks the task. No locks are needed because only one task runs at a time;
 * see docs/spec/scheduler.md for the M:N plan. */
#include "sched/sched_impl.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* ---- wait queues ----------------------------------------------------------- */

typedef struct wq_waiter {
    sched_list link;
    sched_task *task;
    bool fired;
} wq_waiter;

void sched_waitq_init(sched_waitq *wq) { slist_init(&wq->waiters); }
bool sched_waitq_empty(const sched_waitq *wq) { return slist_empty(&wq->waiters); }

int sched_wait(sched_waitq *wq, i64 timeout_ms) {
    if (timeout_ms == 0) return -EAGAIN;
    sched_task *t = sched__require_task("sched_wait");
    wq_waiter w = {.task = t};
    slist_add_tail(&wq->waiters, &w.link);
    int r = task_park(t, sched__deadline_from_ms(timeout_ms));
    if (slist_linked(&w.link)) slist_del(&w.link);
    return w.fired ? 0 : r;
}

bool sched_wake_one(sched_waitq *wq) {
    sched_list *n;
    while ((n = slist_pop(&wq->waiters))) {
        wq_waiter *w = K_CONTAINER_OF(n, wq_waiter, link);
        if (w->task->state != TASK_BLOCKED) continue; /* stale (timed out) */
        w->fired = true;
        task_unpark(w->task, 0);
        return true;
    }
    return false;
}

usize sched_wake_all(sched_waitq *wq) {
    usize n = 0;
    while (sched_wake_one(wq)) n++;
    return n;
}

/* ---- channels --------------------------------------------------------------- */

typedef struct chan_waiter {
    sched_list link;
    sched_task *task;
    void *elem;     /* send: source, recv: destination */
    int case_idx;   /* select case index (0 for plain operations) */
    int status;     /* 0 or -EPIPE, valid when fired */
    bool fired;
} chan_waiter;

struct sched_chan {
    usize elem_size, cap;
    usize head, count;
    u8 *buf;
    bool closed;
    sched_list sendq, recvq;
};

sched_chan *sched_chan_create(usize elem_size, usize capacity) {
    sched_chan *ch = K_NEW(sched_chan);
    ch->elem_size = elem_size;
    ch->cap = capacity;
    if (capacity && elem_size) ch->buf = k_xcalloc(capacity, elem_size);
    slist_init(&ch->sendq);
    slist_init(&ch->recvq);
    return ch;
}

static bool queue_has_valid(const sched_list *q) {
    for (const sched_list *n = q->next; n != q; n = n->next)
        if (K_CONTAINER_OF(n, chan_waiter, link)->task->state == TASK_BLOCKED) return true;
    return false;
}

void sched_chan_destroy(sched_chan *ch) {
    if (!ch) return;
    K_ASSERT(!queue_has_valid(&ch->sendq) && !queue_has_valid(&ch->recvq));
    /* stale records belong to resumed-but-not-yet-running tasks; detach */
    while (slist_pop(&ch->sendq)) {}
    while (slist_pop(&ch->recvq)) {}
    free(ch->buf);
    free(ch);
}

usize sched_chan_len(const sched_chan *ch) { return ch->count; }
usize sched_chan_cap(const sched_chan *ch) { return ch->cap; }
bool sched_chan_closed(const sched_chan *ch) { return ch->closed; }

static inline void copy_elem(const sched_chan *ch, void *dst, const void *src) {
    if (ch->elem_size) memcpy(dst, src, ch->elem_size);
}

static inline void zero_elem(const sched_chan *ch, void *dst) {
    if (ch->elem_size && dst) memset(dst, 0, ch->elem_size);
}

static void ring_push(sched_chan *ch, const void *elem) {
    usize i = (ch->head + ch->count) % ch->cap;
    copy_elem(ch, ch->buf + i * ch->elem_size, elem);
    ch->count++;
}

static void ring_pop(sched_chan *ch, void *out) {
    copy_elem(ch, out, ch->buf + ch->head * ch->elem_size);
    ch->head = (ch->head + 1) % ch->cap;
    ch->count--;
}

static chan_waiter *dequeue_valid(sched_list *q) {
    sched_list *n;
    while ((n = slist_pop(q))) {
        chan_waiter *w = K_CONTAINER_OF(n, chan_waiter, link);
        if (w->task->state == TASK_BLOCKED) return w;
    }
    return NULL;
}

static void fire(chan_waiter *w, int status) {
    w->status = status;
    w->fired = true;
    task_unpark(w->task, w->case_idx);
}

/* Non-blocking parts: 0 done, -EPIPE closed, -EAGAIN must wait. */
static int try_send(sched_chan *ch, const void *elem) {
    if (ch->closed) return -EPIPE;
    chan_waiter *w = dequeue_valid(&ch->recvq);
    if (w) {
        copy_elem(ch, w->elem, elem);
        fire(w, 0);
        return 0;
    }
    if (ch->count < ch->cap) {
        ring_push(ch, elem);
        return 0;
    }
    return -EAGAIN;
}

static int try_recv(sched_chan *ch, void *out) {
    if (ch->count) {
        ring_pop(ch, out);
        chan_waiter *w = dequeue_valid(&ch->sendq); /* refill freed slot */
        if (w) {
            ring_push(ch, w->elem);
            fire(w, 0);
        }
        return 0;
    }
    chan_waiter *w = dequeue_valid(&ch->sendq); /* unbuffered hand-off */
    if (w) {
        copy_elem(ch, out, w->elem);
        fire(w, 0);
        return 0;
    }
    if (ch->closed) {
        zero_elem(ch, out);
        return -EPIPE;
    }
    return -EAGAIN;
}

static int chan_block(sched_chan *ch, bool send, void *elem, i64 timeout_ms) {
    sched_task *t = sched__require_task(send ? "sched_chan_send" : "sched_chan_recv");
    chan_waiter w = {.task = t, .elem = elem};
    slist_add_tail(send ? &ch->sendq : &ch->recvq, &w.link);
    int r = task_park(t, sched__deadline_from_ms(timeout_ms));
    if (slist_linked(&w.link)) slist_del(&w.link);
    return w.fired ? w.status : r;
}

int sched_chan_try_send(sched_chan *ch, const void *elem) { return try_send(ch, elem); }
int sched_chan_try_recv(sched_chan *ch, void *out) { return try_recv(ch, out); }

int sched_chan_send_timeout(sched_chan *ch, const void *elem, i64 timeout_ms) {
    int r = try_send(ch, elem);
    if (r != -EAGAIN || timeout_ms == 0) return r;
    return chan_block(ch, true, (void *)elem, timeout_ms);
}

int sched_chan_recv_timeout(sched_chan *ch, void *out, i64 timeout_ms) {
    int r = try_recv(ch, out);
    if (r != -EAGAIN || timeout_ms == 0) return r;
    return chan_block(ch, false, out, timeout_ms);
}

int sched_chan_send(sched_chan *ch, const void *elem) { return sched_chan_send_timeout(ch, elem, -1); }
int sched_chan_recv(sched_chan *ch, void *out) { return sched_chan_recv_timeout(ch, out, -1); }

void sched_chan_close(sched_chan *ch) {
    if (ch->closed) return;
    ch->closed = true;
    chan_waiter *w;
    while ((w = dequeue_valid(&ch->recvq))) { /* buffer is empty if receivers wait */
        zero_elem(ch, w->elem);
        fire(w, -EPIPE);
    }
    while ((w = dequeue_valid(&ch->sendq))) fire(w, -EPIPE);
}

/* ---- select ------------------------------------------------------------------- */

/* Rotating start index for fairness; per worker thread, value is irrelevant. */
static __thread unsigned sel_rot;

int sched_select(sched_select_case *cases, usize n, i64 timeout_ms) {
    if (n) {
        usize start = sel_rot++ % n;
        for (usize k = 0; k < n; k++) {
            usize i = (start + k) % n;
            sched_select_case *c = &cases[i];
            if (!c->ch) continue;
            int r = c->send ? try_send(c->ch, c->elem) : try_recv(c->ch, c->elem);
            if (r != -EAGAIN) {
                c->status = r;
                return (int)i;
            }
        }
    }
    if (timeout_ms == 0) return -EAGAIN;
    sched_task *t = sched__require_task("sched_select");
    chan_waiter local[8];
    chan_waiter *ws = n <= K_ARRAY_LEN(local) ? local : k_xcalloc(n, sizeof *ws);
    for (usize i = 0; i < n; i++) {
        ws[i] = (chan_waiter){.task = t, .elem = cases[i].elem, .case_idx = (int)i};
        if (cases[i].ch)
            slist_add_tail(cases[i].send ? &cases[i].ch->sendq : &cases[i].ch->recvq, &ws[i].link);
    }
    int r = task_park(t, sched__deadline_from_ms(timeout_ms));
    for (usize i = 0; i < n; i++)
        if (slist_linked(&ws[i].link)) slist_del(&ws[i].link);
    if (r >= 0) {
        K_ASSERT((usize)r < n && ws[r].fired);
        cases[r].status = ws[r].status;
    }
    if (ws != local) free(ws);
    return r;
}

/* ---- offload: runtime work on a helper thread -------------------------- */
typedef struct {
    sched_t *s;
    void (*fn)(void *);
    void *arg;
    sched_waitq wq;
    bool done;              /* both set on the worker thread only */
    bool abandoned;         /* the waiter left (killed): offload_done frees */
} offload_job;

static void offload_done(void *p) /* on the worker, via sched_post */
{
    offload_job *j = p;
    if (j->abandoned) { free(j); return; }
    j->done = true;
    sched_wake_all(&j->wq);
}

static void *offload_thread(void *p)
{
    offload_job *j = p;
    j->fn(j->arg);
    sched_post(j->s, offload_done, j);
    return NULL;
}

void sched_offload(void (*fn)(void *arg), void *arg)
{
    sched_t *s = sched_current_sched();
    if (!s || !sched_current()) { fn(arg); return; }
    offload_job *j = calloc(1, sizeof *j);
    pthread_t th;
    if (!j) { fn(arg); return; }
    *j = (offload_job){.s = s, .fn = fn, .arg = arg};
    sched_waitq_init(&j->wq);
    if (pthread_create(&th, NULL, offload_thread, j)) { free(j); fn(arg); return; }
    while (!j->done && !sched_killed()) sched_wait(&j->wq, -1);
    if (!j->done) { /* killed: waits return at once now; fn's data must outlive it */
        pthread_join(th, NULL);
        j->abandoned = true; /* its posted end is still to come */
        return;
    }
    pthread_join(th, NULL);
    free(j);
}
