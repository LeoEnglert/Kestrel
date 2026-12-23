/* Local IPC and memory mappings for WASI programs (KST-196), on the
 * runtime's kestrel.sock pair/sendmsg/recvmsg/memfd/map/unmap
 * (runtime/loader/kapi_wasi.c). Replaces wasi-libc's mman emulation.
 *
 * A mapping is memory the program owns (malloc), page-aligned; a shared
 * memfd mapping has the runtime put the memfd's pages there. MAP_SHARED of
 * a regular file is a copy written back by msync and munmap. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#ifdef __kestrel_native__
#define KSOCK(name) __asm__("__kimp_kestrel.sock__" #name)
#else
#define KSOCK(name) __attribute__((import_module("kestrel.sock"), import_name(#name)))
#endif
int __kipc_pair(int type, int nonblock, int *out) KSOCK(pair);
int __kipc_sendmsg(int fd, const struct iovec *iov, int n, const int *fds, int nfds, int flags) KSOCK(sendmsg);
int __kipc_recvmsg(int fd, struct iovec *iov, int n, int *fds, uint32_t *io, int flags) KSOCK(recvmsg);
int __kipc_memfd(int flags) KSOCK(memfd);
int __kipc_map(int fd, void *addr, size_t len, long long off) KSOCK(map);
int __kipc_unmap(void *addr, size_t len) KSOCK(unmap);

#define PAGE 4096u
#define W_ACCES 2

static int fail(int r) { errno = -r; return -1; }

int socketpair(int domain, int type, int protocol, int fds[2])
{
    (void)protocol;
    if (domain != AF_UNIX) { errno = EAFNOSUPPORT; return -1; }
    int nonblock = (type & SOCK_NONBLOCK) != 0;
    type &= ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    int code = type == SOCK_STREAM ? 1 : type == SOCK_SEQPACKET ? 2 : 0;
    if (!code) { errno = EPROTONOSUPPORT; return -1; }
    int r = __kipc_pair(code, nonblock, fds);
    return r < 0 ? fail(r) : 0;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags)
{
    int fds[32], nfds = 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(msg); c; c = CMSG_NXTHDR((struct msghdr *)msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        int cnt = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        if (nfds + cnt > 32) { errno = EINVAL; return -1; }
        memcpy(fds + nfds, CMSG_DATA(c), (size_t)cnt * sizeof(int));
        nfds += cnt;
    }
    int r = __kipc_sendmsg(fd, msg->msg_iov, msg->msg_iovlen, fds, nfds, (flags & MSG_DONTWAIT) ? 1 : 0);
    return r < 0 ? fail(r) : r;
}

ssize_t recvmsg(int fd, struct msghdr *msg, int flags)
{
    int fds[32];
    size_t room = msg->msg_controllen >= CMSG_LEN(sizeof(int)) ? (msg->msg_controllen - CMSG_LEN(0)) / sizeof(int) : 0;
    uint32_t io[2] = { (uint32_t)(room > 32 ? 32 : room), 0 };
    int r = __kipc_recvmsg(fd, msg->msg_iov, msg->msg_iovlen, fds, io, (flags & MSG_DONTWAIT) ? 1 : 0);
    if (r < 0) return fail(r);
    msg->msg_flags = ((io[1] & 1) ? MSG_TRUNC : 0) | ((io[1] & 2) ? MSG_CTRUNC : 0);
    if (io[0]) {
        struct cmsghdr *c = (struct cmsghdr *)msg->msg_control;
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(io[0] * sizeof(int));
        memcpy(CMSG_DATA(c), fds, io[0] * sizeof(int));
        msg->msg_controllen = CMSG_SPACE(io[0] * sizeof(int));
    } else {
        msg->msg_controllen = 0;
    }
    if (msg->msg_namelen) msg->msg_namelen = 0;
    return r;
}

int memfd_create(const char *name, unsigned flags)
{
    (void)name, (void)flags;
    int r = __kipc_memfd(0);
    return r < 0 ? fail(r) : r;
}

/* ---- mappings ---- */
typedef struct region {
    struct region *next;
    uint8_t *addr;
    size_t len;
    void *raw;      /* what malloc gave */
    int shm;        /* the runtime mapped a memfd here */
    int fd;         /* MAP_SHARED of a file: written back (a dup), else -1 */
    off_t off;
} region;

static region *regions;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static size_t round_page(size_t n) { return (n + PAGE - 1) & ~(size_t)(PAGE - 1); }

static region *find(void *addr, region ***link)
{
    region **l = &regions;
    for (region *r = regions; r; l = &r->next, r = r->next)
        if ((uint8_t *)addr >= r->addr && (uint8_t *)addr < r->addr + r->len) {
            if (link) *link = l;
            return r;
        }
    return NULL;
}

static void write_back(region *r)
{
    if (r->fd < 0) return;
    for (size_t done = 0; done < r->len;) {
        ssize_t n = pwrite(r->fd, r->addr + done, r->len - done, r->off + (off_t)done);
        if (n <= 0) break;
        done += (size_t)n;
    }
}

