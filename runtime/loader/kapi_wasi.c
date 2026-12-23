/* WASI preview 1 (wasi_snapshot_preview1) on Kestrel's runtime API (KST-27).
 *
 * Programs built with the standard wasi-libc (clang --target=wasm32-wasi)
 * run as verified Kestrel programs: the isolator turns them into .kxe like
 * any other, and these imports map WASI onto what the program may do:
 *
 *   - WASI file descriptors are a per-program table: 0..2 are the program's
 *     stdio handles, 3 is the pre-opened root "/", then opened files
 *     (Kestrel handles) and opened folders (a Kestrel path). The working
 *     folder reaches the program as $PWD (the SDK's startup code chdirs).
 *   - Every path is a Kestrel path checked against the program's grants
 *     (kld_fs_open & co.), exactly like kestrel.fs: WASI adds no rights.
 *   - A terminal (window or host tty) is a "character device" without seek,
 *     so wasi-libc treats it as a tty (line-buffered, interactive); a pipe
 *     has no file type and no seek (fully buffered, like on POSIX).
 *   - TCP sockets: kestrel.sock.* (permission "net") below, used by the
 *     SDK's socket(), connect(), getaddrinfo() (sdk/wasi/kestrel_net.c).
 */
#include "loader/loader_impl.h"

#include "core/core.h"
#include "core/paths.h"
#include "net/net.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- WASI constants ----------------------------------------------------------- */
enum {
    W_SUCCESS = 0, W_2BIG = 1, W_ACCES = 2, W_AGAIN = 6, W_BADF = 8, W_EXIST = 20, W_FAULT = 21, W_INVAL = 28,
    W_IO = 29, W_ISDIR = 31, W_LOOP = 32, W_MFILE = 33, W_NAMETOOLONG = 37, W_NOENT = 44, W_NOMEM = 48,
    W_NOSPC = 51, W_NOSYS = 52, W_NOTDIR = 54, W_NOTEMPTY = 55, W_NOTSUP = 58, W_PERM = 63, W_PIPE = 64,
    W_ROFS = 69, W_SPIPE = 70, W_XDEV = 75, W_NOTCAPABLE = 76,
    W_ADDRINUSE = 3, W_ADDRNOTAVAIL = 4, W_AFNOSUPPORT = 5, W_ALREADY = 7, W_CONNABORTED = 13,
    W_CONNREFUSED = 14, W_CONNRESET = 15, W_HOSTUNREACH = 23, W_INPROGRESS = 26, W_INTR = 27,
    W_ISCONN = 30, W_NETDOWN = 38, W_NETUNREACH = 40, W_NOTCONN = 53, W_NOTSOCK = 57,
    W_PROTONOSUPPORT = 66, W_TIMEDOUT = 73,
};
enum { FT_UNKNOWN = 0, FT_CHAR = 2, FT_DIR = 3, FT_FILE = 4, FT_SOCK_STREAM = 6 };
enum { O_W_CREAT = 1, O_W_DIRECTORY = 2, O_W_EXCL = 4, O_W_TRUNC = 8 };
enum { FDF_APPEND = 1, FDF_NONBLOCK = 4 };
#define R_FD_READ  (1ull << 1)
#define R_FD_SEEK  (1ull << 2)
#define R_FD_TELL  (1ull << 5)
#define R_FD_WRITE (1ull << 6)
#define R_ALL      0x1fffffffull

static int64_t werr(int64_t neg)
{
    switch (-neg) {
    case 0: return W_SUCCESS;
    case E2BIG: return W_2BIG;
    case EACCES: return W_ACCES;
    case EAGAIN: return W_AGAIN;
    case EBADF: return W_BADF;
    case EEXIST: return W_EXIST;
    case EFAULT: return W_FAULT;
    case EINVAL: return W_INVAL;
    case EISDIR: return W_ISDIR;
    case ELOOP: return W_LOOP;
    case EMFILE: return W_MFILE;
    case ENAMETOOLONG: return W_NAMETOOLONG;
    case ENOENT: return W_NOENT;
    case ENOMEM: return W_NOMEM;
    case ENOSPC: return W_NOSPC;
    case ENOSYS: return W_NOSYS;
    case ENOTDIR: return W_NOTDIR;
    case ENOTEMPTY: return W_NOTEMPTY;
    case EOPNOTSUPP: return W_NOTSUP;
    case EPERM: return W_PERM;
    case EPIPE: return W_PIPE;
    case EROFS: return W_ROFS;
    case ESPIPE: return W_SPIPE;
    case EXDEV: return W_XDEV;
    case EADDRINUSE: return W_ADDRINUSE;
    case EADDRNOTAVAIL: return W_ADDRNOTAVAIL;
    case EAFNOSUPPORT: return W_AFNOSUPPORT;
    case EALREADY: return W_ALREADY;
    case ECONNABORTED: return W_CONNABORTED;
    case ECONNREFUSED: return W_CONNREFUSED;
    case ECONNRESET: return W_CONNRESET;
    case EHOSTUNREACH: return W_HOSTUNREACH;
    case EINPROGRESS: return W_INPROGRESS;
    case EINTR: return W_INTR;
    case EISCONN: return W_ISCONN;
    case ENETDOWN: return W_NETDOWN;
    case ENETUNREACH: return W_NETUNREACH;
    case ENOTCONN: return W_NOTCONN;
    case ENOTSOCK: return W_NOTSOCK;
    case EPROTONOSUPPORT: return W_PROTONOSUPPORT;
    case ETIMEDOUT: return W_TIMEDOUT;
    default: return W_IO;
    }
}

/* ---- the descriptor table ------------------------------------------------------ */
#define WASI_FDS 1024 /* as Linux; a browser's network process keeps many sockets and pipes */
typedef struct {
    enum { WF_FREE = 0, WF_STREAM, WF_DIR } kind;
    int handle;          /* WF_STREAM: Kestrel handle */
    char *path;          /* WF_DIR: absolute Kestrel path */
    const char *preopen; /* WF_DIR pre-opened: its WASI name */
    uint16_t fdflags;
    bool sock;           /* WF_STREAM: a TCP socket (kestrel.sock) */
} wfd;

struct kld_wasi {
    wfd fd[WASI_FDS];
};

static struct kld_wasi *table(kld_domain *d)
{
    if (d->wasi) return d->wasi;
    struct kld_wasi *w = K_NEW(struct kld_wasi);
    for (int i = 0; i < 3; i++) w->fd[i] = (wfd){ .kind = WF_STREAM, .handle = i };
    /* one pre-opened folder, the root: the grants decide what is reachable
     * beneath it. wasi-libc starts in "/" and resolves relative paths against
     * its own working folder: the SDK's startup code (sdk/wasi/kestrel_crt.c)
     * changes it to $PWD before main. */
    w->fd[3] = (wfd){ .kind = WF_DIR, .path = k_xstrdup("/"), .preopen = "/" };
    d->wasi = w;
    return w;
}

void kld_wasi_free(kld_domain *d)
{
    if (!d->wasi) return;
    for (int i = 0; i < WASI_FDS; i++) free(d->wasi->fd[i].path);
    free(d->wasi);
    d->wasi = NULL;
}

/* fork: the same descriptors (the Kestrel handles were copied as they are) */
void kld_wasi_clone(kld_domain *to, kld_domain *from)
{
    if (!from->wasi) return;
    struct kld_wasi *w = K_NEW(struct kld_wasi);
    *w = *from->wasi;
    for (int i = 0; i < WASI_FDS; i++)
        if (w->fd[i].path) w->fd[i].path = k_xstrdup(w->fd[i].path);
    to->wasi = w;
}

/* spawn with descriptors (kestrel.proc.spawn_fds): the child gets the
 * parent's descriptor FD as its own TO_FD, the same open file (WebKit names
 * the socket to its helper programs by number). 0: done; -EBADF: the parent
 * has no such stream; -EINVAL: TO_FD 0..3 (standard streams, root) or too large. */
int kld_wasi_give(kld_domain *from, int fd, kld_domain *to, int to_fd)
{
    if (fd < 0 || fd >= WASI_FDS || to_fd <= 3 || to_fd >= WASI_FDS) return -EINVAL;
    wfd *f = &table(from)->fd[fd];
    if (f->kind != WF_STREAM) return -EBADF;
    kld_stream *st = kld_file_stream(from, f->handle);
    if (!st) return -EBADF;
    kld_stream_ref(st);
    int h = kld_file_add(to, st);
    if (h < 0) return h;
    wfd *t = &table(to)->fd[to_fd];
    free(t->path);
    *t = (wfd){ .kind = WF_STREAM, .handle = h, .sock = f->sock, .fdflags = f->fdflags };
    return 0;
}

