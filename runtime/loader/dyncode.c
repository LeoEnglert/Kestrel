/* Verified dynamic code (KST-220, isolation-abi.md §12): the JIT path.
 *
 * A program that declares a dynamic-code region (kxe MEMORY dyncode_off /
 * dyncode_size) gets it mapped READ+EXEC in its window and filled with int3.
 * The program can never write it: the only writable view is a second mapping
 * of the same memory that is outside every window and belongs to the runtime.
 *
 * kestrel.code.install(dst, src, len) copies len bytes out of the program's
 * memory, verifies them with the same rules as all code (kv_verify_chunk:
 * fuel checks, masked indirect branches, memory forms, branches out only to
 * bundle starts of verified code) and only then writes them into the
 * region. Bundles are installed once (never changed), so code a task may be
 * running is never touched, and JIT code yields like any other code: the
 * cooperative scheduling and the trust model are the same. Big chunks are
 * verified on a helper thread (sched_offload), so no program stops the
 * system. */
#include "loader/loader_impl.h"
#include "verifier/verifier.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct kld_dyncode {
    int fd;
    uint8_t *rw;        /* the runtime's writable view */
    uint32_t off, size; /* window offset and size of the region */
    uint8_t *used;      /* one byte per bundle: installed (or being installed) */
};

int kld_dyncode_map(kld_domain *d)
{
    const kv_kxe_memory *m = &d->k.mem;
    if (!m->dyncode_size) return 0;
    struct kld_dyncode *y = k_xcalloc(1, sizeof *y);
    y->off = m->dyncode_off;
    y->size = m->dyncode_size;
    y->fd = memfd_create("kestrel-dyncode", MFD_CLOEXEC);
    if (y->fd < 0 || ftruncate(y->fd, y->size)) goto fail;
    y->rw = mmap(NULL, y->size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, y->fd, 0);
    if (y->rw == MAP_FAILED) { y->rw = NULL; goto fail; }
    memset(y->rw, 0xCC, y->size); /* int3: uninstalled bundles trap */
    void *p = (void *)(d->base + y->off);
    if (mmap(p, y->size, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, y->fd, 0) != p) goto fail;
    y->used = k_xcalloc(y->size / KV_BUNDLE_SIZE, 1);
    d->dyn = y;
    return 0;
fail:
    if (y->rw) munmap(y->rw, y->size);
    if (y->fd >= 0) close(y->fd);
    free(y);
    return -ENOMEM;
}

void kld_dyncode_free(kld_domain *d)
{
    struct kld_dyncode *y = d->dyn;
    if (!y) return;
    munmap(y->rw, y->size);
    close(y->fd);
    free(y->used);
    free(y);
    d->dyn = NULL;
}

/* A fork child gets its own copy of the parent's installed code. */
void kld_dyncode_clone(kld_domain *c, const kld_domain *d)
{
    if (!c->dyn || !d->dyn || c->dyn->size != d->dyn->size) return;
    memcpy(c->dyn->rw, d->dyn->rw, d->dyn->size);
    memcpy(c->dyn->used, d->dyn->used, d->dyn->size / KV_BUNDLE_SIZE);
}

/* kv_verify_chunk's view of verified code: the static code section and
 * installed bundles (code offsets are window offsets - KV_CODE_OFF). */
typedef struct {
    kld_domain *d;
    uint32_t lo, hi; /* the chunk being checked (window offsets): not yet verified */
} outside_ctx;

static const uint8_t *outside(void *ctx, uint32_t code_off)
{
    outside_ctx *o = ctx;
    kld_domain *d = o->d;
    uint64_t w = (uint64_t)code_off + KV_CODE_OFF;
    const uint8_t *code;
    usize size;
    kv_kxe_code(&d->k, &code, &size);
    if (w + KV_BUNDLE_SIZE <= KV_CODE_OFF + (uint64_t)size) return (const uint8_t *)(d->base + w);
    struct kld_dyncode *y = d->dyn;
    if (w >= y->off && w + KV_BUNDLE_SIZE <= (uint64_t)y->off + y->size && !(w >= o->lo && w < o->hi)) {
        uint32_t b = (uint32_t)(w - y->off) / KV_BUNDLE_SIZE;
        if (y->used[b] == 1) return y->rw + (w - y->off); /* 1 = installed, 2 = in progress */
    }
    return NULL;
}

typedef struct {
    const uint8_t *chunk;
    usize len;
    uint32_t at;
    outside_ctx o;
    kv_result r;
} install_work;

static void install_verify(void *arg)
{
    install_work *w = arg;
    w->r = kv_verify_chunk(w->chunk, w->len, w->at, outside, &w->o);
}

#define OFFLOAD_MIN (64u * 1024u) /* smaller chunks verify in microseconds */

/* kestrel.code.install(dst: window offset, src: pointer, len) -> 0 or -errno */
int64_t kld_api_code_install(kld_domain *d, const uint64_t *a)
{
    struct kld_dyncode *y = d->dyn;
    uint32_t dst = (uint32_t)a[0], src = (uint32_t)a[1], len = (uint32_t)a[2];
    if (!y) return -ENOSYS;
    if (!len || len % KV_BUNDLE_SIZE || dst % KV_BUNDLE_SIZE || dst < y->off ||
        (uint64_t)dst + len > (uint64_t)y->off + y->size)
        return -EINVAL;
    const void *p = kld_mem_ptr(d, src, len);
    if (!p) return -EFAULT;
    uint32_t b0 = (dst - y->off) / KV_BUNDLE_SIZE, nb = len / KV_BUNDLE_SIZE;
    for (uint32_t i = 0; i < nb; i++)
        if (y->used[b0 + i]) return -EEXIST; /* installed code never changes */
    /* our own copy: other tasks of the program may change the source meanwhile */
    uint8_t *chunk = malloc(len);
    if (!chunk) return -ENOMEM;
    memcpy(chunk, p, len);
    memset(y->used + b0, 2, nb);
    install_work w = {chunk, len, dst - KV_CODE_OFF, {d, dst, dst + len}, {KV_OK, 0, 0}};
    if (len >= OFFLOAD_MIN) sched_offload(install_verify, &w);
    else install_verify(&w);
    if (w.r.rule != KV_OK) {
        memset(y->used + b0, 0, nb);
        free(chunk);
        K_WARN("loader", "%s: JIT code at 0x%x rejected: %s at 0x%x (%s)", d->name, dst, kv_rule_name(w.r.rule),
               w.r.offset + KV_CODE_OFF, kv_rule_text(w.r.rule));
        return -EPERM;
    }
    memcpy(y->rw + (dst - y->off), chunk, len);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    memset(y->used + b0, 1, nb);
    free(chunk);
    return 0;
}
