/* Streams: what a domain's file handles point at (KST-97; ADR-0010 streams,
 * ADR-0006 handle model). A stream is either a host descriptor (a file, the
 * terminal) or one end of a pipe. Handles 0..2 of every domain are its stdin,
 * stdout and stderr, handed to it by whoever started it (the shell); handles
 * 3.. come from kestrel.fs.open. The shell (runtime/shell) creates pipes and
 * redirected files and attaches them with kld_domain_set_stdio before the
 * start; the domain can only ever read or write what it was given.
 *
 * Everything here runs on the scheduler's worker thread: reads and writes of a
 * stream may block the calling task (never the worker: a terminal or pipe read
 * waits in epoll / on a wait queue while other tasks run). */
#include "loader/loader_impl.h"

#include "core/core.h"
#include "sched/sched.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* every change of a pipe also wakes poll_oneoff's waiters (GLib's wakeup
 * pipe in each of WebKit's threads), who then look at their own pipes */
static sched_waitq g_pipe_activity;
static bool g_pipe_activity_init;

sched_waitq *kld_pipe_activity(void)
{
    if (!g_pipe_activity_init) { sched_waitq_init(&g_pipe_activity); g_pipe_activity_init = true; }
    return &g_pipe_activity;
}

static void pipe_wake(sched_waitq *q)
{
    sched_wake_all(q);
    sched_wake_all(kld_pipe_activity());
}

#define PIPE_CAP (64u * 1024u)


static kld_stream *stream_new(void)
{
    kld_stream *st = K_NEW(kld_stream);
    st->refs = 1;
    return st;
}

kld_stream *kld_stream_fd_new(int fd)
{
    kld_stream *st = stream_new();
    st->kind = KLD_ST_FD;
    st->fd = fd;
    st->pollable = true;
    st->owned = true; /* the last reference closes the file (KST-189: it never did) */
    return st;
}

void kld_pipe_set_terminal(kld_pipe *p) { p->terminal = true; }

bool kld_stream_is_terminal(const kld_stream *st)
{
    if (!st) return false;
    return st->kind == KLD_ST_PIPE ? st->pipe->terminal : isatty(st->fd) == 1;
}

kld_stream *kld_stream_socket_new(int fd)
{
    kld_stream *st = kld_stream_fd_new(fd);
    st->socket = true;
    return st;
}

kld_pipe *kld_pipe_create(void)
{
    kld_pipe *p = K_NEW(kld_pipe);
    p->buf = k_xmalloc(PIPE_CAP);
    p->cap = PIPE_CAP;
    p->refs = 1; /* the creator's reference (kld_pipe_unref) */
    sched_waitq_init(&p->readq);
    sched_waitq_init(&p->writq);
    return p;
}

static void pipe_maybe_free(kld_pipe *p)
{
    if (p->refs == 0 && p->nreaders + p->nwriters == 0) { free(p->buf); free(p); }
}

void kld_pipe_unref(kld_pipe *p)
{
    if (!--p->refs) pipe_maybe_free(p);
}

kld_stream *kld_stream_pipe_end(kld_pipe *p, bool writer)
{
    kld_stream *st = stream_new();
    st->kind = KLD_ST_PIPE;
    st->pipe = p;
    st->writer = writer;
    if (writer) p->nwriters++;
    else p->nreaders++;
    return st;
}

void kld_stream_ref(kld_stream *st)
{
    st->refs++;
}

void kld_stream_unref(kld_stream *st)
{
    if (!st || --st->refs) return;
    if (st->kind == KLD_ST_PIPE) {
        kld_pipe *p = st->pipe;
        if (st->writer) {
            if (--p->nwriters == 0) pipe_wake(&p->readq); /* readers see end of file */
        } else {
            if (--p->nreaders == 0) pipe_wake(&p->writq); /* writers fail with -EPIPE */
        }
        pipe_maybe_free(p);
    } else if (st->owned && st->fd >= 0) {
        close(st->fd);
    }
    free(st);
}

static usize pipe_copy_out(kld_pipe *p, void *buf, usize len)
{
    uint8_t *dst = buf;
    usize n = K_MIN(len, p->len);
    for (usize i = 0; i < n; i++) dst[i] = p->buf[(p->head + i) % p->cap];
    p->head = (p->head + n) % p->cap;
    p->len -= n;
    return n;
}

/* Reads up to `len` bytes: the count (0 = end of file), -EAGAIN when nothing
 * is ready and `block` is false, -EPIPE... (never for reads) or -errno. */
/* ---- file I/O that may take long (KST-107) ------------------------------
 * A big read or write, and fsync, can take many milliseconds on a USB stick.
 * They run on a helper thread (sched_offload): the program waits, the other
 * programs and the desktop go on. Small transfers stay inline (a thread start
 * costs more than a cached read). */