static wfd *get_fd(kld_domain *d, uint64_t fd)
{
    struct kld_wasi *w = table(d);
    if (fd >= WASI_FDS || w->fd[fd].kind == WF_FREE) return NULL;
    return &w->fd[fd];
}

static int new_fd(kld_domain *d)
{
    struct kld_wasi *w = table(d);
    for (int i = 4; i < WASI_FDS; i++)
        if (w->fd[i].kind == WF_FREE) return i;
    K_WARN("loader", "'%s' has %d files open (the most a program may)", d->name, WASI_FDS - 4);
    return -EMFILE;
}

static kld_stream *stream_of(kld_domain *d, wfd *f) { return f->kind == WF_STREAM ? kld_file_stream(d, f->handle) : NULL; }
static int host_fd(kld_domain *d, wfd *f)
{
    kld_stream *st = stream_of(d, f);
    return st && st->kind == KLD_ST_FD ? st->fd : -1;
}

/* ---- memory helpers ------------------------------------------------------------- */
static void *mem(kld_domain *d, uint64_t off, usize len) { return kld_mem_ptr(d, (uint32_t)off, len); }

static int put32(kld_domain *d, uint64_t off, uint32_t v)
{
    void *p = mem(d, off, 4);
    if (!p) return -EFAULT;
    memcpy(p, &v, 4);
    return 0;
}

static int put64(kld_domain *d, uint64_t off, uint64_t v)
{
    void *p = mem(d, off, 8);
    if (!p) return -EFAULT;
    memcpy(p, &v, 8);
    return 0;
}

/* A path argument (ptr, len) joined to the folder of `dirfd`: an absolute,
 * normalized Kestrel path. */
static int wpath(kld_domain *d, uint64_t dirfd, uint64_t ptr, uint64_t len, char *out, usize n)
{
    wfd *dir = get_fd(d, dirfd);
    if (!dir) return -EBADF;
    if (dir->kind != WF_DIR) return -ENOTDIR;
    if (len >= PATH_MAX) return -ENAMETOOLONG;
    const char *p = mem(d, ptr, (usize)len);
    if (!p) return -EFAULT;
    char rel[PATH_MAX];
    memcpy(rel, p, (usize)len);
    rel[len] = 0;
    if (memchr(rel, 0, (usize)len)) return -EINVAL;
    if (!k_path_normalize(dir->path, rel, out, n)) return -ENAMETOOLONG;
    return 0;
}

/* ---- program ------------------------------------------------------------------- */
static int64_t w_args_sizes_get(kld_domain *d, const uint64_t *a)
{
    uint64_t size = 0;
    for (int i = 0; i < d->argc; i++) size += strlen(d->argv[i]) + 1;
    if (put32(d, a[0], (uint32_t)d->argc) || put32(d, a[1], (uint32_t)size)) return W_FAULT;
    return 0;
}

static int64_t w_args_get(kld_domain *d, const uint64_t *a)
{
    uint32_t at = (uint32_t)a[1];
    for (int i = 0; i < d->argc; i++) {
        usize l = strlen(d->argv[i]) + 1;
        char *dst = mem(d, at, l);
        if (!dst || put32(d, a[0] + 4u * (uint32_t)i, at)) return W_FAULT;
        memcpy(dst, d->argv[i], l);
        at += (uint32_t)l;
    }
    return 0;
}

/* The environment: HOME and USER (the user's folder and name), PWD (the
 * program's working folder), TERM, PATH; for developers, the host's KESTREL_ENV
 * ("A=1;B=2", set outside Kestrel) adds variables to every program's. */
#define WASI_NENV 12 /* on the task stack: keep it small */
static int env_list(kld_domain *d, char out[WASI_NENV][PATH_MAX + 8])
{
    char home[PATH_MAX];
    if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
    const char *slash = strrchr(home, '/');
    snprintf(out[0], PATH_MAX + 8, "HOME=%s", home);
    snprintf(out[1], PATH_MAX + 8, "USER=%s", slash && slash[1] ? slash + 1 : "user");
    snprintf(out[2], PATH_MAX + 8, "TERM=dumb");
    snprintf(out[3], PATH_MAX + 8, "PWD=%s", d->cwd ? d->cwd : "/");
    snprintf(out[4], PATH_MAX + 8, "PATH=%s", "/system/programs"); /* KST-203: shells and make find programs */
    int n = 5;
    for (const char *e = getenv("KESTREL_ENV"); e && *e && n < WASI_NENV;) {
        size_t l = strcspn(e, ";");
        if (l && memchr(e, '=', l)) snprintf(out[n++], PATH_MAX + 8, "%.*s", (int)(l < PATH_MAX ? l : PATH_MAX), e);
        e += l + (e[l] == ';');
    }
    return n;
}

static int64_t w_environ_sizes_get(kld_domain *d, const uint64_t *a)
{
    char env[WASI_NENV][PATH_MAX + 8];
    int n = env_list(d, env);
    uint32_t size = 0;
    for (int i = 0; i < n; i++) size += (uint32_t)strlen(env[i]) + 1;
    if (put32(d, a[0], (uint32_t)n) || put32(d, a[1], size)) return W_FAULT;
    return 0;
}

static int64_t w_environ_get(kld_domain *d, const uint64_t *a)
{
    char env[WASI_NENV][PATH_MAX + 8];
    int n = env_list(d, env);
    uint32_t at = (uint32_t)a[1];
    for (int i = 0; i < n; i++) {
        usize l = strlen(env[i]) + 1;
        char *dst = mem(d, at, l);
        if (!dst || put32(d, a[0] + 4u * (uint32_t)i, at)) return W_FAULT;
        memcpy(dst, env[i], l);
        at += (uint32_t)l;
    }
    return 0;
}

static int64_t w_proc_exit(kld_domain *d, const uint64_t *a)
{
    d->state = KLD_EXITED;
    d->exit_code = (int)(int32_t)a[0];
    if (kld_thread_count(d) || !kld_thread_is_main(d)) sched_domain_kill(d->sd); /* exit ends every thread */
    sched_exit();
}

static int64_t w_proc_raise(kld_domain *d, const uint64_t *a) { (void)d; (void)a; return W_NOSYS; }
static int64_t w_sched_yield(kld_domain *d, const uint64_t *a) { (void)d; (void)a; k_yield(); return 0; }

static int64_t w_random_get(kld_domain *d, const uint64_t *a)
{
    uint8_t *p = mem(d, a[0], (usize)a[1]);
    if (!p) return W_FAULT;
    for (usize done = 0; done < a[1];) {
        ssize_t n = getrandom(p + done, (usize)a[1] - done, 0);
        if (n < 0) { if (errno == EINTR) continue; return W_IO; }
        done += (usize)n;
    }
    return 0;
}

