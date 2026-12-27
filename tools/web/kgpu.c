/* kgpu for the web version (KST-239): the graphics card is the visitor's.
 *
 * The runtime starts this in place of ports/gpu/kgpu.c and speaks the same
 * protocol (docs/spec/gpu.md): the program's OpenGL ES records on descriptor
 * 3, the frame in the shared memory of descriptor 4. There is no graphics
 * card in the emulated PC, so the records go to the web page (host.js), which
 * runs them with WebGL 2 and answers.
 *
 * The way there is a 2 MiB page of this computer's memory (a huge page: one
 * piece, never moved). The page finds it by its magic numbers in the
 * emulator's memory and reads it directly; layout below, the same in host.js.
 *
 * The finished picture stays in the page, drawn over Kestrel's screen. The
 * frame the runtime gets is a pattern that names the window and each place in
 * it, so the page sees where the picture is visible and where another window,
 * a menu or the pointer covers it. */
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sdk/gl/kgl_ops.h"

enum { SIZE = 2 << 20, RING = 0x10000, RING_SIZE = 1 << 20, REPLY = RING + RING_SIZE, REPLY_SIZE = SIZE - REPLY };
/* glGetString of this: a frame is done, but the runtime need not copy the
 * pattern again (sdk/gl/kgl.c, KGL_WEB) */
#define KGL_WEB_PRESENT 0xFFFFFFFFu
enum { MAGIC0 = 0x5047504B, MAGIC1 = 0x21424557, AHEAD = 1 /* frames done but not shown yet */ };

typedef volatile struct {
    uint32_t magic0, magic1, id, mark, w, h;
    uint32_t head;      /* bytes written to the ring */
    uint32_t tail;      /* page: bytes taken */
    uint32_t reply_len; /* page: bytes of the answer */
    uint32_t reply_seq; /* page: answers given */
    uint32_t shown;     /* page: frames shown */
    uint32_t closed;    /* the program is gone */
} header;

static header *hdr;
static uint8_t *mem, *frame;
static size_t frame_len;
static uint32_t replies, frames;

static void die(const char *what) { perror(what); exit(1); }

static void nap(void) { poll(NULL, 0, 1); }

static void recv_all(void *p, size_t n)
{
    for (uint8_t *s = p; n;) {
        ssize_t r = recv(3, s, n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) exit(0); /* the runtime closed it */
        s += r, n -= (size_t)r;
    }
}

static void send_all(const void *p, size_t n)
{
    for (const uint8_t *s = p; n;) {
        ssize_t r = send(3, s, n, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) exit(0);
        s += r, n -= (size_t)r;
    }
}

static void reply_ok(void)
{
    uint64_t r[2] = {8, 0};
    send_all(r, sizeof r);
}

/* n bytes for the ring: its next free piece, waiting while it is full */
static uint8_t *ring_space(size_t *n)
{
    uint32_t used;
    while ((used = hdr->head - hdr->tail) == RING_SIZE) nap();
    uint32_t at = hdr->head % RING_SIZE, room = RING_SIZE - used;
    if (*n > room) *n = room;
    if (*n > RING_SIZE - at) *n = RING_SIZE - at;
    return mem + RING + at;
}

static void ring_put(const void *p, size_t n)
{
    for (const uint8_t *s = p; n;) {
        size_t k = n;
        memcpy(ring_space(&k), s, k);
        __sync_synchronize();
        hdr->head += (uint32_t)k;
        s += k, n -= k;
    }
}

/* red: the window's mark; green, blue: x / 8 and y / 8 */
static void make_frame(int w, int h)
{
    if (frame) munmap(frame, frame_len);
    frame_len = (size_t)w * (size_t)h * 4;
    frame = mmap(NULL, frame_len, PROT_READ | PROT_WRITE, MAP_SHARED, 4, 0);
    if (frame == MAP_FAILED) die("frame");
    uint32_t *px = (uint32_t *)frame;
    for (int y = 0; y < h; y++) /* the bottom row first, as GL */
        for (int x = 0; x < w; x++)
            *px++ = 0xFF000000u | (uint32_t)((h - 1 - y) >> 3 & 255) << 16 | (uint32_t)(x >> 3 & 255) << 8 | hdr->mark;
    hdr->w = (uint32_t)w, hdr->h = (uint32_t)h;
}

/* the runtime ends a kgpu with SIGKILL: a second process tells the page */
static void watch(void)
{
    pid_t parent = getpid(), pid = fork();
    if (pid) return;
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGUSR1);
    sigprocmask(SIG_BLOCK, &s, NULL);
    prctl(PR_SET_PDEATHSIG, SIGUSR1);
    close(3), close(4);
    int sig;
    if (getppid() == parent) sigwait(&s, &sig);
    hdr->closed = 1;
    /* the page sees it before the memory is given to someone else */
    for (int i = 0; i < 2000 && hdr->magic0; i++) nap();
    hdr->magic0 = 0;
    _exit(0);
}

int main(int argc, char **argv)
{
    int w = argc > 1 ? atoi(argv[1]) : 0, h = argc > 2 ? atoi(argv[2]) : 0;
    if (w <= 0 || h <= 0) return 2;
    FILE *f = fopen("/proc/sys/vm/nr_hugepages", "w");
    if (f) fputs("8\n", f), fclose(f);
    mem = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_HUGETLB | MAP_POPULATE, -1, 0);
    if (mem == MAP_FAILED) die("huge page");
    hdr = (header *)mem;
    hdr->id = (uint32_t)getpid();
    hdr->mark = 0xC0 | (hdr->id & 31);
    make_frame(w, h);
    __sync_synchronize();
    hdr->magic1 = MAGIC1;
    hdr->magic0 = MAGIC0;
    watch();
    for (;;) {
        uint64_t rec;
        struct pollfd p = {.fd = 3, .events = POLLIN};
        /* wait for the program; meanwhile the page may have an answer for it */
        while (hdr->tail != hdr->head || hdr->reply_seq != replies) {
            if (hdr->reply_seq != replies) {
                uint64_t n = hdr->reply_len;
                if (n > REPLY_SIZE) return 1;
                send_all(&n, 8);
                send_all(mem + REPLY, (size_t)n);
                replies++;
            }
            if (poll(&p, 1, 1) > 0) break;
        }
        recv_all(&rec, 8);
        int op = (int)(uint32_t)rec;
        size_t left = ((size_t)(rec >> 32) - 1) * 8;
        if (op == KGL_OP_GetString && left == 8) {
            uint64_t name;
            recv_all(&name, 8);
            left = 0;
            if (name == KGL_WEB_PRESENT) rec = KGL_OP_PRESENT | (uint64_t)1 << 32, op = KGL_OP_PRESENT;
            ring_put(&rec, 8);
            if (op != KGL_OP_PRESENT) ring_put(&name, 8);
        } else {
            ring_put(&rec, 8);
        }
        if (op == KGL_OP_RESIZE) {
            uint64_t a[2];
            recv_all(a, sizeof a);
            make_frame((int)a[0], (int)a[1]);
            ring_put(a, sizeof a);
            reply_ok();
            continue;
        }
        while (left) { /* straight from the socket into the ring */
            size_t k = left;
            uint8_t *to = ring_space(&k);
            recv_all(to, k);
            __sync_synchronize();
            hdr->head += (uint32_t)k;
            left -= k;
        }
        if (op == KGL_OP_PRESENT) {
            frames++;
            while (frames - hdr->shown > AHEAD) nap();
            reply_ok();
        }
    }
}
