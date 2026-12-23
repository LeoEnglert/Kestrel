/* Loader: verify, map, link and run a .kxe image as a domain (KST-24,
 * KST-101, KST-25). See loader.h for the steps; docs/spec/isolation-abi.md
 * §3.2 (window layout), §8 (slot table, trampolines) and §8.4 (entry) are
 * what this code implements on the runtime side. */
#include "core/seclog.h"
#include "loader/loader_impl.h"
#include "core/gaps.h"
#include "core/paths.h"

#include "core/core.h"
#include "verifier/cache.h"

#include <errno.h>
#include <setjmp.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <pthread.h>

extern const uint8_t kld_slot_entries[]; /* trampoline.S: 8192 x 16 bytes */

/* Owned by the loader; set by kld_runtime_init / kld_set_* before domains run
 * and read on the worker thread only. */
static sched_t *g_sched;
static kld_log_fn g_sink;
static char *g_cache_path;
static bool g_init_done;
/* Every loaded domain, for enumeration (kld_domain_at; the shell's ps/kill).
 * Owned by the loader, worker thread only; a domain unregisters when freed. */
static kld_domain *g_domains[KLD_MAX_WINDOWS];
static int g_next_id = 1;

/* ---- init ------------------------------------------------------------------ */
bool kld_runtime_init(sched_t *s)
{
    __builtin_cpu_init();
    kld_cpu_avx = __builtin_cpu_supports("avx") ? 1 : 0; /* AVX the OS has switched on */
    if (!kld_window_init()) return false;
    g_init_done = true;
    /* the loader serves one scheduler at a time (a new one may be initialised,
     * e.g. one per test) */
    g_sched = s;
    sched_on_fault(s, kld_fault_hook, NULL);
    return true;
}

void kld_set_cache_path(const char *path)
{
    free(g_cache_path);
    g_cache_path = path ? k_xstrdup(path) : NULL;
}

/* The verify-once store (ADR-0011) of this runtime: /system/config/verified/
 * HASH.cache, HASH from the runtime's own file, so a new runtime (a changed
 * verifier) starts a new store and older stores are removed. /system is
 * written by the runtime only (kld_protected_path: no program gets
 * fs:write there), which is what keeps a record from being forged. */
void kld_use_verify_store(void)
{
    int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    kv_sha256 h;
    kv_sha256_init(&h);
    static uint8_t buf[1 << 16];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) kv_sha256_update(&h, buf, (size_t)n);
    close(fd);
    uint8_t dg[32];
    kv_sha256_final(&h, dg);
    char dir[PATH_MAX], name[40], path[PATH_MAX + 48];
    snprintf(dir, sizeof dir, "%s/verified", k_path(KP_CONFIG));
    for (int i = 0; i < 16; i++) snprintf(name + i * 2, 3, "%02x", dg[i]);
    snprintf(name + 32, sizeof name - 32, ".cache");
    if (mkdir(dir, 0700) && errno != EEXIST) return;
    DIR *dd = opendir(dir);
    struct dirent *e;
    while (dd && (e = readdir(dd))) /* stores of other runtimes */
        if (e->d_name[0] != '.' && strcmp(e->d_name, name)) unlinkat(dirfd(dd), e->d_name, 0);
    if (dd) closedir(dd);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    kld_set_cache_path(path);
    K_INFO("loader", "verify-once store %s", path);
}

const char *kld_verify_store_path(void) { return g_cache_path; }

/* hash, look up, else verify (outside the lock: programs verify in
 * parallel) and record; the store is opened under a lock, so parallel
 * writers never break its chain */
static pthread_mutex_t g_store_mu = PTHREAD_MUTEX_INITIALIZER;

kv_result kld_verify_with_store(const char *path, const uint8_t *file, size_t size, bool *cached)
{
    *cached = false;
    if (!path) return kv_verify_cached(NULL, file, size, cached);
    uint8_t dg[32];
    kv_sha256_digest(file, size, dg);
    kv_vrecord rec;
    pthread_mutex_lock(&g_store_mu);
    kv_cache *c = kv_cache_open(path);
    if (!c) K_WARN("loader", "verify-once store '%s' unusable; verifying without it", path);
    bool hit = c && kv_cache_lookup(c, dg, KV_VERIFIER_VERSION, &rec);
    if (c) kv_cache_close(c);
    pthread_mutex_unlock(&g_store_mu);
    if (hit) { *cached = true; return (kv_result){KV_OK, 0, 0}; }
    kv_result r = kv_verify_image(file, size, &rec);
    if (r.rule == KV_OK) {
        pthread_mutex_lock(&g_store_mu);  /* the record, for the next start */
        if ((c = kv_cache_open(path))) kv_cache_put(c, &rec), kv_cache_close(c);
        pthread_mutex_unlock(&g_store_mu);
    }
    return r;
}

void kld_set_log_sink(kld_log_fn fn) { g_sink = fn; }

static void default_sink(const kld_domain *d, int level, const char *msg)
{
    k_log((k_log_level)level, d->name, "%s", msg);
}

void kld_set_log_sink_call(kld_domain *d, int level, const char *msg)
{
    if (g_sink) g_sink(d, level, msg);
    else default_sink(d, level, msg);
}

/* ---- helpers ----------------------------------------------------------------- */
static const char *manifest_string(const kv_kxe *k, const char *key)
{
    for (uint32_t i = 0; i < k->n_manifest; i++) {
        kv_kxe_manifest m;
        if (kv_kxe_get_manifest(k, i, &m).err != KV_KXE_OK || m.kind != KV_KXE_MAN_METADATA) continue;
        const char *a, *b;
        if (kv_kxe_string(k, m.a, &a).err != KV_KXE_OK || kv_kxe_string(k, m.b, &b).err != KV_KXE_OK) continue;
        if (!strcmp(a, key)) return b;
    }
    return NULL;
}