/* ---- clocks --------------------------------------------------------------------- */
static uint64_t now_ns(uint32_t id)
{
    struct timespec ts;
    clock_gettime(id == 0 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int64_t w_clock_res_get(kld_domain *d, const uint64_t *a)
{
    if (a[0] > 3) return W_INVAL;
    return put64(d, a[1], 1000) ? W_FAULT : 0;
}

static int64_t w_clock_time_get(kld_domain *d, const uint64_t *a)
{
    if (a[0] > 3) return W_INVAL;
    return put64(d, a[2], now_ns((uint32_t)a[0])) ? W_FAULT : 0;
}

/* poll_oneoff: clock subscriptions sleep (the task, not the system); file
 * subscriptions are reported ready (reads then block in fd_read). */
/* poll_oneoff: clocks, and descriptors ready to read or write. Pipes and
 * terminals are checked directly, host descriptors (files, sockets) with
 * poll(2); while nothing is ready the task waits on an epoll set of the host
 * descriptors (the scheduler's fd wait), re-checking pipes every 10 ms. */
typedef struct {
    bool ready;
    uint16_t err, flags; /* flags: 1 = hang-up */
    uint64_t nbytes;
    int hfd;             /* host descriptor to wait on, -1 */
} poll_state;

static void poll_fd(kld_domain *d, uint32_t fd, bool wr, poll_state *ps)
{
    *ps = (poll_state){ .hfd = -1 };
    wfd *f = get_fd(d, fd);
    if (!f) { ps->ready = true; ps->err = W_BADF; return; }
    kld_stream *st = stream_of(d, f);
    if (!st) { ps->ready = true; return; } /* a folder */
    if (st->kind == KLD_ST_PIPE) {
        kld_pipe *p = st->pipe;
        if (st->writer != wr) { ps->ready = true; ps->err = W_BADF; return; }
        if (wr) {
            ps->ready = p->len < p->cap || !p->nreaders;
            ps->nbytes = p->cap - p->len;
            ps->flags = p->nreaders ? 0 : 1;
        } else {
            ps->ready = p->len > 0 || p->eofs || !p->nwriters;
            ps->nbytes = p->len;
            ps->flags = p->nwriters ? 0 : 1;
        }
        return;
    }
    struct pollfd pf = { .fd = st->fd, .events = wr ? POLLOUT : POLLIN };
    if (poll(&pf, 1, 0) <= 0) { ps->hfd = st->fd; return; }
    ps->ready = true;
    if (pf.revents & POLLHUP) ps->flags = 1;
    int n = 0;
    ps->nbytes = wr ? 4096 : (!ioctl(st->fd, FIONREAD, &n) && n > 0 ? (uint64_t)n : 0);
}

static int64_t w_poll_oneoff(kld_domain *d, const uint64_t *a)
{
    uint32_t n = (uint32_t)a[2];
    if (!n) return W_INVAL;
    if (n > 4096) return W_2BIG;
    const uint8_t *in = mem(d, a[0], (usize)n * 48);
    uint8_t *out = mem(d, a[1], (usize)n * 32);
    if (!in || !out) return W_FAULT;
    /* the earliest clock, as a monotonic deadline */
    uint64_t start = now_ns(1), deadline = UINT64_MAX;
    bool any_fd = false;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *s = in + 48 * i;
        if (s[8] != 0) { any_fd = true; continue; }
        uint32_t id;
        uint64_t timeout;
        uint16_t flags;
        memcpy(&id, s + 16, 4);
        memcpy(&timeout, s + 24, 8);
        memcpy(&flags, s + 40, 2);
        uint64_t rel = timeout;
        if (flags & 1) { uint64_t now = now_ns(id); rel = timeout > now ? timeout - now : 0; }
        if (start + rel < deadline) deadline = start + rel;
    }
    if (!any_fd && deadline == UINT64_MAX) return W_INVAL;
    poll_state *ps = k_xcalloc(n, sizeof *ps);
    int64_t result = 0;
    for (;;) {
        uint32_t ready = 0;
        bool pipes = false;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *s = in + 48 * i;
            if (s[8] == 0) continue;
            uint32_t fd;
            memcpy(&fd, s + 16, 4);
            poll_fd(d, fd, s[8] == 2, &ps[i]);
            if (ps[i].ready) ready++;
            else if (ps[i].hfd < 0) pipes = true;
        }
        uint64_t now = now_ns(1);
        bool expired = now >= deadline;
        if (ready || expired) {
            uint32_t k = 0;
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t *s = in + 48 * i;
                bool clock = s[8] == 0;
                if (ready ? clock || !ps[i].ready : !clock) continue; /* descriptors first */
                if (clock) {
                    uint64_t rel; /* this clock's own deadline */
                    uint32_t id; uint64_t timeout; uint16_t flags;
                    memcpy(&id, s + 16, 4), memcpy(&timeout, s + 24, 8), memcpy(&flags, s + 40, 2);
                    rel = (flags & 1) ? (timeout > now_ns(id) ? timeout - now_ns(id) : 0) : timeout;
                    if (!(flags & 1) && start + rel > now) continue;
                    if ((flags & 1) && rel > 0) continue;
                }
                uint8_t *e = out + 32 * k++;
                memset(e, 0, 32);
                memcpy(e, s, 8);       /* userdata */
                memcpy(e + 8, &ps[i].err, 2);
                e[10] = s[8];          /* type */
                if (!clock) {
                    memcpy(e + 16, &ps[i].nbytes, 8);
                    memcpy(e + 24, &ps[i].flags, 2);
                }
            }
            result = put32(d, a[3], k) ? W_FAULT : 0;
            break;
        }
        if (d->kill_requested || sched_killed()) { result = W_INTR; break; }
        int64_t wait_ms = deadline == UINT64_MAX ? -1 : (int64_t)((deadline - now + 999999) / 1000000);
        if (pipes && (wait_ms < 0 || wait_ms > 10)) wait_ms = 10;
        int ep = -1, hosts = 0, one = -1;
        for (uint32_t i = 0; i < n; i++)
            if (in[48 * i + 8] != 0 && ps[i].hfd >= 0) hosts++, one = (int)i;
        if (!hosts && pipes) { /* only pipes: sleep until one changes (no 10 ms polling) */
            int64_t ms = deadline == UINT64_MAX ? -1 : (int64_t)((deadline - now + 999999) / 1000000);
            if (sched_wait(kld_pipe_activity(), ms) == -EFAULT) { result = W_INTR; break; }
            continue;
        }
        if (hosts == 1 && !pipes) { /* one descriptor: wait on it, no epoll set to build */
            int rc = sched_wait_fd(ps[one].hfd, in[48 * one + 8] == 2 ? EPOLLOUT : EPOLLIN, wait_ms);
            if (rc == -EFAULT) { result = W_INTR; break; }
            continue;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (in[48 * i + 8] == 0 || ps[i].hfd < 0) continue;
            if (ep < 0 && (ep = epoll_create1(EPOLL_CLOEXEC)) < 0) break;
            struct epoll_event ev = { .events = in[48 * i + 8] == 2 ? EPOLLOUT : EPOLLIN };
            if (epoll_ctl(ep, EPOLL_CTL_ADD, ps[i].hfd, &ev) && errno == EEXIST) {
                ev.events = EPOLLIN | EPOLLOUT;
                epoll_ctl(ep, EPOLL_CTL_MOD, ps[i].hfd, &ev);
            }
        }
        if (ep >= 0) {
            int rc = sched_wait_fd(ep, EPOLLIN, wait_ms);
            close(ep);
            if (rc == -EFAULT) { result = W_INTR; break; }
        } else if (wait_ms >= 0) {
            sched_sleep_ms((u64)wait_ms);
        } else {
            sched_sleep_ms(10); /* nothing to wait on: re-check */
        }
    }
    free(ps);
    return result;
}

/* ---- descriptors ------------------------------------------------------------------ */
static int64_t w_fd_close(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    if (a[0] < 3) { /* stdio belongs to the starter: closing just forgets it */
        if (f->kind == WF_STREAM && f->handle >= (int)KLD_FIRST_OPEN) { /* a dup2 put another stream there */
            kld_file_close(d, f->handle);
            *f = (wfd){ .kind = WF_STREAM, .handle = (int)a[0] };
        }
        return 0;
    }
    if (f->kind == WF_STREAM) kld_file_close(d, f->handle);
    free(f->path);
    *f = (wfd){ 0 };
    return 0;
}

static uint8_t filetype_of(kld_domain *d, wfd *f, uint64_t *size, struct stat *out)
{
    if (f->kind == WF_DIR) return FT_DIR;
    int hfd = host_fd(d, f);
    struct stat st;
    /* a terminal is a character device (wasi-libc: a tty, line-buffered),
     * a pipe has no WASI file type (fully buffered, not interactive) */
    if (hfd < 0 || fstat(hfd, &st)) return kld_stream_is_terminal(stream_of(d, f)) ? FT_CHAR : FT_UNKNOWN;
    if (out) *out = st;
    if (size) *size = (uint64_t)st.st_size;
    if (S_ISSOCK(st.st_mode)) return FT_SOCK_STREAM;
    return S_ISREG(st.st_mode) ? FT_FILE : S_ISDIR(st.st_mode) ? FT_DIR : S_ISCHR(st.st_mode) ? FT_CHAR : FT_UNKNOWN;
}

static int64_t w_fd_fdstat_get(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    uint8_t *p = mem(d, a[1], 24);
    if (!p) return W_FAULT;
    uint8_t ft = filetype_of(d, f, NULL, NULL);
    uint64_t rights = ft == FT_FILE || ft == FT_DIR ? R_ALL : R_ALL & ~(R_FD_SEEK | R_FD_TELL);
    memset(p, 0, 24);
    p[0] = ft;
    memcpy(p + 2, &f->fdflags, 2);
    memcpy(p + 8, &rights, 8);
    memcpy(p + 16, &rights, 8);
    return 0;
}

static int64_t w_fd_fdstat_set_flags(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    f->fdflags = (uint16_t)a[1];
    int hfd = host_fd(d, f);
    if (hfd >= 0 && f->kind == WF_STREAM && a[0] >= 3) {
        int fl = fcntl(hfd, F_GETFL);
        if (fl >= 0) fcntl(hfd, F_SETFL, (a[1] & FDF_APPEND) ? fl | O_APPEND : fl & ~O_APPEND);
    }
    return 0;
}

