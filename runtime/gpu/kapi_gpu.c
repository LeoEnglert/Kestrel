/* kestrel.gpu: the graphics card for programs (KST-230, E24; grant "ui").
 *
 * A program's libkgl (sdk/gl) encodes OpenGL ES 3 calls into records; here
 * they go to the program's own GPU helper, kgpu (ports/gpu), a native
 * process that alone runs Mesa. The runtime checks only the framing (whole
 * records, known operations, none of the runtime's own); kgpu checks the
 * contents. Waiting for kgpu blocks only the calling program: the socket is
 * waited on through the scheduler. A frame comes back through shared memory
 * and is copied into the program's canvas.
 *
 *   open(win, id, w, h)                 -> handle, -ENODEV (no kgpu), -EBADF
 *   submit(h, buf, len)                 records without an answer
 *   call(h, buf, len, reply, cap)       records, the last one answering:
 *                                       the answer's length (copied up to cap)
 *   reply(h, dst, len)                  the rest of a longer answer
 *   present(h), resize(h, w, h), close(h)
 */
#include "loader/loader_impl.h"
#include "core/paths.h"
#include "gpu/kapi_gpu.h"
#include "sched/sched.h"
#include "gfx/gfx.h"
#include "../../sdk/gl/kgl_ops.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

int kui_canvas_frame(kld_domain *d, int win, int id, const u8 *rgba, int w, int h, gfx_fb **tmp);

#define GPU_MAX 4             /* contexts per program */
#define GPU_MAX_SIDE 8192
#define GPU_MAX_REPLY ((usize)256 << 20)
#define GL_RENDERER_ENUM 0x1F01

typedef struct kgpu_ctx {
    struct kgpu_ctx *next;
    kld_domain *d;
    int handle;
    pid_t pid;
    int sock, frame_fd;
    int win, id, w, h;
    u8 *frame;
    gfx_fb *tmp;
    u8 *reply;
    usize reply_len;
    bool dead;
} kgpu_ctx;

static kgpu_ctx *g_ctx;
static int g_next = 1;

static kgpu_ctx *ctx_get(kld_domain *d, uint64_t h)
{
    for (kgpu_ctx *c = g_ctx; c; c = c->next)
        if (c->d == d && c->handle == (int)h) return c;
    return NULL;
}

static void ctx_free(kgpu_ctx *c)
{
    for (kgpu_ctx **p = &g_ctx; *p; p = &(*p)->next)
        if (*p == c) {
            *p = c->next;
            break;
        }
    if (c->sock >= 0) close(c->sock); /* kgpu ends at the end of its stream */
    if (c->pid > 0) {
        kill(c->pid, SIGKILL);
        waitpid(c->pid, NULL, 0);
    }
    if (c->frame) munmap(c->frame, (usize)c->w * (usize)c->h * 4);
    if (c->frame_fd >= 0) close(c->frame_fd);
    if (c->tmp) gfx_fb_destroy(c->tmp);
    free(c->reply);
    free(c);
}

static void domain_ended(kld_domain *d)
{
    for (kgpu_ctx *c = g_ctx, *n; c; c = n) {
        n = c->next;
        if (c->d == d) ctx_free(c);
    }
}

/* kgpu's folder: $KESTREL_KGPU_DIR, /system/lib/gpu, or (hosted, in the
 * source tree) gpu/ beside the runtime */
static bool kgpu_dir(char *out, usize n)
{
    struct stat st;
    const char *e = getenv("KESTREL_KGPU_DIR");
    if (e && *e) {
        snprintf(out, n, "%s", e);
        return true;
    }
    snprintf(out, n, "%s/lib/gpu", k_path(KP_SYSTEM));
    char probe[PATH_MAX + 32];
    snprintf(probe, sizeof probe, "%s/bin/kgpu", out);
    if (!stat(probe, &st)) return true;
    char exe[PATH_MAX];
    ssize_t l = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (l <= 0) return false;
    exe[l] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash) return false;
    *slash = 0;
    if (strlen(exe) + 5 > n) return false;
    memcpy(out, exe, strlen(exe));
    memcpy(out + strlen(exe), "/gpu", 5);
    snprintf(probe, sizeof probe, "%s/bin/kgpu", out);
    return !stat(probe, &st);
}