static void file_stem(const char *path, char *out, usize n)
{
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    snprintf(out, n, "%.*s", (int)n - 1, base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

/* ---- images: one copy per program file ---------------------------------------- */
#define RO_NONE UINT64_MAX
struct kld_image {
    int refs;
    uint8_t *file;          /* mmap'd, size bytes */
    usize size, map_size;
    kv_kxe k;
    bool parsed, prepared, released;
    int ro_fd;              /* sealed memfd: the read-only sections, page aligned */
    uint64_t *ro_off;       /* per section: its offset in ro_fd, or RO_NONE */
    bool keyed;
    struct stat id;
    struct kld_image *next;
    bool ident;             /* signature checked: */
    int sig;                /* kv_kxe_publisher's answer */
    char signer[17];
};
static kld_image *g_images; /* the keyed ones, touched on the scheduler's thread */

static kld_image *image_alloc(usize n)
{
    kld_image *im = calloc(1, sizeof *im);
    if (!im) return NULL;
    im->map_size = (n + KLD_PAGE - 1) & ~(usize)(KLD_PAGE - 1);
    if (!im->map_size) im->map_size = KLD_PAGE;
    im->file = mmap(NULL, im->map_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (im->file == MAP_FAILED) { free(im); return NULL; }
    im->size = n;
    im->refs = 1;
    im->ro_fd = -1;
    return im;
}

kld_image *kld_image_copy(const uint8_t *bytes, usize n)
{
    kld_image *im = image_alloc(n);
    if (im && n) memcpy(im->file, bytes, n);
    return im;
}

kld_image *kld_image_read(const char *path, int *err)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { *err = -errno; if (fd >= 0) close(fd); return NULL; }
    kld_image *im = image_alloc((usize)st.st_size);
    if (!im) { *err = -ENOMEM; close(fd); return NULL; }
    usize got = 0;
    while (got < im->size) {
        ssize_t r = read(fd, im->file + got, im->size - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (usize)r;
    }
    close(fd);
    if (got != im->size) { *err = -EIO; kld_image_unref(im); return NULL; } /* it changed while read */
    return im;
}

const uint8_t *kld_image_bytes(const kld_image *im, usize *n) { *n = im->size; return im->file; }
kld_image *kld_image_ref(kld_image *im) { im->refs++; return im; }

void kld_image_unref(kld_image *im)
{
    if (!im || --im->refs > 0) return;
    for (kld_image **p = &g_images; *p; p = &(*p)->next)
        if (*p == im) { *p = im->next; break; }
    if (im->ro_fd >= 0) close(im->ro_fd);
    free(im->ro_off);
    munmap(im->file, im->map_size);
    free(im);
}

static bool same_id(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

kld_image *kld_image_find(const struct stat *id)
{
    for (kld_image *im = g_images; im; im = im->next)
        if (same_id(&im->id, id)) return im;
    return NULL;
}

void kld_image_key(kld_image *im, const struct stat *id)
{
    if (im->keyed) return;
    im->id = *id;
    im->keyed = true;
    im->next = g_images;
    g_images = im;
}

static usize sect_pages(const kv_kxe_section *s)
{
    return ((s->mem_size ? s->mem_size : s->size) + KLD_PAGE - 1) & ~(usize)(KLD_PAGE - 1);
}

int kld_image_prepare(kld_image *im, bool release)
{
    if (!im->parsed) {
        if (kv_kxe_parse(im->file, im->size, &im->k).err) return -EINVAL;
        im->parsed = true;
    }
    if (!im->prepared) {
        uint32_t n = im->k.section_count;
        uint64_t total = 0;
        im->ro_off = malloc((n ? n : 1) * sizeof *im->ro_off);
        if (!im->ro_off) return -ENOMEM;
        for (uint32_t i = 0; i < n; i++) {
            kv_kxe_section s;
            kv_kxe_get_section(&im->k, i, &s);
            im->ro_off[i] = RO_NONE;
            if (!s.win_off || (s.flags & KV_KXE_SECT_W)) continue;
            im->ro_off[i] = total;
            total += sect_pages(&s);
        }
        if (total) {
            int fd = memfd_create("kxe", MFD_CLOEXEC | MFD_ALLOW_SEALING);
            if (fd < 0 || ftruncate(fd, (off_t)total)) goto fail_fd;
            for (uint32_t i = 0; i < n; i++) {
                if (im->ro_off[i] == RO_NONE) continue;
                kv_kxe_section s;
                kv_kxe_get_section(&im->k, i, &s);
                usize pages = sect_pages(&s), done = 0;
                while (done < s.size) {
                    ssize_t w = pwrite(fd, im->file + s.offset + done, s.size - done, (off_t)(im->ro_off[i] + done));
                    if (w <= 0) goto fail_fd;
                    done += (usize)w;
                }
                if (s.type == KV_KXE_CODE && pages > s.size) { /* int3 to the page end */
                    uint8_t cc[KLD_PAGE];
                    memset(cc, 0xCC, sizeof cc);
                    if (pwrite(fd, cc, pages - s.size, (off_t)(im->ro_off[i] + s.size)) != (ssize_t)(pages - s.size)) goto fail_fd;
                }
            }
            /* nobody writes it again, not even the runtime */
            if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL)) goto fail_fd;
            im->ro_fd = fd;
            if (0) {
            fail_fd:
                if (fd >= 0) close(fd);
                free(im->ro_off);
                im->ro_off = NULL;
                return -ENOMEM;
            }
        }
        im->prepared = true;
    }
    if (release && !im->released) { /* the shared copy is the one used: the file's goes back */
        for (uint32_t i = 0; i < im->k.section_count; i++) {
            if (im->ro_off[i] == RO_NONE) continue;
            kv_kxe_section s;
            kv_kxe_get_section(&im->k, i, &s);
            uint64_t a = (s.offset + KLD_PAGE - 1) & ~(uint64_t)(KLD_PAGE - 1), b = (s.offset + s.size) & ~(uint64_t)(KLD_PAGE - 1);
            if (b > a) madvise(im->file + a, b - a, MADV_DONTNEED);
        }
        im->released = true;
    }
    return 0;
}

/* sha-256 of the domain's file, also when its code was given back (read
 * from the shared copy) */
void kld_domain_hash(const kld_domain *d, char hex[65])
{
    if (!d->img) { kld_image_hash(d->file, d->file_size, hex); return; }
    kld_image_hex(d->img, hex);
}

int kld_image_signature(kld_image *im, char signer[17])
{
    if (!im->ident) {
        im->signer[0] = 0;
        im->sig = 0;
        kv_kxe k;
        if (kv_kxe_parse(im->file, im->size, &k).err == KV_KXE_OK) im->sig = kv_kxe_publisher(&k, im->signer);
        im->ident = true;
    }
    memcpy(signer, im->signer, 17);
    return im->sig;
}

void kld_image_hex(const kld_image *im, char hex[65])
{
    if (!im->released) { kld_image_hash(im->file, im->size, hex); return; }
    kv_sha256 h;
    kv_sha256_init(&h);
    uint64_t pos = 0;
    uint8_t buf[65536];
    while (pos < im->size) {
        uint64_t end = im->size;
        int from = -1;
        for (uint32_t i = 0; i < im->k.section_count; i++) { /* a given-back range at pos, or the next one */
            if (im->ro_off[i] == RO_NONE) continue;
            kv_kxe_section s;
            kv_kxe_get_section(&im->k, i, &s);
            uint64_t a = (s.offset + KLD_PAGE - 1) & ~(uint64_t)(KLD_PAGE - 1), b = (s.offset + s.size) & ~(uint64_t)(KLD_PAGE - 1);
            if (b <= a) continue;
            if (pos >= a && pos < b) { end = b; from = (int)i; break; }
            if (a > pos && a < end) end = a;
        }
        if (from < 0) { kv_sha256_update(&h, im->file + pos, end - pos); pos = end; continue; }
        kv_kxe_section s;
        kv_kxe_get_section(&im->k, (uint32_t)from, &s);
        while (pos < end) {
            usize n = end - pos < sizeof buf ? (usize)(end - pos) : sizeof buf;
            if (pread(im->ro_fd, buf, n, (off_t)(im->ro_off[from] + (pos - s.offset))) != (ssize_t)n) memset(buf, 0, n);
            kv_sha256_update(&h, buf, n);
            pos += n;
        }
    }
    uint8_t dg[32];
    kv_sha256_final(&h, dg);
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) hex[2 * i] = H[dg[i] >> 4], hex[2 * i + 1] = H[dg[i] & 15];
    hex[64] = 0;
}

static int map_fixed(uintptr_t addr, usize len, int prot)
{
    void *p = mmap((void *)addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    return p == (void *)addr ? 0 : -ENOMEM;
}

/* Window layout (isolation-abi.md §3.2). */
static int map_window(kld_domain *d)
{
    uint8_t *B = (uint8_t *)d->base;
    const kv_kxe *k = &d->k;
    int rc;
    /* slot table: written once, then read-only for everyone */
    if ((rc = map_fixed(d->base, KV_SLOT_TABLE_SIZE, PROT_READ | PROT_WRITE))) return rc;
    uint64_t *slots = (uint64_t *)B;
    for (uint32_t i = 0; i < KV_SLOT_TABLE_SIZE / 8; i++) slots[i] = (uint64_t)(uintptr_t)(kld_slot_entries + 16 * i);
    if (mprotect(B, KV_SLOT_TABLE_SIZE, PROT_READ)) return -ENOMEM;
    /* loadable sections */
    for (uint32_t i = 0; i < k->section_count; i++) {
        kv_kxe_section s;
        kv_kxe_get_section(k, i, &s);
        if (!s.win_off) continue;
        usize pages = sect_pages(&s);
        uint8_t *p = B + s.win_off;
        int prot = PROT_READ | ((s.flags & KV_KXE_SECT_W) ? PROT_WRITE : 0) | (s.type == KV_KXE_CODE ? PROT_EXEC : 0);
        const kld_image *im = d->img;
        if (im && im->ro_fd >= 0 && im->ro_off[i] != RO_NONE) { /* the one shared copy */
            if (mmap(p, pages, prot, MAP_SHARED | MAP_FIXED, im->ro_fd, (off_t)im->ro_off[i]) != p) return -ENOMEM;
            continue;
        }
        if ((rc = map_fixed((uintptr_t)p, pages, PROT_READ | PROT_WRITE))) return rc;
        if (s.size) memcpy(p, k->file + s.offset, s.size);
        if (s.type == KV_KXE_CODE) memset(p + s.size, 0xCC, pages - s.size); /* int3 to the page end */
        if (mprotect(p, pages, prot)) return -ENOMEM;
    }
    /* heap / linear memory: heap_initial bytes RW, the rest of heap_max stays
     * PROT_NONE until kestrel.mem.grow */
    if (k->mem.heap_initial) {
        if ((rc = map_fixed(d->base + k->mem.heap_off, (k->mem.heap_initial + KLD_PAGE - 1) & ~(usize)(KLD_PAGE - 1),
                           PROT_READ | PROT_WRITE))) return rc;
    }
    d->heap_cur = k->mem.heap_initial;
    d->stack_next = k->mem.stack_area_off;
    if ((rc = kld_dyncode_map(d))) return rc;
    d->mapped = true;
    return 0;
}

/* Link the imports (ADR-0006): the runtime's table decides signature and
 * capability; an ungranted import stays unlinked (its calls return -EACCES). */
static int link_imports(kld_domain *d, char *err, size_t errsize)
{
    const kv_kxe *k = &d->k;
    for (uint32_t i = 0; i < k->section_count; i++) { /* the function table, for env.invoke_* */
        kv_kxe_section s;
        kv_kxe_get_section(k, i, &s);
        if (s.type == KV_KXE_FUNCTABLE) { d->functable_off = s.win_off; d->functable_size = (uint32_t)s.size; }
    }
    d->imports = k_xcalloc(k->n_imports ? k->n_imports : 1, sizeof *d->imports);
    for (uint32_t i = 0; i < k->n_imports; i++) {
        kv_kxe_import imp;
        const char *mod, *name, *sig;
        if (kv_kxe_get_import(k, i, &imp).err != KV_KXE_OK || kv_kxe_string(k, imp.module, &mod).err != KV_KXE_OK ||
            kv_kxe_string(k, imp.name, &name).err != KV_KXE_OK || kv_kxe_string(k, imp.sig, &sig).err != KV_KXE_OK) {
            snprintf(err, errsize, "import %u: bad entry", i);
            return -EINVAL;
        }
        d->imports[i].sig = sig;
        bool sig_ok;
        const krt_api *api = kld_api_lookup(mod, name, sig, &sig_ok);
        if (!api) {
            if (imp.flags & KV_KXE_IMP_OPTIONAL) {
                d->imports[i].optional = true; /* -ENOSYS stub */
                d->imports[i].mod = mod, d->imports[i].name = name;
                continue;
            }
            k_gap("import", d->name, "%s.%s (the program cannot start)", mod, name);
            snprintf(err, errsize, "import %s.%s is not part of the runtime API", mod, name);
            return -ENOSYS;
        }
        if (!sig_ok) {
            snprintf(err, errsize, "import %s.%s has signature %s, the runtime API provides %s", mod, name, sig, api->sig);
            return -EINVAL;
        }
        if (api->cap && !(d->grants.caps & api->cap)) {
            K_DEBUG("loader", "domain '%s': %s.%s not granted", d->name, mod, name);
            d->imports[i].denied = api;
            continue;
        }
        d->imports[i].api = api;
    }
    return 0;
}

/* ---- load ---------------------------------------------------------------------- */
static kld_domain *load_common(kld_domain *d, const kld_opts *opts, char *err, size_t errsize)
{
    kld_opts o = opts ? *opts : (kld_opts){0};
    if (!opts) o.auto_release = true;
    d->auto_release = o.auto_release;
    if (!o.grants) o.grants = "log,time";

    /* name: manifest, else file stem */
    const char *mn = manifest_string(&d->k, "name");
    if (o.name) snprintf(d->name, sizeof d->name, "%.*s", (int)sizeof d->name - 1, o.name);
    else if (mn) snprintf(d->name, sizeof d->name, "%.*s", (int)sizeof d->name - 1, mn);
    else if (d->path[0]) file_stem(d->path, d->name, sizeof d->name);
    else snprintf(d->name, sizeof d->name, "domain");
    if (!*d->name) snprintf(d->name, sizeof d->name, "domain");
    /* threads (KST-194): per-task globals block, at most half a stack */
    /* native programs (kestrel-cc, KST-88): pointers are window offsets */
    const char *pm = manifest_string(&d->k, "kestrel.pointers");
    d->native_ptrs = pm && !strcmp(pm, "window");
    const char *tb = manifest_string(&d->k, "wasm.thread_block");
    if (tb) {
        unsigned long v = strtoul(tb, NULL, 10);
        if (v > 65536 || v >= d->k.mem.stack_size / 2) { snprintf(err, errsize, "%s: thread block of %lu bytes is too large", d->name, v); return false; }
        d->thread_block = (uint32_t)v;
    }

    /* verify (ADR-0011: cached by sha-256 when a store is given) */
    const char *cache = o.cache_path ? o.cache_path : g_cache_path;
    bool cached = false;
    kv_result vr = { .rule = KV_OK };
    if (o.verified) cached = true;
    else vr = kld_verify_with_store(cache, d->file, d->file_size, &cached);
    if (vr.rule != KV_OK) {
        if (vr.rule == KV_R_CONTAINER)
            snprintf(err, errsize, "verifier: container rejected: %s at offset %u", kv_kxe_err_name((kv_kxe_err)vr.index), vr.offset);
        else
            snprintf(err, errsize, "verifier: rejected: %s at code offset %u", kv_rule_name(vr.rule), vr.offset);
        return NULL;
    }
    d->cached = cached;
    if (!o.verified) /* else the launcher has said it */
        K_INFO("loader", "verified %s%s (%zu bytes)", d->path[0] ? d->path : d->name, cached ? " [cached]" : "", d->file_size);

    /* grants */
    char data_dir[PATH_MAX];
    if (!o.data_dir && kld_data_dir_path(d->name, data_dir, sizeof data_dir) == 0) o.data_dir = data_dir;
    int rc = kld_grants_parse(&d->grants, o.grants, o.data_dir, err, errsize);
    if (rc) return NULL;
    char kp[PATH_MAX];
    if (o.data_dir && k_path_from_host(o.data_dir, kp, sizeof kp)) d->data_kpath = k_xstrdup(kp);
    if (o.cwd) d->cwd = k_xstrdup(o.cwd);
    else d->cwd = k_xstrdup(d->data_kpath && (d->grants.caps & (KLD_CAP_FS_READ | KLD_CAP_FS_WRITE)) ? d->data_kpath : "/");

    /* window */
    d->base = kld_window_alloc();
    if (!d->base) {
        snprintf(err, errsize, "no free window (%zu domains loaded)", kld_window_capacity());
        return NULL;
    }
    if (d->img && (rc = kld_image_prepare(d->img, false))) { snprintf(err, errsize, "preparing the image failed: %s", strerror(-rc)); goto fail_window; }
    if ((rc = map_window(d))) { snprintf(err, errsize, "mapping the window failed: %s", strerror(-rc)); goto fail_window; }
    if (link_imports(d, err, errsize)) goto fail_window;
    d->sd = sched_domain_create(g_sched, d->base);
    sched_domain_set_ud(d->sd, d);
    d->state = KLD_LOADED;
    K_DEBUG("loader", "domain '%s' mapped at %#lx: %u imports, heap %#x+%#x", d->name, (unsigned long)d->base,
            d->k.n_imports, d->k.mem.heap_off, d->k.mem.heap_initial);
    return d;
fail_window:
    kld_window_release(d->base);
    d->base = 0;
    return NULL;
}

static kld_domain *domain_new(void)
{
    kld_domain *d = K_NEW(kld_domain);
    sched_waitq_init(&d->done_wq);
    d->sched = g_sched;
    d->state = KLD_LOADED;
    d->id = g_next_id++;
    for (int i = 0; i < (int)KLD_MAX_WINDOWS; i++)
        if (!g_domains[i]) { g_domains[i] = d; break; }
    return d;
}

int kld_domain_id(const kld_domain *d) { return d->id; }

kld_domain *kld_domain_at(int i)
{
    return i >= 0 && i < (int)KLD_MAX_WINDOWS ? g_domains[i] : NULL;
}

bool kld_domain_kill(kld_domain *d)
{
    if (!d->started || d->finished || !d->sd) return false;
    d->kill_requested = true;
    sched_domain_kill(d->sd);
    return true;
}

static kld_domain *load_shared(kld_image *im, const char *path, const kld_opts *opts, char *err, size_t errsize)
{
    if (err && errsize) err[0] = 0;
    kld_domain *d = domain_new();
    if (path) snprintf(d->path, sizeof d->path, "%s", path);
    d->img = kld_image_ref(im);
    d->file = im->file;
    d->file_size = im->size;
    if (im->parsed) d->k = im->k;
    else {
        kv_kxe_result kr = kv_kxe_parse(d->file, d->file_size, &d->k);
        if (kr.err) {
            snprintf(err, errsize, "not a .kxe image: %s at offset %llu", kv_kxe_err_name(kr.err), (unsigned long long)kr.offset);
            kld_domain_free(d);
            return NULL;
        }
    }
    if (!load_common(d, opts, err, errsize)) { kld_domain_free(d); return NULL; }
    return d;
}

kld_domain *kld_load_shared(kld_image *im, const kld_opts *opts, char *err, size_t errsize)
{
    return load_shared(im, NULL, opts, err, errsize);
}

kld_domain *kld_load_image(const uint8_t *bytes, usize size, const kld_opts *opts, char *err, size_t errsize)
{
    kld_image *im = kld_image_copy(bytes, size);
    if (!im) { snprintf(err, errsize, "out of memory"); return NULL; }
    kld_domain *d = kld_load_shared(im, opts, err, errsize);
    kld_image_unref(im);
    return d;
}

kld_domain *kld_load_file(const char *path, const kld_opts *opts, char *err, size_t errsize)
{
    int e = 0;
    kld_image *im = kld_image_read(path, &e);
    if (!im) { snprintf(err, errsize, "cannot read %s: %s", path, strerror(-e)); return NULL; }
    kld_domain *d = load_shared(im, path, opts, err, errsize);
    kld_image_unref(im);
    return d;
}

/* ---- run ----------------------------------------------------------------------- */
int kld_stack_alloc(kld_domain *d, uintptr_t *top)
{
    const kv_kxe *k = &d->k;
    uint64_t off = d->stack_next, guard = k->mem.stack_guard, size = k->mem.stack_size;
    if (off + guard + size > (uint64_t)k->mem.stack_area_off + k->mem.stack_area_size) return -ENOMEM;
    if (map_fixed(d->base + off + guard, size, PROT_READ | PROT_WRITE)) return -ENOMEM;
    d->stack_next = off + guard + size;
    *top = d->base + off + guard + size;
    return 0;
}

/* Ends the calling task on behalf of the domain: the program returned
 * (slot 0), trapped (slot 1) or hit an unused slot. Called from the
 * trampoline on the task's private runtime stack. */
/* A runtime->domain call in progress (kld_call_domain), innermost first. */
typedef struct kld_nest {
    jmp_buf jb;
    uint64_t rax, xmm0;
    struct kld_nest *up;
    /* the outer runtime call's state, restored when the nested call ends */
    uint64_t *dom_rsp, *private_top;
    uintptr_t resume;
    k_tcb *call_tcb;
    const char *call_sig;
} kld_nest;

#define KLD_NEST_STACK_MIN (128u * 1024u) /* private stack an inner runtime call may need */

K_NORETURN void kld_slot_end(k_tcb *tcb, uint32_t slot, uint64_t value, uint64_t fvalue) /* trampoline.S */
{
    kld_nest *n = tcb->nest;
    if (slot == 0 && n) { /* a nested call returned */
        n->rax = value;
        n->xmm0 = fvalue;
        longjmp(n->jb, 1);
    }
    kld_domain *d = tcb->domain ? sched_domain_get_ud(tcb->domain) : NULL;
    if (slot == 0) {
        if (d && !kld_thread_is_main(d)) { /* a thread returned: only it ends */
            kld_thread_end(d);
            sched_exit();
        }
        if (d) { d->state = KLD_EXITED; d->exit_code = (int)(int32_t)value; }
        if (d && kld_thread_count(d)) sched_domain_kill(d->sd); /* main returned: the other threads stop */
    } else {
        if (d) {
            d->state = KLD_TRAPPED;
            d->exit_code = slot == 1 ? -EFAULT : -EPROTO;
        }
        if (d) sched_domain_kill(d->sd); /* nothing of it runs again */
    }
    sched_exit();
}

/* Is [addr, addr + len) inside one of the domain's mapped task stacks? (The
 * stack area holds guard + stack pairs, see stack_alloc.) */
static bool stack_readable(const kld_domain *d, uintptr_t addr, usize len)
{
    return kld_stack_contains(d, addr, len);
}

bool kld_stack_contains(const kld_domain *d, uintptr_t addr, usize len)
{
    const kv_kxe *k = &d->k;
    uint64_t unit = (uint64_t)k->mem.stack_guard + k->mem.stack_size;
    if (addr < d->base + k->mem.stack_area_off || !unit) return false;
    uint64_t off = addr - d->base - k->mem.stack_area_off, end = off + len;
    uint64_t in = off % unit;
    return end <= d->stack_next - k->mem.stack_area_off && in >= k->mem.stack_guard && in + len <= unit;
}

static bool is_float_letter(char c) { return c == 'f' || c == 'd'; }

/* The parameters of a runtime call in order, by the import's signature:
 * integers from rdi..r9, floats from xmm0..7, the rest ("extras", numbered
 * in order) at [caller rsp - 24 - 8k] (isolation-abi.md 6; call_args_ex).
 * Extras are read only from the task's own stack. */
static bool gather_args(const kld_domain *d, const k_tcb *tcb, const char *sig, const uint64_t *regs,
                        const uint64_t *fregs, uint64_t *out)
{
    const char *p = strchr(sig, ':');
    p = p ? p + 1 : "";
    usize n = strlen(p), ni = 0, nf = 0, nx = 0;
    if (n > KLD_MAX_ARGS) return false;
    uintptr_t rsp = (uintptr_t)tcb->dom_rsp;
    for (usize i = 0; i < n; i++) {
        if (is_float_letter(p[i]) ? nf < 8 : ni < 6) {
            out[i] = is_float_letter(p[i]) ? fregs[nf++] : regs[ni++];
            continue;
        }
        /* the Isolator stores them below its return address; native code
         * (kestrel-cc) by the SysV ABI above it: from the caller's rsp up */
        uintptr_t at = d->native_ptrs ? rsp + 8 * nx++ : rsp - 24 - 8 * nx++;
        if (!stack_readable(d, at, 8)) return false;
        memcpy(&out[i], (const void *)at, 8);
    }
    for (usize i = n; i < 6; i++) out[i] = regs[i]; /* keep the registers for tolerant callees */
    return true;
}

/* A 32-bit argument's upper register half is whatever the program left
 * there. By the runtime API's own signature: 'i' becomes a sign-extended
 * int32, 'p' (an offset into the domain's memory) a zero-extended uint32,
 * so no API sees stale bits (KST-160). */
static void normalize_args(const char *api_sig, uint64_t *args)
{
    const char *p = strchr(api_sig, ':');
    p = p ? p + 1 : "";
    for (usize i = 0; p[i] && i < KLD_MAX_ARGS; i++) {
        if (p[i] == 'i') args[i] = (uint64_t)(int64_t)(int32_t)args[i];
        else if (p[i] == 'p') args[i] = (uint32_t)args[i];
    }
}

int kld_call_domain(kld_domain *d, k_tcb *tcb, uint32_t code_off, const char *psig, const uint64_t *args, uint64_t *res,
                    uint64_t *fres)
{
    usize n = strlen(psig);
    if (n > KLD_MAX_ARGS) return -E2BIG;
    if ((uint64_t)KV_CODE_OFF + code_off >= d->k.code_end_win) return -EFAULT;
    /* the inner runtime calls need private stack below this frame */
    uintptr_t sp;
    __asm__ volatile("mov %%rsp, %0" : "=r"(sp));
    if (sp - (uintptr_t)tcb->private_map < KLD_NEST_STACK_MIN) return -ELOOP;
    /* registers and extras, as the isolator passes them */
    uint64_t regs[6] = {0}, fregs[8] = {0}, extra[KLD_MAX_ARGS];
    usize ni = 0, nf = 0, nx = 0;
    for (usize i = 0; i < n; i++) {
        if (is_float_letter(psig[i]) && nf < 8) fregs[nf++] = args[i];
        else if (!is_float_letter(psig[i]) && ni < 6) regs[ni++] = args[i];
        else extra[nx++] = args[i];
    }
    /* the domain stack below the caller's frame and its extras */
    uintptr_t top = ((uintptr_t)tcb->dom_rsp - 24 - 8 * KLD_MAX_ARGS - 64) & ~(uintptr_t)15;
    uintptr_t lo = top - 24 - 8 * (nx ? nx : 1);
    /* native code (SysV ABI) finds them above its return address, the
     * Isolator below it; top leaves room for them up to dom_rsp */
    uintptr_t hi = d->native_ptrs ? top + 8 * nx : top;
    if (!stack_readable(d, lo, hi - lo)) return -EFAULT;
    *(uint64_t *)(top - 8) = d->base + KV_CODE_OFF; /* bundle 0: RETURN */
    for (usize k = 0; k < nx; k++)
        *(uint64_t *)(d->native_ptrs ? top + 8 * k : top - 24 - 8 * k) = extra[k];

    kld_nest nest = {.up = tcb->nest, .dom_rsp = tcb->dom_rsp, .private_top = tcb->private_top, .resume = tcb->resume,
                     .call_tcb = d->call_tcb, .call_sig = d->call_sig};
    uintptr_t entry = d->base + KV_CODE_OFF + (code_off & ~(uint32_t)(KV_BUNDLE_SIZE - 1));
    tcb->nest = &nest;
    tcb->private_top = (uint64_t *)((sp - 256) & ~(uintptr_t)15);
    uint64_t *rsp = (uint64_t *)(top - 8);
    int r = setjmp(nest.jb);
    if (r == 0) kld_domain_jump(tcb, entry, rsp, regs, fregs);
    tcb->nest = nest.up;
    tcb->private_top = nest.private_top;
    tcb->dom_rsp = nest.dom_rsp;
    tcb->resume = nest.resume;
    d->call_tcb = nest.call_tcb;
    d->call_sig = nest.call_sig;
    if (r == 2) return 1;
    *res = nest.rax;
    *fres = nest.xmm0;
    return 0;
}

bool kld_unwind(k_tcb *tcb)
{
    kld_nest *n = tcb->nest;
    if (!n) return false;
    longjmp(n->jb, 2);
}

int64_t kld_slot_dispatch(k_tcb *tcb, uint32_t slot, const uint64_t *args, const uint64_t *fargs)
{
    kld_domain *d = tcb->domain ? sched_domain_get_ud(tcb->domain) : NULL;
    if (!d) return -EFAULT;
    if (slot < KV_SLOT_FIRST_IMPORT) kld_slot_end(tcb, slot, 0, 0);
    uint32_t i = slot - KV_SLOT_FIRST_IMPORT;
    if (i >= d->k.n_imports) kld_slot_end(tcb, slot, 0, 0);
    const kld_imp *imp = &d->imports[i];
    if (!imp->api && imp->denied && !(d->denied_told & imp->denied->cap))
        K_INFO("loader", "%s calls %s.%s (%lld, %lld, %lld)", d->name, imp->denied->module, imp->denied->name,
               (long long)args[0], (long long)args[1], (long long)args[2]);
    if (!imp->api && !(imp->denied && kld_request_permission(d, imp->denied->cap))) {
        if (imp->optional && imp->mod) k_gap("import", d->name, "%s.%s (optional, called)", imp->mod, imp->name);
        return imp->optional ? -ENOSYS : -EACCES; /* (allowed: linked now, the call goes on) */
    }
    uint64_t wide[KLD_MAX_ARGS];
    const char *sig = imp->sig;
    if (!gather_args(d, tcb, sig, args, fargs, wide)) return -EFAULT;
    normalize_args(imp->api->sig, wide);
    args = wide;
    d->call_tcb = tcb;
    d->call_sig = sig;
    static int trace = -1; /* KESTREL_TRACE=1: log every runtime call (porting aid) */
    if (trace < 0) trace = getenv("KESTREL_TRACE") != NULL;
    if (trace)
        fprintf(stderr, "[trace] %s/%x %s.%s(%#llx, %#llx, %#llx, %#llx)\n", d->name, (unsigned)((uintptr_t)tcb >> 4 & 0xfffff),
                imp->api->module, imp->api->name,
                (unsigned long long)args[0], (unsigned long long)args[1], (unsigned long long)args[2], (unsigned long long)args[3]);
    int64_t r = imp->api->fn(d, args);
    if ((r == 52 || r == 58) && kld_wasi_is_stub(imp->api->fn)) /* WASI's ENOSYS / ENOTSUP: a stub */
        k_gap("call", d->name, "%s.%s", imp->api->module, imp->api->name);
    if (trace) fprintf(stderr, "[trace]   %s/%x -> %lld\n", d->name, (unsigned)((uintptr_t)tcb >> 4 & 0xfffff), (long long)r);
    sched_exit_if_killed(); /* killed while in the call: never back into domain code */
    return r;
}

/* Runtime-side task that waits for the program and releases the window. */
static void (*g_end_hooks[4])(kld_domain *);
static usize g_end_hooks_n;

void kld_on_domain_end(void (*fn)(kld_domain *d))
{
    if (g_end_hooks_n < K_ARRAY_LEN(g_end_hooks)) g_end_hooks[g_end_hooks_n++] = fn;
}

static void reaper_fn(void *arg)
{
    kld_domain *d = arg;
    int st = sched_join(d->task);
    if (d->thr) { /* threads: none of them may outlive the domain's memory and files */
        sched_domain_kill(d->sd);
        while (sched_domain_live(d->sd)) sched_sleep_ms(1);
    }
    kld_files_close_all(d);
    kld_children_release(d);
    for (usize i = 0; i < g_end_hooks_n; i++) g_end_hooks[i](d);
    kld_state state = d->state;
    if (st == -EFAULT && state == KLD_RUNNING) { /* killed by the scheduler without our hook */
        kld_domain_mark_killed(d, -EFAULT);
        state = KLD_KILLED;
    }
    if (d->kill_requested) {
        state = KLD_KILLED;
        d->exit_code = KLD_EXIT_KILLED; /* ended on request (Ctrl+C, kill): 128 + SIGINT, as on Unix */
    }
    char why[512];
    switch (state) {
    case KLD_EXITED:
        K_INFO("loader", "domain '%s' exited with code %d", d->name, d->exit_code);
        break;
    case KLD_KILLED:
        kld_fault_describe(d, why, sizeof why);
        K_WARN("loader", "domain '%s' %s", d->name, d->kill_requested ? "killed by request (kill)" : why);
        if (!d->kill_requested && (d->fault_sig == SIGSEGV || d->fault_sig == SIGBUS)) /* the isolation held */
            k_seclog(K_SEC_FAILURE, "Isolation", d->name, "stopped: it tried to use memory that is not its own (%s)", why);
        break;
    default:
        K_WARN("loader", "domain '%s' ended by a trap (exit code %d)", d->name, d->exit_code);
        break;
    }
    d->finished = true;
    if (d->auto_release) kld_domain_release(d);
    sched_wake_all(&d->done_wq);
}

static int start_common(kld_domain *d, const char *export);

static void set_argv(kld_domain *d, int argc, const char *const *argv)
{
    for (int i = 0; i < d->argc; i++) free(d->argv[i]);
    free(d->argv);
    d->argc = argc;
    d->argv = k_xcalloc(argc ? (usize)argc : 1, sizeof *d->argv);
    for (int i = 0; i < argc; i++) d->argv[i] = k_xstrdup(argv[i]);
}

int kld_domain_start_argv(kld_domain *d, const char *export, int argc, const char *const *argv)
{
    if (!d->mapped) return -EINVAL;
    if (d->started) return -EAGAIN;
    const char *def[1] = { d->name };
    set_argv(d, argc > 0 ? argc : 1, argc > 0 ? argv : def);
    return start_common(d, export);
}

int kld_domain_start(kld_domain *d, const char *export)
{
    if (!d->mapped) return -EINVAL;
    if (d->started) return -EAGAIN;
    const char *def[1] = { d->name };
    set_argv(d, 1, def);
    return start_common(d, export);
}

static int start_common(kld_domain *d, const char *export)
{
    if (d->started) return -EAGAIN;
    uint32_t code_off = 0;
    if (!export) {
        if (d->k.entry_export == 0xffffffffu) return -ENOENT;
        kv_kxe_export e;
        if (kv_kxe_get_export(&d->k, d->k.entry_export, &e).err != KV_KXE_OK) return -ENOENT;
        code_off = e.code_off;
    } else {
        uint32_t i;
        for (i = 0; i < d->k.n_exports; i++) {
            kv_kxe_export e;
            const char *name;
            if (kv_kxe_get_export(&d->k, i, &e).err != KV_KXE_OK || kv_kxe_string(&d->k, e.name, &name).err != KV_KXE_OK)
                continue;
            if (!strcmp(name, export)) { code_off = e.code_off; break; }
        }
        if (i == d->k.n_exports) return -ENOENT;
    }
    if (!d->files[0].used) kld_domain_set_stdio(d, NULL, NULL, NULL); /* default stdio */
    uintptr_t top;
    int rc = kld_stack_alloc(d, &top);
    if (rc) return rc;
    uint64_t tp;
    kld_thread_block(d, &top, &tp);
    sched_domain_entry e = {
        .domain = d->sd,
        .entry = d->base + KV_CODE_OFF + code_off,
        .stack_top = (void *)top,
        .arg = NULL,
        .tp = tp,
    };
    d->task = sched_spawn_domain_ex(d->sched, &e, true);
    d->started = true;
    d->state = KLD_RUNNING;
    char rname[40];
    snprintf(rname, sizeof rname, "reap:%.32s", d->name);
    sched_spawn(d->sched, rname, reaper_fn, d);
    return 0;
}

/* ---- fork (KST-195) ------------------------------------------------------------- */
static void copy_pages(uint8_t *dst, const uint8_t *src, usize len)
{
    static const uint8_t zero[KLD_PAGE];
    for (usize o = 0; o < len; o += KLD_PAGE) {
        usize n = len - o < KLD_PAGE ? len - o : KLD_PAGE;
        if (memcmp(src + o, zero, n)) memcpy(dst + o, src + o, n); /* untouched pages stay untouched */
    }
}

kld_domain *kld_domain_fork(kld_domain *d, k_tcb *tcb, int *rc)
{
    *rc = -ENOSYS;
    /* not inside a nested call (its runtime frame cannot be copied). Native
     * programs (kestrel-cc) keep values in callee-saved registers across a
     * runtime call: the child gets the parent's, which the slot trampoline
     * pushed below the private stack top (rbx at -12, rbp -11, r12 -10,
     * r13 -9 quadwords; trampoline.S), those pointing into the parent's
     * window moved to the child's (KST-203: dash, tar, make) */
    if (tcb->nest || !d->mapped) return NULL;
    const uint64_t *saved = tcb->private_top;
    uint64_t regs[4] = { saved[-12], saved[-11], saved[-10], saved[-9] };
    *rc = -ENOMEM;
    kld_domain *c = domain_new();
    c->img = d->img ? kld_image_ref(d->img) : NULL;
    c->file = d->file;
    c->file_size = d->file_size;
    c->k = d->k;
    memcpy(c->name, d->name, sizeof c->name);
    memcpy(c->path, d->path, sizeof c->path);
    memcpy(c->signer, d->signer, sizeof c->signer);
    c->installed = d->installed;
    c->denied_told = d->denied_told;
    c->cached = true; /* the same verified bytes */
    c->thread_block = d->thread_block;
    c->native_ptrs = d->native_ptrs;
    c->auto_release = true;
    c->grants.caps = d->grants.caps;
    for (uint32_t i = 0; i < d->grants.nroots; i++) {
        c->grants.roots[i].path = k_xstrdup(d->grants.roots[i].path);
        c->grants.roots[i].kpath = d->grants.roots[i].kpath ? k_xstrdup(d->grants.roots[i].kpath) : NULL;
        c->grants.roots[i].write = d->grants.roots[i].write;
    }
    c->grants.nroots = d->grants.nroots;
    if (d->data_kpath) c->data_kpath = k_xstrdup(d->data_kpath);
    c->cwd = k_xstrdup(kld_domain_cwd(d));
    set_argv(c, d->argc, (const char *const *)d->argv);

    char err[256] = "out of memory";
    c->base = kld_window_alloc();
    if (!c->base) goto fail;
    if (map_window(c) || link_imports(c, err, sizeof err)) goto fail_window;
    /* memory: writable sections, the heap as far as it is mapped, every stack */
    for (uint32_t i = 0; i < c->k.section_count; i++) {
        kv_kxe_section s;
        kv_kxe_get_section(&c->k, i, &s);
        if (!s.win_off || !(s.flags & KV_KXE_SECT_W)) continue;
        usize pages = ((s.mem_size ? s.mem_size : s.size) + KLD_PAGE - 1) & ~(usize)(KLD_PAGE - 1);
        memcpy((void *)(c->base + s.win_off), (const void *)(d->base + s.win_off), pages);
    }
    if (d->heap_cur > c->heap_cur) {
        void *p = (void *)(c->base + c->k.mem.heap_off + c->heap_cur);
        if (mmap(p, d->heap_cur - c->heap_cur, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) != p)
            goto fail_window;
        c->heap_cur = d->heap_cur;
    }
    copy_pages((uint8_t *)(c->base + c->k.mem.heap_off), (const uint8_t *)(d->base + d->k.mem.heap_off),
               (usize)((d->heap_cur + KLD_PAGE - 1) & ~(uint64_t)(KLD_PAGE - 1)));
    while (c->stack_next < d->stack_next) {
        uintptr_t top;
        usize off = c->stack_next;
        if (kld_stack_alloc(c, &top)) goto fail_window;
        usize lo = off + c->k.mem.stack_guard, len = c->k.mem.stack_size;
        copy_pages((uint8_t *)(c->base + lo), (const uint8_t *)(d->base + lo), len);
    }
    c->sd = sched_domain_create(g_sched, c->base);
    sched_domain_set_ud(c->sd, c);
    c->state = KLD_LOADED;
    /* files: the same streams (shared offsets, pipe ends), like fork */
    for (usize i = 0; i < KLD_MAX_FILES; i++)
        if (d->files[i].used && d->files[i].st) {
            kld_stream_ref(d->files[i].st);
            c->files[i] = d->files[i];
        }
    kld_wasi_clone(c, d);
    kld_dyncode_clone(c, d);
    /* the one task: right after the runtime call, result 0 */
    sched_domain_entry e = {
        .domain = c->sd,
        .entry = c->base + (tcb->resume - d->base),
        .stack_top = (void *)(c->base + ((uintptr_t)tcb->dom_rsp - d->base)),
        .arg = NULL,
        .tp = tcb->hdr.tp,
        .resume = true,
    };
    for (int i = 0; i < 4; i++)
        e.regs[i] = regs[i] >= d->base && regs[i] - d->base < KV_WINDOW_SIZE ? regs[i] - d->base + c->base : regs[i];
    c->task = sched_spawn_domain_ex(c->sched, &e, true);
    c->started = true;
    c->state = KLD_RUNNING;
    char rname[40];
    snprintf(rname, sizeof rname, "reap:%.32s", c->name);
    sched_spawn(c->sched, rname, reaper_fn, c);
    *rc = 0;
    return c;
fail_window:
    K_WARN("loader", "fork of '%s' failed: %s", d->name, err);
    kld_window_release(c->base);
    c->base = 0;
    c->mapped = false;
fail:
    kld_domain_free(c);
    return NULL;
}

void kld_domain_set_auto_release(kld_domain *d, bool on) { d->auto_release = on; }

int kld_domain_wait(kld_domain *d)
{
    if (!d->started) return -EINVAL;
    while (!d->finished) {
        if (!sched_current()) return -EAGAIN;
        if (sched_wait(&d->done_wq, -1) == -EFAULT) return -EFAULT; /* the waiter was killed */
    }
    return d->exit_code;
}

kld_state kld_domain_state(const kld_domain *d) { return d->state; }
bool kld_domain_finished(const kld_domain *d) { return d->finished; }
const char *kld_domain_cwd(const kld_domain *d) { return d->cwd ? d->cwd : "/"; }
void kld_domain_fault_describe(const kld_domain *d, char *buf, usize n) { kld_fault_describe(d, buf, n); }
bool kld_domain_crashed(const kld_domain *d) { return !d->kill_requested && (d->state == KLD_KILLED || d->state == KLD_TRAPPED); }
int kld_domain_exit_code(const kld_domain *d) { return d->exit_code; }
const char *kld_domain_name(const kld_domain *d) { return d->name; }
uintptr_t kld_domain_base(const kld_domain *d) { return d->base; }
bool kld_domain_mapped(const kld_domain *d) { return d->mapped; }
bool kld_domain_was_cached(const kld_domain *d) { return d->cached; }

int kld_mem_read(const kld_domain *d, uint32_t off, void *buf, usize len)
{
    void *p = kld_mem_ptr((kld_domain *)d, off, len);
    if (!p) return -EFAULT;
    memcpy(buf, p, len);
    return 0;
}

int kld_mem_write(kld_domain *d, uint32_t off, const void *buf, usize len)
{
    void *p = kld_mem_ptr(d, off, len);
    if (!p) return -EFAULT;
    memcpy(p, buf, len);
    return 0;
}

void kld_domain_release(kld_domain *d)
{
    if (!d || !d->mapped) return;
    if (d->started && !d->finished) { /* the reaper releases once the tasks are gone */
        sched_domain_kill(d->sd);
        return;
    }
    kld_files_close_all(d);
    kld_window_release(d->base);
    kld_dyncode_free(d);
    if (d->sd) {
        sched_domain_destroy(d->sd);
        d->sd = NULL;
    }
    d->mapped = false;
}

void kld_domain_free(kld_domain *d)
{
    if (!d) return;
    if (d->mapped) kld_domain_release(d);
    if (d->started && !d->finished) {
        /* the reaper still references d: never free memory it will touch */
        K_WARN("loader", "domain '%s' freed while running; its record leaks until the process ends", d->name);
        return;
    }
    kld_files_close_all(d);
    kld_wasi_free(d);
    kld_threads_free(d);
    kld_grants_free(&d->grants);
    free(d->imports);
    for (int i = 0; i < d->argc; i++) free(d->argv[i]);
    free(d->argv);
    free(d->cwd);
    free(d->data_kpath);
    for (int i = 0; i < (int)KLD_MAX_WINDOWS; i++)
        if (g_domains[i] == d) g_domains[i] = NULL;
    if (d->img) kld_image_unref(d->img);
    else free(d->file);
    free(d);
}