static int64_t w_fd_fdstat_set_rights(kld_domain *d, const uint64_t *a) { return get_fd(d, a[0]) ? 0 : W_BADF; }

static int64_t w_fd_prestat_get(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f || !f->preopen) return W_BADF;
    uint8_t *p = mem(d, a[1], 8);
    if (!p) return W_FAULT;
    uint32_t len = (uint32_t)strlen(f->preopen);
    memset(p, 0, 8);
    memcpy(p + 4, &len, 4);
    return 0;
}

static int64_t w_fd_prestat_dir_name(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f || !f->preopen) return W_BADF;
    usize len = strlen(f->preopen);
    if (a[2] < len) return W_INVAL;
    char *p = mem(d, a[1], len);
    if (!p) return W_FAULT;
    memcpy(p, f->preopen, len);
    return 0;
}

static int64_t rw_iovs(kld_domain *d, const uint64_t *a, bool write, int64_t at)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    if (f->kind == WF_DIR) return W_ISDIR;
    kld_stream *st = stream_of(d, f);
    if (!st) return W_BADF;
    uint32_t n = (uint32_t)a[2];
    if (n > 1024) return W_INVAL;
    const uint32_t *iov = mem(d, a[1], (usize)n * 8);
    if (!iov) return W_FAULT;
    uint64_t total = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t buf = iov[2 * i], len = iov[2 * i + 1];
        if (!len) continue;
        void *p = mem(d, buf, len);
        if (!p) return W_FAULT;
        int64_t r;
        if (at >= 0) {
            if (st->kind != KLD_ST_FD) return W_SPIPE;
            r = kld_file_io(st->fd, write, p, len, at + (int64_t)total);
            if (r < 0) r = -errno;
        } else {
            r = write ? kld_stream_write(st, p, len) : kld_stream_read(st, p, len, !(f->fdflags & FDF_NONBLOCK));
        }
        if (r < 0) {
            if (total) break;
            return werr(r);
        }
        total += (uint64_t)r;
        if ((uint64_t)r < len) break; /* short read: hand back what there is */
        if (!write && (st->kind == KLD_ST_PIPE || f->sock)) break; /* pipe, terminal, socket: what is there */
    }
    return put32(d, a[3], (uint32_t)total) ? W_FAULT : 0;
}

static int64_t w_fd_read(kld_domain *d, const uint64_t *a) { return rw_iovs(d, a, false, -1); }
static int64_t w_fd_write(kld_domain *d, const uint64_t *a) { return rw_iovs(d, a, true, -1); }

static int64_t w_fd_pread(kld_domain *d, const uint64_t *a)
{
    uint64_t b[4] = { a[0], a[1], a[2], a[4] };
    return rw_iovs(d, b, false, (int64_t)a[3]);
}

static int64_t w_fd_pwrite(kld_domain *d, const uint64_t *a)
{
    uint64_t b[4] = { a[0], a[1], a[2], a[4] };
    return rw_iovs(d, b, true, (int64_t)a[3]);
}

static int64_t w_fd_seek(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    int hfd = host_fd(d, f);
    if (hfd < 0) return W_SPIPE;
    static const int whence[3] = { SEEK_SET, SEEK_CUR, SEEK_END };
    if (a[2] > 2) return W_INVAL;
    off_t r = lseek(hfd, (off_t)(int64_t)a[1], whence[a[2]]);
    if (r < 0) return werr(-errno);
    return put64(d, a[3], (uint64_t)r) ? W_FAULT : 0;
}

static int64_t w_fd_tell(kld_domain *d, const uint64_t *a)
{
    uint64_t b[4] = { a[0], 0, 1, a[1] };
    return w_fd_seek(d, b);
}

static int64_t w_fd_sync(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    int hfd = host_fd(d, f);
    if (hfd >= 0) kld_file_io(hfd, 2, NULL, 0, 0);
    return 0;
}

static int64_t w_fd_advise(kld_domain *d, const uint64_t *a) { return get_fd(d, a[0]) ? 0 : W_BADF; }

static int64_t w_fd_allocate(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    int hfd = host_fd(d, f);
    if (hfd < 0) return W_BADF;
    return posix_fallocate(hfd, (off_t)a[1], (off_t)a[2]) ? W_IO : 0;
}

static void put_filestat(uint8_t *p, const struct stat *st, uint8_t ft, uint64_t size)
{
    memset(p, 0, 64);
    uint64_t v[8] = { st ? (uint64_t)st->st_dev : 0, st ? (uint64_t)st->st_ino : 0, 0, st ? (uint64_t)st->st_nlink : 1, size,
                      st ? (uint64_t)st->st_atim.tv_sec * 1000000000ull + (uint64_t)st->st_atim.tv_nsec : 0,
                      st ? (uint64_t)st->st_mtim.tv_sec * 1000000000ull + (uint64_t)st->st_mtim.tv_nsec : 0,
                      st ? (uint64_t)st->st_ctim.tv_sec * 1000000000ull + (uint64_t)st->st_ctim.tv_nsec : 0 };
    memcpy(p, v, 64);
    p[16] = ft;
    memset(p + 17, 0, 7);
}

/* Whether `path` (absolute, normalized) is a folder above one of the
 * program's granted roots ("/users" above "/users/leo"): it exists, and
 * saying so tells nothing new. Programs that resolve paths component by
 * component (realpath, SQLite) stat these. */
static bool above_a_root(kld_domain *d, const char *path)
{
    usize l = strlen(path);
    for (uint32_t i = 0; i < d->grants.nroots; i++) {
        const char *kp = d->grants.roots[i].kpath;
        if (!strcmp(path, "/") || (!strncmp(kp, path, l) && kp[l] == '/')) return true;
    }
    return false;
}

static int stat_path(kld_domain *d, const char *path, struct stat *st)
{
    /* the folder the runtime started the program in: wasi-libc's chdir($PWD)
     * at startup checks it is a folder; with no file permission at all that
     * must not ask the user (it would, for every program started from the
     * desktop): a bare folder, as above a granted one */
    char full[PATH_MAX];
    if (!d->grants.nroots && k_path_normalize(kld_domain_cwd(d), path, full, sizeof full) && !strcmp(full, kld_domain_cwd(d))) {
        memset(st, 0, sizeof *st);
        st->st_mode = S_IFDIR | 0555;
        st->st_nlink = 1;
        return 0;
    }
    int fd = kld_fs_open(d, path, O_PATH, false);
    if (fd == -EACCES && above_a_root(d, path)) {
        memset(st, 0, sizeof *st);
        st->st_mode = S_IFDIR | 0555; /* a bare folder: no size, times or owner */
        st->st_nlink = 1;
        return 0;
    }
    if (fd < 0) return fd;
    int rc = fstat(fd, st) ? -errno : 0;
    close(fd);
    return rc;
}

static int64_t w_fd_filestat_get(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    uint8_t *p = mem(d, a[1], 64);
    if (!p) return W_FAULT;
    struct stat st;
    if (f->kind == WF_DIR) {
        int rc = stat_path(d, f->path, &st);
        if (rc) { put_filestat(p, NULL, FT_DIR, 0); return 0; } /* "/" itself may not be granted */
        put_filestat(p, &st, FT_DIR, (uint64_t)st.st_size);
        return 0;
    }
    uint64_t size = 0;
    bool have = false;
    uint8_t ft = filetype_of(d, f, &size, &st);
    have = host_fd(d, f) >= 0;
    put_filestat(p, have ? &st : NULL, ft, size);
    return 0;
}

static int64_t w_fd_filestat_set_size(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    int hfd = host_fd(d, f);
    if (hfd < 0) return W_INVAL;
    return ftruncate(hfd, (off_t)a[1]) ? werr(-errno) : 0;
}

static int64_t w_fd_filestat_set_times(kld_domain *d, const uint64_t *a) { return get_fd(d, a[0]) ? 0 : W_BADF; }

static int64_t w_fd_renumber(kld_domain *d, const uint64_t *a)
{
    wfd *from = get_fd(d, a[0]), *to = get_fd(d, a[1]);
    if (!from || !to || a[1] < 3 || a[0] < 3) return W_BADF;
    if (to->kind == WF_STREAM) kld_file_close(d, to->handle);
    free(to->path);
    *to = *from;
    *from = (wfd){ 0 };
    return 0;
}