static pid_t spawn_kgpu(int sock, int frame_fd, int w, int h)
{
    char dir[PATH_MAX], bin[PATH_MAX + 16], lib[PATH_MAX + 16], ld[PATH_MAX + 48], ws[16], hs[16];
    if (!kgpu_dir(dir, sizeof dir)) return -ENODEV;
    snprintf(bin, sizeof bin, "%s/bin/kgpu", dir);
    snprintf(lib, sizeof lib, "%s/prefix/lib", dir);
    snprintf(ld, sizeof ld, "%s/ld-linux-x86-64.so.2", lib);
    snprintf(ws, sizeof ws, "%d", w);
    snprintf(hs, sizeof hs, "%d", h);
    char log[PATH_MAX + 16];
    snprintf(log, sizeof log, "%s/kgpu.log", k_path(KP_LOGS));
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, log, O_WRONLY | O_CREAT | O_APPEND, 0600);
    posix_spawn_file_actions_adddup2(&fa, 2, 1);
    posix_spawn_file_actions_adddup2(&fa, sock, 3);
    posix_spawn_file_actions_adddup2(&fa, frame_fd, 4);
    pid_t pid = 0;
    int rc;
    struct stat st;
    if (!stat(ld, &st)) { /* the stick and the VM: its own C library beside it */
        char *argv[] = {ld, "--library-path", lib, bin, ws, hs, NULL};
        rc = posix_spawn(&pid, ld, &fa, NULL, argv, environ);
    } else {
        char *argv[] = {bin, ws, hs, NULL};
        rc = posix_spawn(&pid, bin, &fa, NULL, argv, environ);
    }
    posix_spawn_file_actions_destroy(&fa);
    if (rc) {
        K_WARN("gpu", "cannot start %s: %s", bin, strerror(rc));
        return -ENODEV;
    }
    return pid;
}

/* ---- the stream, waited on through the scheduler */
static int send_all(kgpu_ctx *c, const void *p, usize n)
{
    const u8 *s = p;
    while (n) {
        ssize_t w = send(c->sock, s, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (w > 0) {
            s += w;
            n -= (usize)w;
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int r = sched_wait_fd(c->sock, EPOLLOUT, -1);
            if (r < 0 && r != -ETIMEDOUT) return r;
            if (r > 0 && (r & (EPOLLERR | EPOLLHUP)) && !(r & EPOLLOUT)) break;
            continue;
        }
        break;
    }
    if (!n) return 0;
    c->dead = true;
    return -EIO;
}

static int recv_all(kgpu_ctx *c, void *p, usize n)
{
    u8 *s = p;
    while (n) {
        ssize_t r = recv(c->sock, s, n, MSG_DONTWAIT);
        if (r > 0) {
            s += r;
            n -= (usize)r;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int w = sched_wait_fd(c->sock, EPOLLIN, -1);
            if (w < 0 && w != -ETIMEDOUT) return w;
            continue;
        }
        break; /* 0: kgpu ended */
    }
    if (!n) return 0;
    c->dead = true;
    return -EIO;
}

static int read_reply(kgpu_ctx *c)
{
    uint64_t n;
    int r = recv_all(c, &n, 8);
    if (r) return r;
    if (n > GPU_MAX_REPLY || n % 8) {
        c->dead = true;
        return -EIO;
    }
    free(c->reply);
    c->reply = malloc(n ? n : 8);
    c->reply_len = 0;
    if (!c->reply) return -ENOMEM;
    if ((r = recv_all(c, c->reply, n))) return r;
    c->reply_len = n;
    return 0;
}

/* whole records of the program's operations only */
static bool records_ok(const uint64_t *w, usize words)
{
    usize i = 0;
    while (i < words) {
        uint64_t h = w[i];
        usize n = (usize)(h >> 32);
        uint32_t op = (uint32_t)h;
        if (n < 1 || n > words - i || op == 0 || op >= KGL_OP_COUNT) return false;
        i += n;
    }
    return true;
}

static int submit(kld_domain *d, kgpu_ctx *c, uint64_t buf, uint64_t len)
{
    if (c->dead) return -EIO;
    if (len % 8 || len > ((uint64_t)1 << 30)) return -EINVAL;
    if (!len) return 0;
    const uint64_t *w = kld_mem_ptr(d, (uint32_t)buf, (usize)len);
    if (!w) return -EFAULT;
    /* the program's memory may change while the stream is written: a copy
     * is checked and sent */
    uint64_t *copy = malloc((usize)len);
    if (!copy) return -ENOMEM;
    memcpy(copy, w, (usize)len);
    int r = records_ok(copy, (usize)len / 8) ? send_all(c, copy, (usize)len) : -EINVAL;
    free(copy);
    return r;
}

static int own_record(kgpu_ctx *c, int op, int a, int b, int nargs)
{
    uint64_t rec[3] = {(uint64_t)(unsigned)op | (uint64_t)(1 + nargs) << 32, (uint64_t)a, (uint64_t)b};
    int r = send_all(c, rec, (usize)(1 + nargs) * 8);
    return r ? r : read_reply(c);
}

/* ---- the API */
static int64_t api_open(kld_domain *d, const uint64_t *a)
{
    int win = (int32_t)a[0], id = (int32_t)a[1], w = (int32_t)a[2], h = (int32_t)a[3];
    if (w <= 0 || h <= 0 || w > GPU_MAX_SIDE || h > GPU_MAX_SIDE) return -EINVAL;
    int n = 0;
    for (kgpu_ctx *c = g_ctx; c; c = c->next) n += c->d == d;
    if (n >= GPU_MAX) return -EMFILE;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) return -errno;
    int ffd = memfd_create("kgpu-frame", MFD_CLOEXEC);
    if (ffd < 0 || ftruncate(ffd, (off_t)w * h * 4)) {
        int e = -errno;
        close(sv[0]);
        close(sv[1]);
        if (ffd >= 0) close(ffd);
        return e;
    }
    kgpu_ctx *c = K_NEW(kgpu_ctx);
    c->d = d;
    c->sock = sv[0];
    c->frame_fd = ffd;
    c->win = win, c->id = id, c->w = w, c->h = h;
    c->handle = g_next++;
    c->next = g_ctx;
    g_ctx = c;
    c->frame = mmap(NULL, (usize)w * (usize)h * 4, PROT_READ, MAP_SHARED, ffd, 0);
    if (c->frame == MAP_FAILED) {
        c->frame = NULL;
        close(sv[1]);
        ctx_free(c);
        return -ENOMEM;
    }
    pid_t pid = spawn_kgpu(sv[1], ffd, w, h);
    close(sv[1]);
    if (pid < 0) {
        ctx_free(c);
        return pid;
    }
    c->pid = pid;
    /* kgpu answers its first question once its GPU is up: GL_RENDERER */
    uint64_t rec[2] = {(uint64_t)KGL_OP_GetString | (uint64_t)2 << 32, GL_RENDERER_ENUM};
    if (send_all(c, rec, sizeof rec) || read_reply(c)) {
        K_WARN("gpu", "'%s': the GPU helper did not start (see %s/kgpu.log)", kld_domain_name(d), k_path(KP_LOGS));
        ctx_free(c);
        return -ENODEV;
    }
    return c->handle;
}