#define KLD_IO_OFFLOAD (256u * 1024u)

typedef struct { int fd, op, err; void *buf; usize len; int64_t off; ssize_t r; } file_job;

static void file_job_run(void *p)
{
    file_job *j = p;
    switch (j->op) {
    case 0: j->r = j->off >= 0 ? pread(j->fd, j->buf, j->len, (off_t)j->off) : read(j->fd, j->buf, j->len); break;
    case 1: j->r = j->off >= 0 ? pwrite(j->fd, j->buf, j->len, (off_t)j->off) : write(j->fd, j->buf, j->len); break;
    default: j->r = j->op == 2 ? fsync(j->fd) : fdatasync(j->fd); break;
    }
    j->err = j->r < 0 ? errno : 0;
}

/* read (op 0) or write (op 1) at `off` (or the file position when off < 0),
 * fsync (op 2), fdatasync (op 3); returns the count or -1 with errno set */
int64_t kld_file_io(int fd, int op, void *buf, usize len, int64_t off)
{
    file_job j = { .fd = fd, .op = op, .buf = buf, .len = len, .off = off };
    if (op >= 2 || len >= KLD_IO_OFFLOAD) sched_offload(file_job_run, &j);
    else file_job_run(&j);
    errno = j.err;
    return j.r;
}

int64_t kld_stream_read(kld_stream *st, void *buf, usize len, bool block)
{
    if (st->kind == KLD_ST_PIPE) {
        kld_pipe *p = st->pipe;
        if (st->writer) return -EBADF;
        while (p->len == 0) {
            if (p->eofs) { p->eofs--; return 0; } /* Ctrl+D: this read sees the end of input */
            if (p->nwriters == 0) return 0;
            if (!block) return -EAGAIN;
            if (sched_wait(&p->readq, -1) == -EFAULT) return -EFAULT; /* killed */
        }
        int64_t n = (int64_t)pipe_copy_out(p, buf, len);
        pipe_wake(&p->writq);
        return n;
    }
    if (st->pollable) {
        int rc = sched_wait_fd(st->fd, EPOLLIN, block ? -1 : 0);
        if (rc == -EPERM) st->pollable = false; /* regular file: always ready */
        else if (rc == -ETIMEDOUT) return -EAGAIN; /* not blocking, nothing there */
        else if (rc < 0) return rc;
    }
    ssize_t n = kld_file_io(st->fd, 0, buf, len, -1);
    return n < 0 ? (errno == EAGAIN || errno == EWOULDBLOCK ? -EAGAIN : -errno) : (int64_t)n;
}

/* Writes `len` bytes completely (blocking until a reader made room) and
 * returns the count, or -errno (-EPIPE when no reader is left). */
int64_t kld_stream_write(kld_stream *st, const void *buf, usize len)
{
    if (st->kind == KLD_ST_PIPE) {
        kld_pipe *p = st->pipe;
        if (!st->writer) return -EBADF;
        if (len == 0 && p->terminal) { /* an end-of-input mark (the terminal's Ctrl+D) */
            p->eofs++;
            pipe_wake(&p->readq);
            return 0;
        }
        const uint8_t *src = buf;
        usize done = 0;
        while (done < len) {
            while (p->len == p->cap) {
                if (p->nreaders == 0) return done ? (int64_t)done : -EPIPE;
                if (sched_wait(&p->writq, -1) == -EFAULT) return -EFAULT; /* killed */
                if (p->nreaders == 0) return done ? (int64_t)done : -EPIPE;
            }
            usize n = K_MIN(len - done, p->cap - p->len);
            for (usize i = 0; i < n; i++) p->buf[(p->head + p->len + i) % p->cap] = src[done + i];
            p->len += n;
            done += n;
            if (n) pipe_wake(&p->readq);
        }
        return (int64_t)done;
    }
    const uint8_t *src = buf;
    usize done = 0;
    while (done < len) {
        ssize_t n = st->socket ? send(st->fd, src + done, len - done, MSG_NOSIGNAL) : kld_file_io(st->fd, 1, (void *)(src + done), len - done, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && st->pollable) { /* a socket: wait for room */
                int rc = sched_wait_fd(st->fd, EPOLLOUT, -1);
                if (rc < 0) return done ? (int64_t)done : rc;
                continue;
            }
            return done ? (int64_t)done : -errno;
        }
        done += (usize)n;
    }
    return (int64_t)done;
}

/* Pending bytes of a pipe's read end (0 for descriptors): lets a console
 * window drain a program's output without blocking. */
int kld_stream_fd(const kld_stream *st)
{
    return st->kind == KLD_ST_FD ? st->fd : -1;
}

usize kld_stream_pending(const kld_stream *st)
{
    return st->kind == KLD_ST_PIPE && !st->writer ? st->pipe->len : 0;
}