/* ---- kestrel.wasi: POSIX descriptors over Kestrel handles (KST-195) ------- */
/* handle(fd): the Kestrel handle behind a WASI stream (k_spawn's stdio, ...). */
static int64_t kw_handle(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f || f->kind != WF_STREAM) return -EBADF;
    return f->handle;
}

/* adopt(handle): a new WASI descriptor that owns an open Kestrel handle
 * (k_pipe's ends): read/write/close/poll then work on it. */
static int64_t kw_adopt(kld_domain *d, const uint64_t *a)
{
    int h = (int)(int32_t)a[0];
    if (h < (int)KLD_FIRST_OPEN || !kld_file_stream(d, h)) return -EBADF;
    struct kld_wasi *w = table(d);
    for (int i = 0; i < WASI_FDS; i++)
        if (w->fd[i].kind == WF_STREAM && w->fd[i].handle == h) return -EBUSY; /* already a descriptor */
    int slot = new_fd(d);
    if (slot < 0) return slot;
    w->fd[slot] = (wfd){ .kind = WF_STREAM, .handle = h };
    return slot;
}

/* dup(fd, to): to < 0 = the lowest free descriptor (dup), else exactly `to`
 * (dup2: an open `to` is closed first; 0..2 only forget the starter's
 * stream). The copy shares the stream (offset, pipe end). */
static int64_t kw_dup(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    int64_t to = (int64_t)(int32_t)a[1];
    if (!f || to >= WASI_FDS || to == 3) return -EBADF;
    struct kld_wasi *w = table(d);
    if (to == (int64_t)a[0]) return to;
    wfd copy = *f;
    if (copy.kind == WF_DIR) {
        copy.path = k_xstrdup(f->path);
        copy.preopen = NULL;
    } else {
        kld_stream *st = kld_file_stream(d, f->handle);
        if (!st) return -EBADF;
        kld_stream_ref(st);
        int h = kld_file_add(d, st);
        if (h < 0) return h;
        copy.handle = h;
        copy.sock = f->sock;
    }
    if (to < 0) {
        int slot = new_fd(d);
        if (slot < 0) {
            if (copy.kind == WF_STREAM) kld_file_close(d, copy.handle);
            free(copy.path);
            return slot;
        }
        to = slot;
    } else if (w->fd[to].kind != WF_FREE) {
        if (w->fd[to].kind == WF_STREAM && to >= 3) kld_file_close(d, w->fd[to].handle);
        free(w->fd[to].path);
    }
    w->fd[to] = copy;
    return to;
}

/* fd_readdir(fd, buf, len, cookie, *used): entries from index `cookie` on,
 * each a 24-byte dirent (next, ino, namlen, type) and the name; the last one
 * may be cut (used == len tells the program to ask again). */
static int64_t w_fd_readdir(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    if (f->kind != WF_DIR) return W_NOTDIR;
    uint32_t len = (uint32_t)a[2];
    uint8_t *buf = mem(d, a[1], len);
    if (!buf && len) return W_FAULT;
    int fd = kld_fs_open(d, f->path, O_RDONLY | O_DIRECTORY, false);
    if (fd < 0) return werr(fd);
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return W_IO; }
    uint64_t cookie = a[3], idx = 0;
    uint32_t used = 0;
    struct dirent *e;
    while ((e = readdir(dir)) && used < len) {
        if (idx++ < cookie) continue;
        uint32_t nl = (uint32_t)strlen(e->d_name);
        uint8_t hdr[24];
        uint64_t next = idx, ino = e->d_ino;
        uint8_t t = e->d_type == DT_DIR ? FT_DIR : e->d_type == DT_REG ? FT_FILE : e->d_type == DT_LNK ? 7 : FT_UNKNOWN;
        memset(hdr, 0, sizeof hdr);
        memcpy(hdr, &next, 8);
        memcpy(hdr + 8, &ino, 8);
        memcpy(hdr + 16, &nl, 4);
        hdr[20] = t;
        uint32_t n = len - used < 24 ? len - used : 24;
        memcpy(buf + used, hdr, n);
        used += n;
        n = len - used < nl ? len - used : nl;
        memcpy(buf + used, e->d_name, n);
        used += n;
    }
    closedir(dir);
    return put32(d, a[4], used) ? W_FAULT : 0;
}

/* ---- paths ------------------------------------------------------------------------- */
/* Programs by their plain name (KST-203): dash and make look for "cc" in
 * PATH=/system/programs; there it is cc.kxe. A missing /system/programs/NAME
 * that has a NAME.kxe is that file (reading and stat only). */
static void program_alias(char *path, usize n)
{
    const char *dir = "/system/programs";
    usize dl = strlen(dir), pl = strlen(path);
    if (strncmp(path, dir, dl) || path[dl] != '/' || strchr(path + dl + 1, '/') || strchr(path + dl + 1, '.') || pl + 5 > n) return;
    char host[PATH_MAX];
    struct stat st;
    k_path_to_host(path, host, sizeof host);
    if (!lstat(host, &st)) return;
    if (strlen(host) + 5 > sizeof host) return;
    strcat(host, ".kxe");
    if (stat(host, &st) || !S_ISREG(st.st_mode)) return;
    strcat(path, ".kxe");
}