static int64_t api_submit(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    return c ? submit(d, c, a[1], a[2]) : -EBADF;
}

static int64_t api_call(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    if (!c) return -EBADF;
    int r = submit(d, c, a[1], a[2]);
    if (!r) r = read_reply(c);
    if (r) return r;
    usize cap = (usize)(uint32_t)a[4], n = c->reply_len < cap ? c->reply_len : cap;
    if (n) {
        void *dst = kld_mem_ptr(d, (uint32_t)a[3], n);
        if (!dst) return -EFAULT;
        memcpy(dst, c->reply, n);
    }
    return (int64_t)c->reply_len;
}

static int64_t api_reply(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    if (!c) return -EBADF;
    usize n = (usize)(uint32_t)a[2];
    if (n > c->reply_len) n = c->reply_len;
    void *dst = n ? kld_mem_ptr(d, (uint32_t)a[1], n) : NULL;
    if (n && !dst) return -EFAULT;
    if (n) memcpy(dst, c->reply, n);
    return (int64_t)n;
}

static int64_t api_present(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    if (!c) return -EBADF;
    if (c->dead) return -EIO;
    int r = own_record(c, KGL_OP_PRESENT, 0, 0, 0);
    if (r) return r;
    return kui_canvas_frame(d, c->win, c->id, c->frame, c->w, c->h, &c->tmp);
}

static int64_t api_resize(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    int w = (int32_t)a[1], h = (int32_t)a[2];
    if (!c) return -EBADF;
    if (c->dead) return -EIO;
    if (w <= 0 || h <= 0 || w > GPU_MAX_SIDE || h > GPU_MAX_SIDE) return -EINVAL;
    if (w == c->w && h == c->h) return 0;
    munmap(c->frame, (usize)c->w * (usize)c->h * 4);
    c->frame = NULL;
    if (ftruncate(c->frame_fd, (off_t)w * h * 4)) return -errno;
    int r = own_record(c, KGL_OP_RESIZE, w, h, 2);
    c->w = w, c->h = h;
    c->frame = mmap(NULL, (usize)w * (usize)h * 4, PROT_READ, MAP_SHARED, c->frame_fd, 0);
    if (c->frame == MAP_FAILED) {
        c->frame = NULL;
        c->dead = true;
        return -ENOMEM;
    }
    return r;
}

static int64_t api_close(kld_domain *d, const uint64_t *a)
{
    kgpu_ctx *c = ctx_get(d, a[0]);
    if (!c) return -EBADF;
    ctx_free(c);
    return 0;
}

static const krt_api g_gpu_api[] = {
    { "kestrel.gpu", "open",    "i:iiii",  KLD_CAP_UI, api_open },
    { "kestrel.gpu", "submit",  "i:ipi",   KLD_CAP_UI, api_submit },
    { "kestrel.gpu", "call",    "i:ipipi", KLD_CAP_UI, api_call },
    { "kestrel.gpu", "reply",   "i:ipi",   KLD_CAP_UI, api_reply },
    { "kestrel.gpu", "present", "i:i",     KLD_CAP_UI, api_present },
    { "kestrel.gpu", "resize",  "i:iii",   KLD_CAP_UI, api_resize },
    { "kestrel.gpu", "close",   "i:i",     KLD_CAP_UI, api_close },
};

void kgpu_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    kld_api_register(g_gpu_api, K_ARRAY_LEN(g_gpu_api));
    kld_on_domain_end(domain_ended);
}