void *mmap(void *want, size_t len, int prot, int flags, int fd, off_t off)
{
    (void)prot;
    if (!len || (off & (PAGE - 1))) { errno = EINVAL; return MAP_FAILED; }
    size_t n = round_page(len);
    pthread_mutex_lock(&lock);
    uint8_t *p = NULL;
    region *r = NULL;
    if ((flags & MAP_FIXED) && want) {
        r = find(want, NULL);
        /* inside one of ours, whole pages: refill those pages there */
        if (!r || ((uintptr_t)want & (PAGE - 1)) || (uint8_t *)want + n > r->addr + r->len) {
            pthread_mutex_unlock(&lock);
            errno = ENOMEM;
            return MAP_FAILED;
        }
        p = want;
        if (r->shm) __kipc_unmap(p, n);
        else memset(p, 0, n);
    } else {
        r = calloc(1, sizeof *r);
        void *raw = r ? malloc(n + 2 * PAGE) : NULL; /* whole pages of its own: no malloc data inside */
        if (!raw) { free(r); pthread_mutex_unlock(&lock); errno = ENOMEM; return MAP_FAILED; }
        p = (uint8_t *)(((uintptr_t)raw + PAGE) & ~(uintptr_t)(PAGE - 1));
        memset(p, 0, n);
        *r = (region){ regions, p, n, raw, 0, -1, off };
        regions = r;
    }
    if (!(flags & MAP_ANONYMOUS) && fd >= 0) {
        int m = (flags & MAP_SHARED) ? __kipc_map(fd, p, n, off) : -W_ACCES;
        if (m == 0) {
            r->shm = 1;
        } else if (m == -W_ACCES) { /* a file: its bytes, written back if shared */
            for (size_t done = 0; done < len;) {
                ssize_t got = pread(fd, p + done, len - done, off + (off_t)done);
                if (got <= 0) break;
                done += (size_t)got;
            }
            if ((flags & MAP_SHARED) && p == r->addr) { r->fd = dup(fd); r->off = off; }
        } else {
            pthread_mutex_unlock(&lock);
            if (p == r->addr) munmap(p, n);
            errno = -m;
            return MAP_FAILED;
        }
    }
    pthread_mutex_unlock(&lock);
    return p;
}

int munmap(void *addr, size_t len)
{
    if (!len || ((uintptr_t)addr & (PAGE - 1))) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    region **link;
    region *r = find(addr, &link);
    if (!r) { pthread_mutex_unlock(&lock); return 0; } /* not mapped: nothing to do */
    if ((uint8_t *)addr != r->addr || round_page(len) < r->len) { /* a part: back to zeroed pages */
        size_t n = round_page(len);
        if ((uint8_t *)addr + n > r->addr + r->len) n = (size_t)(r->addr + r->len - (uint8_t *)addr);
        if (r->shm) __kipc_unmap(addr, n);
        else memset(addr, 0, n);
        pthread_mutex_unlock(&lock);
        return 0;
    }
    *link = r->next;
    pthread_mutex_unlock(&lock);
    if (r->shm) __kipc_unmap(r->addr, r->len); /* own pages again before malloc reuses them */
    write_back(r);
    if (r->fd >= 0) close(r->fd);
    free(r->raw);
    free(r);
    return 0;
}

void *mremap(void *old, size_t old_len, size_t new_len, int flags, ...)
{
    pthread_mutex_lock(&lock);
    region *r = find(old, NULL);
    int ok = r && (uint8_t *)old == r->addr && !r->shm && r->fd < 0;
    pthread_mutex_unlock(&lock);
    if (!ok || !(flags & MREMAP_MAYMOVE)) {
        if (ok && round_page(new_len) <= r->len) return old;
        errno = ok ? ENOMEM : EINVAL;
        return MAP_FAILED;
    }
    void *p = mmap(NULL, new_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return p;
    memcpy(p, old, old_len < new_len ? old_len : new_len);
    munmap(old, old_len);
    return p;
}

int msync(void *addr, size_t len, int flags)
{
    (void)len, (void)flags;
    pthread_mutex_lock(&lock);
    region *r = find(addr, NULL);
    if (r) write_back(r);
    pthread_mutex_unlock(&lock);
    return 0;
}

int mprotect(void *addr, size_t len, int prot) { (void)addr, (void)len, (void)prot; return 0; }
int madvise(void *addr, size_t len, int advice) { (void)addr, (void)len, (void)advice; return 0; }
int posix_madvise(void *addr, size_t len, int advice) { (void)addr, (void)len, (void)advice; return 0; }
int mlock(const void *addr, size_t len) { (void)addr, (void)len; return 0; }
int munlock(const void *addr, size_t len) { (void)addr, (void)len; return 0; }
int mlockall(int flags) { (void)flags; return 0; }
int munlockall(void) { return 0; }
int mincore(void *addr, size_t len, unsigned char *vec)
{
    (void)addr;
    memset(vec, 1, (len + PAGE - 1) / PAGE);
    return 0;
}

/* POSIX shared memory: a fresh memory file each time (memfd_create). The
 * name is not a meeting point between programs; those share the
 * descriptor (sendmsg), as WebKit does (it unlinks at once). */
int shm_open(const char *name, int oflag, mode_t mode)
{
    (void)mode;
    if (!(oflag & O_CREAT)) { errno = ENOENT; return -1; }
    return memfd_create(name, 0);
}

int shm_unlink(const char *name)
{
    (void)name;
    return 0;
}