/* path_open(dirfd, lookupflags, path, len, oflags, rights, rights_inh, fdflags, *fd) */
static int64_t w_path_open(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = wpath(d, a[0], a[2], a[3], path, sizeof path);
    if (rc) return werr(rc);
    uint32_t of = (uint32_t)a[4], fdflags = (uint32_t)a[7];
    uint64_t rights = a[5];
    bool want_write = (rights & R_FD_WRITE) || (of & (O_W_CREAT | O_W_TRUNC)) || (fdflags & FDF_APPEND);
    if (!want_write) program_alias(path, sizeof path);
    bool want_read = (rights & R_FD_READ) != 0;
    int slot = new_fd(d);
    if (slot < 0) return W_MFILE;
    struct kld_wasi *w = table(d);
    if (of & O_W_DIRECTORY) {
        struct stat st;
        rc = stat_path(d, path, &st);
        if (rc) return werr(rc);
        if (!S_ISDIR(st.st_mode)) return W_NOTDIR;
        w->fd[slot] = (wfd){ .kind = WF_DIR, .path = k_xstrdup(path) };
        return put32(d, a[8], (uint32_t)slot) ? W_FAULT : 0;
    }
    int flags = want_write ? (want_read ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (of & O_W_CREAT) flags |= O_CREAT;
    if (of & O_W_EXCL) flags |= O_EXCL;
    if (of & O_W_TRUNC) flags |= O_TRUNC;
    if (fdflags & FDF_APPEND) flags |= O_APPEND;
    int hfd = kld_fs_open(d, path, flags, want_write);
    if (hfd == -EISDIR && !want_write) hfd = kld_fs_open(d, path, O_RDONLY | O_DIRECTORY, false);
    if (hfd < 0) return werr(hfd);
    struct stat st;
    if (!fstat(hfd, &st) && S_ISDIR(st.st_mode)) { /* opened a folder without O_DIRECTORY */
        close(hfd);
        w->fd[slot] = (wfd){ .kind = WF_DIR, .path = k_xstrdup(path) };
        return put32(d, a[8], (uint32_t)slot) ? W_FAULT : 0;
    }
    int h = kld_file_add(d, kld_stream_fd_new(hfd));
    if (h < 0) return W_MFILE;
    w->fd[slot] = (wfd){ .kind = WF_STREAM, .handle = h, .fdflags = (uint16_t)fdflags };
    return put32(d, a[8], (uint32_t)slot) ? W_FAULT : 0;
}

static int64_t w_path_filestat_get(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = wpath(d, a[0], a[2], a[3], path, sizeof path);
    if (rc) return werr(rc);
    program_alias(path, sizeof path);
    uint8_t *p = mem(d, a[4], 64);
    if (!p) return W_FAULT;
    struct stat st;
    rc = stat_path(d, path, &st);
    if (rc) return werr(rc);
    put_filestat(p, &st, S_ISDIR(st.st_mode) ? FT_DIR : S_ISREG(st.st_mode) ? FT_FILE : FT_CHAR, (uint64_t)st.st_size);
    return 0;
}

static int64_t w_path_filestat_set_times(kld_domain *d, const uint64_t *a) { return get_fd(d, a[0]) ? 0 : W_BADF; }

static int64_t w_path_create_directory(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = wpath(d, a[0], a[1], a[2], path, sizeof path);
    return werr(rc ? rc : kld_fs_mkdir(d, path));
}

static int64_t w_path_remove(kld_domain *d, const uint64_t *a, bool dir)
{
    char path[PATH_MAX];
    int rc = wpath(d, a[0], a[1], a[2], path, sizeof path);
    if (rc) return werr(rc);
    struct stat st;
    rc = stat_path(d, path, &st);
    if (rc) return werr(rc);
    if (dir && !S_ISDIR(st.st_mode)) return W_NOTDIR;
    if (!dir && S_ISDIR(st.st_mode)) return W_ISDIR;
    return werr(kld_fs_remove(d, path));
}

static int64_t w_path_remove_directory(kld_domain *d, const uint64_t *a) { return w_path_remove(d, a, true); }
static int64_t w_path_unlink_file(kld_domain *d, const uint64_t *a) { return w_path_remove(d, a, false); }

static int64_t w_path_rename(kld_domain *d, const uint64_t *a)
{
    char from[PATH_MAX], to[PATH_MAX];
    int rc = wpath(d, a[0], a[1], a[2], from, sizeof from);
    if (!rc) rc = wpath(d, a[3], a[4], a[5], to, sizeof to);
    return werr(rc ? rc : kld_fs_rename(d, from, to));
}

/* ---- sockets ---------------------------------------------------------------------
 * kestrel.sock.* (permission "net") creates and connects TCP sockets for the
 * SDK's socket(), connect(), getaddrinfo() (sdk/wasi/kestrel_net.c); data
 * then flows through fd_read/fd_write/sock_recv/sock_send like any stream.
 * The host socket stays the runtime's: the program holds a WASI number.
 * Results are 0/count or -(WASI errno). Addresses use wasi-libc's layout:
 * family u16 (1 = IPv4, 2 = IPv6), port (network order) at 2, IPv4 address
 * at 4, IPv6 address at 8. */
enum { WAF_INET = 1, WAF_INET6 = 2 };

static wfd *sock_fd(kld_domain *d, uint64_t fd, int *hfd)
{
    wfd *f = get_fd(d, fd);
    kld_stream *st = f ? stream_of(d, f) : NULL;
    if (!st || !(f->sock || (st->kind == KLD_ST_FD && st->socket))) return NULL; /* also one handed over as 0..2 */
    *hfd = host_fd(d, f);
    return *hfd >= 0 ? f : NULL;
}

static int64_t s_socket(kld_domain *d, const uint64_t *a)
{
    int fam = a[0] == WAF_INET ? AF_INET : a[0] == WAF_INET6 ? AF_INET6 : -1;
    if (fam < 0) return -W_AFNOSUPPORT;
    if (a[1] != FT_SOCK_STREAM) return -W_PROTONOSUPPORT; /* TCP only (DNS is the runtime's) */
    int slot = new_fd(d);
    if (slot < 0) return -W_MFILE;
    int hfd = socket(fam, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (hfd < 0) return -werr(-errno);
    int h = kld_file_add(d, kld_stream_socket_new(hfd));
    if (h < 0) return -W_MFILE;
    table(d)->fd[slot] = (wfd){ .kind = WF_STREAM, .handle = h, .sock = true, .fdflags = (a[2] & 1) ? FDF_NONBLOCK : 0 };
    return slot;
}

static int addr_in(kld_domain *d, uint64_t ptr, uint64_t len, struct sockaddr_storage *ss, socklen_t *sl)
{
    const uint8_t *p = mem(d, ptr, len < 2 ? 2 : (usize)len);
    if (!p) return -W_FAULT;
    uint16_t fam;
    memcpy(&fam, p, 2);
    memset(ss, 0, sizeof *ss);
    if (fam == WAF_INET && len >= 8) {
        struct sockaddr_in *in = (struct sockaddr_in *)ss;
        in->sin_family = AF_INET;
        memcpy(&in->sin_port, p + 2, 2);
        memcpy(&in->sin_addr, p + 4, 4);
        *sl = sizeof *in;
        return 0;
    }
    if (fam == WAF_INET6 && len >= 28) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)ss;
        in6->sin6_family = AF_INET6;
        memcpy(&in6->sin6_port, p + 2, 2);
        memcpy(&in6->sin6_addr, p + 8, 16);
        memcpy(&in6->sin6_scope_id, p + 24, 4);
        *sl = sizeof *in6;
        return 0;
    }
    return -W_AFNOSUPPORT;
}

static int64_t s_connect(kld_domain *d, const uint64_t *a)
{
    int hfd;
    wfd *f = sock_fd(d, a[0], &hfd);
    if (!f) return -W_NOTSOCK;
    struct sockaddr_storage ss;
    socklen_t sl;
    int rc = addr_in(d, a[1], a[2], &ss, &sl);
    if (rc) return rc;
    if (!connect(hfd, (struct sockaddr *)&ss, sl)) return 0;
    if (errno != EINPROGRESS) return -werr(-errno);
    if (f->fdflags & FDF_NONBLOCK) return -W_INPROGRESS; /* the program polls for writable */
    rc = sched_wait_fd(hfd, EPOLLOUT, -1);
    if (rc < 0) return -werr(rc == -EFAULT ? -EINTR : rc);
    int err = 0;
    socklen_t el = sizeof err;
    getsockopt(hfd, SOL_SOCKET, SO_ERROR, &err, &el);
    return err ? -werr(-err) : 0;
}

/* The pending error (SO_ERROR) as a WASI errno, 0 = none. */
static int64_t s_sockerr(kld_domain *d, const uint64_t *a)
{
    int hfd;
    if (!sock_fd(d, a[0], &hfd)) return -W_NOTSOCK;
    int err = 0;
    socklen_t el = sizeof err;
    if (getsockopt(hfd, SOL_SOCKET, SO_ERROR, &err, &el)) return -werr(-errno);
    return err ? werr(-err) : 0;
}

/* getpeername (a[1] = 1) / getsockname: writes the address, *len = its size. */
static int64_t s_name(kld_domain *d, const uint64_t *a)
{
    int hfd;
    if (!sock_fd(d, a[0], &hfd)) return -W_NOTSOCK;
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if ((a[1] ? getpeername : getsockname)(hfd, (struct sockaddr *)&ss, &sl)) return -werr(-errno);
    uint8_t buf[32] = {0};
    uint32_t n;
    if (ss.ss_family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        uint16_t fam = WAF_INET;
        memcpy(buf, &fam, 2), memcpy(buf + 2, &in->sin_port, 2), memcpy(buf + 4, &in->sin_addr, 4);
        n = 16;
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        uint16_t fam = WAF_INET6;
        memcpy(buf, &fam, 2), memcpy(buf + 2, &in6->sin6_port, 2), memcpy(buf + 8, &in6->sin6_addr, 16);
        memcpy(buf + 24, &in6->sin6_scope_id, 4);
        n = 32;
    }
    uint32_t *lenp = mem(d, a[3], 4);
    if (!lenp) return -W_FAULT;
    uint32_t cap = *lenp < n ? *lenp : n;
    uint8_t *dst = mem(d, a[2], cap);
    if (cap && !dst) return -W_FAULT;
    memcpy(dst, buf, cap);
    *lenp = n;
    return 0;
}

/* Resolves a host name (or dotted quad): IPv4 addresses, 4 bytes each, at
 * out (up to max). Returns the count. */
static int64_t s_resolve(kld_domain *d, const uint64_t *a)
{
    if (a[1] == 0 || a[1] > 253) return -W_INVAL;
    const char *p = mem(d, a[0], (usize)a[1]);
    if (!p) return -W_FAULT;
    char name[256];
    memcpy(name, p, (usize)a[1]);
    name[a[1]] = 0;
    if (memchr(name, 0, (usize)a[1])) return -W_INVAL;
    if (a[3] < 1) return 0;
    uint8_t *out = mem(d, a[2], 4);
    if (!out) return -W_FAULT;
    u32 addr;
    int rc = net_resolve(name, &addr);
    if (rc) return -werr(rc);
    memcpy(out, &addr, 4);
    return 1;
}

/* Options: 1 TCP_NODELAY, 2 SO_KEEPALIVE (others are accepted and ignored by the SDK). */
static int64_t s_setopt(kld_domain *d, const uint64_t *a)
{
    int hfd;
    if (!sock_fd(d, a[0], &hfd)) return -W_NOTSOCK;
    int v = (int)a[2];
    int rc = a[1] == 1 ? setsockopt(hfd, IPPROTO_TCP, TCP_NODELAY, &v, sizeof v)
           : a[1] == 2 ? setsockopt(hfd, SOL_SOCKET, SO_KEEPALIVE, &v, sizeof v) : 0;
    return rc ? -werr(-errno) : 0;
}

/* WASI sock_recv(fd, iovs, n, flags, *nread, *roflags) / sock_send / sock_shutdown */
static int64_t w_sock_recv(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    if (!f->sock) return W_NOTSOCK;
    int64_t rc;
    if (a[3] & 1) { /* MSG_PEEK: look at what is there into the first buffer */
        int hfd = host_fd(d, f);
        const uint32_t *iov = a[2] ? mem(d, a[1], 8) : NULL;
        if (hfd < 0 || !iov) return W_FAULT;
        uint8_t *p = mem(d, iov[0], iov[1]);
        if (iov[1] && !p) return W_FAULT;
        if (!(f->fdflags & FDF_NONBLOCK)) {
            int w = sched_wait_fd(hfd, EPOLLIN, -1);
            if (w < 0) return werr(w == -EFAULT ? -EINTR : w);
        }
        ssize_t n = recv(hfd, p, iov[1], MSG_PEEK | MSG_DONTWAIT);
        if (n < 0) return werr(-errno);
        rc = put32(d, a[4], (uint32_t)n) ? W_FAULT : 0;
    } else {
        uint64_t b[4] = { a[0], a[1], a[2], a[4] };
        rc = rw_iovs(d, b, false, -1);
    }
    if (rc) return rc;
    uint8_t *ro = mem(d, a[5], 2); /* roflags: nothing truncated */
    if (!ro) return W_FAULT;
    ro[0] = ro[1] = 0;
    return 0;
}

static int64_t w_sock_send(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    if (!f) return W_BADF;
    if (!f->sock) return W_NOTSOCK;
    uint64_t b[4] = { a[0], a[1], a[2], a[4] };
    return rw_iovs(d, b, true, -1);
}

static int64_t w_sock_shutdown(kld_domain *d, const uint64_t *a)
{
    int hfd;
    if (!sock_fd(d, a[0], &hfd)) return get_fd(d, a[0]) ? W_NOTSOCK : W_BADF;
    int how = a[1] == 1 ? SHUT_RD : a[1] == 2 ? SHUT_WR : SHUT_RDWR;
    return shutdown(hfd, how) ? werr(-errno) : 0;
}

/* ---- local IPC: socket pairs, passing descriptors, shared memory (KST-196) ------
 * What multi-process programs (WebKit) need between their programs: a pair of
 * connected sockets, messages that carry descriptors (SCM_RIGHTS), and memory
 * shared through a memfd mapped into each program's own memory. All are host
 * objects the runtime holds; programs hold WASI numbers. No permission: they
 * reach only what a program already has or creates. */
#define SCM_MAX 32 /* descriptors in one message */

static int64_t s_pair(kld_domain *d, const uint64_t *a)
{
    int type = a[0] == 1 ? SOCK_STREAM : a[0] == 2 ? SOCK_SEQPACKET : -1; /* pair(type, nonblock, out[2]) */
    if (type < 0) return -W_PROTONOSUPPORT;
    uint32_t *out = mem(d, a[2], 8);
    if (!out) return -W_FAULT;
    int s0 = new_fd(d);
    if (s0 < 0) return -W_MFILE;
    table(d)->fd[s0].kind = WF_STREAM; /* reserved while the second is found */
    int s1 = new_fd(d);
    table(d)->fd[s0].kind = WF_FREE;
    if (s1 < 0) return -W_MFILE;
    int hv[2];
    if (socketpair(AF_UNIX, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, hv)) return -werr(-errno);
    int slot[2] = { s0, s1 };
    for (int i = 0; i < 2; i++) {
        int h = kld_file_add(d, kld_stream_socket_new(hv[i]));
        if (h < 0) return -W_MFILE;
        table(d)->fd[slot[i]] = (wfd){ .kind = WF_STREAM, .handle = h, .sock = true, .fdflags = (a[1] & 1) ? FDF_NONBLOCK : 0 };
        out[i] = (uint32_t)slot[i];
    }
    return 0;
}

/* the program's iovecs (u32 pointer, u32 length) as host iovecs */
static int host_iovs(kld_domain *d, uint64_t ptr, uint64_t n, struct iovec *v)
{
    if (n > 64) return -W_INVAL;
    const uint32_t *w = n ? mem(d, ptr, (usize)n * 8) : NULL;
    if (n && !w) return -W_FAULT;
    for (uint64_t i = 0; i < n; i++) {
        v[i].iov_base = w[2 * i + 1] ? mem(d, w[2 * i], w[2 * i + 1]) : NULL;
        v[i].iov_len = w[2 * i + 1];
        if (w[2 * i + 1] && !v[i].iov_base) return -W_FAULT;
    }
    return 0;
}

/* wait until the socket is ready unless the descriptor or the call does not block */
static int sock_wait(wfd *f, int hfd, uint32_t ev, uint64_t flags)
{
    if ((f->fdflags & FDF_NONBLOCK) || (flags & 1)) return -W_AGAIN;
    int w = sched_wait_fd(hfd, ev, -1);
    return w < 0 ? -werr(w == -EFAULT ? -EINTR : w) : 0;
}

/* sendmsg(fd, iovs, n, fds, nfds, flags): flags bit 0 = do not block */
static int64_t s_sendmsg(kld_domain *d, const uint64_t *a)
{
    int hfd;
    wfd *f = sock_fd(d, a[0], &hfd);
    if (!f) return get_fd(d, a[0]) ? -W_NOTSOCK : -W_BADF;
    struct iovec v[64];
    int rc = host_iovs(d, a[1], a[2], v);
    if (rc) return rc;
    if (a[4] > SCM_MAX) return -W_INVAL;
    const uint32_t *fds = a[4] ? mem(d, a[3], (usize)a[4] * 4) : NULL;
    if (a[4] && !fds) return -W_FAULT;
    union { struct cmsghdr h; char buf[CMSG_SPACE(sizeof(int) * SCM_MAX)]; } ctl;
    struct msghdr m = { .msg_iov = v, .msg_iovlen = (size_t)a[2] };
    if (a[4]) {
        memset(&ctl, 0, sizeof ctl);
        m.msg_control = ctl.buf;
        m.msg_controllen = CMSG_SPACE(sizeof(int) * a[4]);
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * a[4]);
        int *out = (int *)CMSG_DATA(c);
        for (uint64_t i = 0; i < a[4]; i++) {
            wfd *g = get_fd(d, fds[i]);
            int h = g ? host_fd(d, g) : -1;
            if (h < 0) return g ? -W_NOTSUP : -W_BADF; /* only host objects travel (sockets, files, memfds) */
            out[i] = h;
        }
    }
    for (;;) {
        ssize_t n = sendmsg(hfd, &m, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n >= 0) return n;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -werr(-errno);
        if ((rc = sock_wait(f, hfd, EPOLLOUT, a[5]))) return rc;
    }
}

/* recvmsg(fd, iovs, n, fds, io, flags): io[0] = room for descriptors in,
 * received count out; io[1] = MSG_TRUNC (1) / MSG_CTRUNC (2) out */
static int64_t s_recvmsg(kld_domain *d, const uint64_t *a)
{
    int hfd;
    wfd *f = sock_fd(d, a[0], &hfd);
    if (!f) return get_fd(d, a[0]) ? -W_NOTSOCK : -W_BADF;
    struct iovec v[64];
    int rc = host_iovs(d, a[1], a[2], v);
    if (rc) return rc;
    uint32_t *io = mem(d, a[4], 8);
    if (!io) return -W_FAULT;
    uint32_t room = K_MIN(io[0], SCM_MAX);
    uint32_t *fds = room ? mem(d, a[3], room * 4) : NULL;
    if (room && !fds) return -W_FAULT;
    union { struct cmsghdr h; char buf[CMSG_SPACE(sizeof(int) * SCM_MAX)]; } ctl;
    struct msghdr m;
    ssize_t n;
    for (;;) {
        m = (struct msghdr){ .msg_iov = v, .msg_iovlen = (size_t)a[2], .msg_control = ctl.buf, .msg_controllen = sizeof ctl.buf };
        n = recvmsg(hfd, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
        if (n >= 0) break;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -werr(-errno);
        if ((rc = sock_wait(f, hfd, EPOLLIN, a[5]))) return rc;
    }
    uint32_t got = 0, flags = (m.msg_flags & MSG_TRUNC) ? 1 : 0;
    if (m.msg_flags & MSG_CTRUNC) flags |= 2;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        int cnt = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        int *in = (int *)CMSG_DATA(c);
        for (int i = 0; i < cnt; i++) {
            int slot = got < room ? new_fd(d) : -1;
            if (slot < 0) { close(in[i]); flags |= 2; continue; }
            struct stat st;
            bool sock = !fstat(in[i], &st) && S_ISSOCK(st.st_mode);
            int h = kld_file_add(d, sock ? kld_stream_socket_new(in[i]) : kld_stream_fd_new(in[i]));
            if (h < 0) { flags |= 2; continue; }
            table(d)->fd[slot] = (wfd){ .kind = WF_STREAM, .handle = h, .sock = sock };
            fds[got++] = (uint32_t)slot;
        }
    }
    io[0] = got;
    io[1] = flags;
    return n;
}

/* memfd(): an empty shared-memory file; its size comes from ftruncate */
static int64_t s_memfd(kld_domain *d, const uint64_t *a)
{
    (void)a;
    int slot = new_fd(d);
    if (slot < 0) return -W_MFILE;
    int hfd = memfd_create("kestrel", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (hfd < 0) return -werr(-errno);
    int h = kld_file_add(d, kld_stream_fd_new(hfd));
    if (h < 0) return -W_MFILE;
    table(d)->fd[slot] = (wfd){ .kind = WF_STREAM, .handle = h };
    return slot;
}

/* the program's pages [addr, addr+len), page-aligned and inside its memory */
static uint8_t *own_pages(kld_domain *d, uint64_t addr, uint64_t len)
{
    if (!len || ((addr | len) & 4095) || len > 0xffffffffu) return NULL;
    uint8_t *p = mem(d, addr, (usize)len);
    return p && !((uintptr_t)p & 4095) ? p : NULL;
}

/* map(fd, addr, len, offset): the memfd's pages replace the program's own
 * pages there, so every program that maps it sees the same bytes */
static int64_t s_map(kld_domain *d, const uint64_t *a)
{
    wfd *f = get_fd(d, a[0]);
    int hfd = f ? host_fd(d, f) : -1;
    if (hfd < 0) return -W_BADF;
    int seals = fcntl(hfd, F_GET_SEALS);
    if (seals < 0) return -W_ACCES; /* shared memory only, never a file */
    uint8_t *p = own_pages(d, a[1], a[2]);
    if (!p || (a[3] & 4095)) return -W_INVAL;
    int prot = PROT_READ | ((seals & F_SEAL_WRITE) ? 0 : PROT_WRITE);
    if (mmap(p, (usize)a[2], prot, MAP_SHARED | MAP_FIXED, hfd, (off_t)a[3]) == MAP_FAILED) return -werr(-errno);
    return 0;
}

/* unmap(addr, len): the program's own (zeroed) pages again */
static int64_t s_unmap(kld_domain *d, const uint64_t *a)
{
    uint8_t *p = own_pages(d, a[0], a[1]);
    if (!p) return -W_INVAL;
    if (mmap(p, (usize)a[1], PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
        return -werr(-errno);
    return 0;
}

static int64_t w_nosys(kld_domain *d, const uint64_t *a) { (void)d; (void)a; return W_NOSYS; }
static int64_t w_notsup(kld_domain *d, const uint64_t *a) { (void)d; (void)a; return W_NOTSUP; }

/* fn answers every call with "not supported": a gap (KST-51, loader.c) */
bool kld_wasi_is_stub(int64_t (*fn)(kld_domain *, const uint64_t *)) { return fn == w_nosys || fn == w_notsup || fn == w_proc_raise; }

#define W "wasi_snapshot_preview1"
static const krt_api g_wasi[] = {
    { W, "args_get",                "i:ii",        0, w_args_get },
    { W, "args_sizes_get",          "i:ii",        0, w_args_sizes_get },
    { W, "environ_get",             "i:ii",        0, w_environ_get },
    { W, "environ_sizes_get",       "i:ii",        0, w_environ_sizes_get },
    { W, "clock_res_get",           "i:ii",        0, w_clock_res_get },
    { W, "clock_time_get",          "i:ili",       0, w_clock_time_get },
    { W, "poll_oneoff",             "i:iiii",      0, w_poll_oneoff },
    { W, "proc_exit",               "v:i",         0, w_proc_exit },
    { W, "proc_raise",              "i:i",         0, w_proc_raise },
    { W, "sched_yield",             "i:",          0, w_sched_yield },
    { W, "random_get",              "i:ii",        0, w_random_get },
    { W, "fd_advise",               "i:illi",      0, w_fd_advise },
    { W, "fd_allocate",             "i:ill",       0, w_fd_allocate },
    { W, "fd_close",                "i:i",         0, w_fd_close },
    { W, "fd_datasync",             "i:i",         0, w_fd_sync },
    { W, "fd_fdstat_get",           "i:ii",        0, w_fd_fdstat_get },
    { W, "fd_fdstat_set_flags",     "i:ii",        0, w_fd_fdstat_set_flags },
    { W, "fd_fdstat_set_rights",    "i:ill",       0, w_fd_fdstat_set_rights },
    { W, "fd_filestat_get",         "i:ii",        0, w_fd_filestat_get },
    { W, "fd_filestat_set_size",    "i:il",        0, w_fd_filestat_set_size },
    { W, "fd_filestat_set_times",   "i:illi",      0, w_fd_filestat_set_times },
    { W, "fd_pread",                "i:iiili",     0, w_fd_pread },
    { W, "fd_prestat_get",          "i:ii",        0, w_fd_prestat_get },
    { W, "fd_prestat_dir_name",     "i:iii",       0, w_fd_prestat_dir_name },
    { W, "fd_pwrite",               "i:iiili",     0, w_fd_pwrite },
    { W, "fd_read",                 "i:iiii",      0, w_fd_read },
    { W, "fd_readdir",              "i:iiili",     0, w_fd_readdir },
    { W, "fd_renumber",             "i:ii",        0, w_fd_renumber },
    { "kestrel.wasi", "handle",     "i:i",         0, kw_handle },
    { "kestrel.wasi", "adopt",      "i:i",         0, kw_adopt },
    { "kestrel.wasi", "dup",        "i:ii",        0, kw_dup },
    { W, "fd_seek",                 "i:ilii",      0, w_fd_seek },
    { W, "fd_sync",                 "i:i",         0, w_fd_sync },
    { W, "fd_tell",                 "i:ii",        0, w_fd_tell },
    { W, "fd_write",                "i:iiii",      0, w_fd_write },
    { W, "path_create_directory",   "i:iii",       0, w_path_create_directory },
    { W, "path_filestat_get",       "i:iiiii",     0, w_path_filestat_get },
    { W, "path_filestat_set_times", "i:iiiilli",   0, w_path_filestat_set_times },
    { W, "path_link",               "i:iiiiiii",   0, w_notsup },
    { W, "path_open",               "i:iiiiillii", 0, w_path_open },
    { W, "path_readlink",           "i:iiiiii",    0, w_notsup },
    { W, "path_remove_directory",   "i:iii",       0, w_path_remove_directory },
    { W, "path_rename",             "i:iiiiii",    0, w_path_rename },
    { W, "path_symlink",            "i:iiiii",     0, w_notsup },
    { W, "path_unlink_file",        "i:iii",       0, w_path_unlink_file },
    { W, "sock_accept",             "i:iii",       0, w_nosys },
    { W, "sock_recv",               "i:iiiiii",    0, w_sock_recv },
    { W, "sock_send",               "i:iiiii",     0, w_sock_send },
    { W, "sock_shutdown",           "i:ii",        0, w_sock_shutdown },
    { "kestrel.sock", "socket",     "i:iii",       KLD_CAP_NET, s_socket },
    { "kestrel.sock", "connect",    "i:iii",       KLD_CAP_NET, s_connect },
    /* these act on a socket the program holds: a network one needed "net" to make */
    { "kestrel.sock", "sockerr",    "i:i",         0, s_sockerr },
    { "kestrel.sock", "name",       "i:iiii",      0, s_name },
    { "kestrel.sock", "resolve",    "i:iiii",      KLD_CAP_NET, s_resolve },
    { "kestrel.sock", "setopt",     "i:iii",       0, s_setopt },
    { "kestrel.sock", "pair",       "i:iii",       0, s_pair },
    { "kestrel.sock", "sendmsg",    "i:iiiiii",    0, s_sendmsg },
    { "kestrel.sock", "recvmsg",    "i:iiiiii",    0, s_recvmsg },
    { "kestrel.sock", "memfd",      "i:i",         0, s_memfd },
    { "kestrel.sock", "map",        "i:iiil",      0, s_map },
    { "kestrel.sock", "unmap",      "i:ii",        0, s_unmap },
};

const krt_api *const kld_api_wasi = g_wasi;
const usize kld_api_wasi_count = K_ARRAY_LEN(g_wasi);
