/* Runtime API v1 (KST-26, KST-43; docs/spec/runtime-api.md, ADR-0006).
 *
 * Capability by linking: the table g_api is the runtime's authoritative
 * description of every import (signature, required capability, C handler).
 * The loader links an import only when its capability is granted; a call to
 * an unlinked import returns -EACCES (kld_slot_dispatch). Fine-grained checks
 * live in the handlers: file paths resolve under a granted root only. */
#include "core/seclog.h"
#include "loader/loader_impl.h"
#include "sched/dcb.h"
#include "sched/sched.h"
#include "loader/users.h"

#include "core/core.h"
#include "core/paths.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- grants ----------------------------------------------------------------- */
static void grants_clear(kld_grants *g)
{
    for (uint32_t i = 0; i < g->nroots; i++) free(g->roots[i].path), free(g->roots[i].kpath);
    memset(g, 0, sizeof *g);
}

void kld_grants_free(kld_grants *g)
{
    if (g) grants_clear(g);
}

/* A grant's folder: a Kestrel path ("/users/user", "~" = the user's folder)
 * or, for the data folder the loader passes, a host path inside the Kestrel
 * tree. Created if missing (one level); resolved to its canonical host path
 * and the Kestrel path of that (symlinks out of the tree are refused). */
static int canon_root(const char *dir, char **host_out, char **kpath_out)
{
    char host[PATH_MAX + 64], kp[PATH_MAX], buf[PATH_MAX];
    if (dir[0] == '~' && (dir[1] == 0 || dir[1] == '/')) {
        char home[PATH_MAX - 64];
        if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) return -EINVAL;
        snprintf(kp, sizeof kp, "%s%s", home, dir + 1);
        k_path_to_host(kp, host, sizeof host);
    } else if (k_path_from_host(dir, kp, sizeof kp) && strcmp(k_path(KP_ROOT), "/")) {
        snprintf(host, sizeof host, "%s", dir); /* a host path below the hosted root */
    } else {
        if (dir[0] != '/') return -EINVAL;
        if (!k_path_normalize("/", dir, kp, sizeof kp)) return -ENAMETOOLONG;
        k_path_to_host(kp, host, sizeof host);
    }
    if (mkdir(host, 0755) && errno != EEXIST) return -errno;
    if (!realpath(host, buf)) return -errno;
    char rootreal[PATH_MAX];
    const char *root = realpath(k_path(KP_ROOT), rootreal) ? rootreal : k_path(KP_ROOT);
    usize rl = strlen(root);
    if (strcmp(root, "/") && (strncmp(buf, root, rl) || (buf[rl] && buf[rl] != '/'))) return -EACCES;
    *host_out = k_xstrdup(buf);
    *kpath_out = k_xstrdup(strcmp(root, "/") ? (buf[rl] ? buf + rl : "/") : buf);
    return 0;
}

int kld_grants_parse(kld_grants *g, const char *spec, const char *data_dir, char *err, size_t errsize)
{
    memset(g, 0, sizeof *g);
    if (err && errsize) err[0] = 0;
    if (!spec) spec = "";
    const char *p = spec;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\n' || *p == '\t') p++;
        const char *start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\n' && *p != '\t') p++;
        if (p == start) continue;
        char tok[PATH_MAX + 32];
        usize n = (usize)(p - start);
        if (n >= sizeof tok) { snprintf(err, errsize, "grant too long"); goto bad; }
        memcpy(tok, start, n), tok[n] = 0;
        bool write;
        const char *dir;
        if (!strcmp(tok, "log")) { g->caps |= KLD_CAP_LOG; continue; }
        if (!strcmp(tok, "time")) { g->caps |= KLD_CAP_TIME; continue; }
        static const struct { const char *name; uint32_t cap; } SIMPLE[] = {
            {"spawn", KLD_CAP_SPAWN}, {"procs", KLD_CAP_PROCS}, {"policy", KLD_CAP_POLICY},
            {"net", KLD_CAP_NET}, {"syslog", KLD_CAP_SYSLOG}, {"ui", KLD_CAP_UI},
            {"install", KLD_CAP_INSTALL}, {"users", KLD_CAP_USERS}, {"session", KLD_CAP_SESSION},
            {"settings", KLD_CAP_SETTINGS},
        };
        bool simple = false;
        for (usize i = 0; i < K_ARRAY_LEN(SIMPLE) && !simple; i++)
            if (!strcmp(tok, SIMPLE[i].name)) g->caps |= SIMPLE[i].cap, simple = true;
        if (simple) continue;
        if (!strncmp(tok, "fs:write", 8) && (tok[8] == 0 || tok[8] == ':')) {
            write = true;
            dir = tok[8] == ':' ? tok + 9 : NULL;
        } else if (!strncmp(tok, "fs:read", 7) && (tok[7] == 0 || tok[7] == ':')) {
            write = false;
            dir = tok[7] == ':' ? tok + 8 : NULL;
        } else if (!strcmp(tok, "fs")) { /* own data dir, read-only */
            write = false;
            dir = NULL;
        } else {
            snprintf(err, errsize, "unknown grant '%s'", tok);
            goto bad;
        }
        if (!dir && !(dir = data_dir)) {
            snprintf(err, errsize, "fs grant without a directory and no data dir given");
            goto bad;
        }
        if (dir == data_dir) kld_mkdirs(data_dir); /* the program's own folder: made when it is used */
        if (g->nroots == KLD_MAX_ROOTS) { snprintf(err, errsize, "more than %d fs roots", KLD_MAX_ROOTS); goto bad; }
        char *canon = NULL, *kpath = NULL;
        int rc = canon_root(dir, &canon, &kpath);
        if (rc) {
            snprintf(err, errsize, "fs root '%s': %s", dir, rc == -EACCES ? "outside the Kestrel folders" : strerror(-rc));
            goto bad;
        }
        if (write && kld_protected_path(canon)) {
            snprintf(err, errsize, "fs:write:%s would let the program change the system or permissions", dir);
            free(canon), free(kpath);
            goto bad;
        }
        g->roots[g->nroots].path = canon;
        g->roots[g->nroots].kpath = kpath;
        g->roots[g->nroots].write = write;
        g->nroots++;
        g->caps |= KLD_CAP_FS_READ | (write ? KLD_CAP_FS_WRITE : 0);
    }
    return 0;
bad:
    grants_clear(g);
    return -EINVAL;
}

/* ---- the runtime's import table ----------------------------------------------- */
static int64_t api_log(kld_domain *d, const uint64_t *a)
{
    char msg[1024];
    int rc = kld_mem_str(d, (uint32_t)a[1], msg, sizeof msg);
    if (rc) return rc;
    int level = (int)(int32_t)a[0];
    if (level < 0) level = 0;
    if (level > 3) level = 3;
    kld_set_log_sink_call(d, level, msg);
    return 0;
}

static int64_t api_yield(kld_domain *d, const uint64_t *a)
{
    (void)d; (void)a;
    k_yield();
    return 0;
}

/* the wall clock: ms since 1970 (UTC), as the SDK promises */
/* fp_mode(mode): the calling task's floating-point mode (KST-90): bits 0-1
 * rounding (0 nearest, 1 down, 2 up, 3 toward zero), bit 2 flush-to-zero,
 * bit 3 denormals-are-zero; -1 only asks. Returns the previous mode. MXCSR
 * itself is off-limits to programs (the verifier refuses ldmxcsr); the
 * trampoline loads the value kept here whenever the task returns to its code
 * and the runtime's default when it enters the runtime. */
static int fp_mode_of(uint32_t mx) {
    if (!mx) mx = 0x1f80;
    return (int)((mx >> 13) & 3) | (mx & 0x8000 ? 4 : 0) | (mx & 0x40 ? 8 : 0);
}

static int64_t api_fp_mode(kld_domain *d, const uint64_t *a)
{
    (void)d;
    sched_task *t = sched_current();
    k_tcb *tcb = t ? (k_tcb *)sched_task_tcb(t) : NULL;
    if (!tcb) return -EINVAL;
    int mode = (int)(int32_t)a[0], prev = fp_mode_of(tcb->fp_mxcsr);
    if (mode == -1) return prev;
    if (mode < 0 || mode > 15) return -EINVAL;
    uint32_t mx = 0x1f80 | (uint32_t)(mode & 3) << 13 | (mode & 4 ? 0x8000u : 0) | (mode & 8 ? 0x40u : 0);
    tcb->fp_mxcsr = mx == 0x1f80 ? 0 : mx;
    return prev;
}

static int64_t api_now_ms(kld_domain *d, const uint64_t *a)
{
    (void)d; (void)a;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* utc_offset(ms): minutes local time is ahead of UTC at that moment (the
 * system's time zone, /system/config/localtime) */
static int64_t api_utc_offset(kld_domain *d, const uint64_t *a)
{
    (void)d;
    time_t t = (time_t)((int64_t)a[0] / 1000);
    struct tm tm;
    if (!localtime_r(&t, &tm)) return 0;
    return tm.tm_gmtoff / 60;
}

static int64_t api_sleep_ms(kld_domain *d, const uint64_t *a)
{
    (void)d;
    uint64_t ms = a[0];
    if (ms > 86400000ull) ms = 86400000ull;
    sched_sleep_ms(ms);
    return 0;
}

/* kestrel.mem.grow(delta_pages) -> old size in pages, -1 when the memory
 * cannot grow that far (beyond heap_max). Maps more of the reserved heap RW. */
static int64_t api_grow(kld_domain *d, const uint64_t *a)
{
    int64_t delta = (int64_t)(int32_t)a[0];
    uint64_t old = d->heap_cur, add;
    if (delta < 0 || __builtin_mul_overflow((uint64_t)delta, 65536ull, &add) || old + add > d->k.mem.heap_max ||
        (uint64_t)d->k.mem.heap_off + old + add > KV_WINDOW_SIZE)
        return -1;
    if (add && !kld_memguard_allows(add)) return -1; /* the system keeps its reserve */
    if (add) {
        void *p = (void *)(d->base + d->k.mem.heap_off + old);
        if (mmap(p, add, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) != p)
            return -1;
    }
    d->heap_cur = old + add;
    return (int64_t)(old / 65536);
}

/* kestrel.mem.copy(dst, src, n) / fill(dst, byte, n): wasm memory.copy and
 * memory.fill, emitted by the isolator. 0, or -1 when a range lies outside
 * the memory (the program traps). */
static bool mem_range(kld_domain *d, uint32_t off, uint32_t n)
{
    return (uint64_t)off + n <= d->heap_cur;
}

static int64_t api_mem_copy(kld_domain *d, const uint64_t *a)
{
    uint32_t dst = (uint32_t)a[0], src = (uint32_t)a[1], n = (uint32_t)a[2];
    if (!mem_range(d, dst, n) || !mem_range(d, src, n)) return -1;
    uint8_t *mem = (uint8_t *)(d->base + d->k.mem.heap_off);
    if (n) memmove(mem + dst, mem + src, n);
    return 0;
}

static int64_t api_mem_fill(kld_domain *d, const uint64_t *a)
{
    uint32_t dst = (uint32_t)a[0], n = (uint32_t)a[2];
    if (!mem_range(d, dst, n)) return -1;
    if (n) memset((uint8_t *)(d->base + d->k.mem.heap_off) + dst, (int)(uint8_t)a[1], n);
    return 0;
}

/* kestrel.args.load(buf, len): writes the program's argument block into the
 * linear memory at buf (KST-105): u32 argc, argc + 1 u32 offsets of the
 * NUL-terminated strings (the last one 0), then the strings. argv[0] is the
 * program's name. Returns the number of bytes written, -E2BIG when len is
 * too small for the block, -EFAULT for a bad pointer. */
#define KLD_ARGS_MAX (32u * 1024u)
static int64_t api_args_load(kld_domain *d, const uint64_t *a)
{
    uint32_t buf = (uint32_t)a[0];
    uint64_t len = a[1];
    uint64_t size = 4 + 4 * ((uint64_t)d->argc + 1);
    for (int i = 0; i < d->argc; i++) size += strlen(d->argv[i]) + 1;
    if (size > len) return -E2BIG;
    uint8_t *p = kld_mem_ptr(d, buf, (usize)size);
    if (!p) return -EFAULT;
    uint8_t *str = p + 4 + 4 * (d->argc + 1);
    uint32_t off = buf + (uint32_t)(4 + 4 * (d->argc + 1));
    for (int i = 0; i < d->argc; i++) {
        usize n = strlen(d->argv[i]) + 1;
        memcpy(str, d->argv[i], n);
        uint32_t o = off;
        memcpy(p + 4 + 4 * i, &o, 4);
        str += n;
        off += (uint32_t)n;
    }
    uint32_t argc = (uint32_t)d->argc, zero = 0;
    memcpy(p, &argc, 4);
    memcpy(p + 4 + 4 * d->argc, &zero, 4);
    return (int64_t)size;
}

/* kestrel.thread.set_tp(tp): the task's thread pointer ([r14+32]). */
static int64_t api_set_tp(kld_domain *d, const uint64_t *a)
{
    (void)d;
    sched_task_set_tp(sched_current(), a[0]);
    return 0;
}


/* Handles: 0 stdin, 1 stdout, 2 stderr are the streams the domain was started
 * with (kld_domain_set_stdio; default: the runtime's own descriptors); open
 * allocates from KLD_FIRST_OPEN. */
static int file_slot(kld_domain *d)
{
    for (int i = KLD_FIRST_OPEN; i < (int)KLD_MAX_FILES; i++)
        if (!d->files[i].used) return i;
    /* a program that keeps opening without closing: say which (once) */
    static const kld_domain *warned;
    if (warned != d) {
        warned = d;
        K_WARN("loader", "'%s' has %u files open (the most a program may): it does not close them", d->name, KLD_MAX_FILES - KLD_FIRST_OPEN);
    }
    return -EMFILE;
}

/* kestrel.fs.open(path, flags) -> handle (>= 0). flags: 1 write, 2 read+write,
 * 4 create, 8 truncate, 16 append; 0 = read-only. */
static int64_t api_open(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = kld_mem_str(d, (uint32_t)a[0], path, sizeof path);
    if (rc) return rc;
    uint32_t flags = (uint32_t)a[1];
    bool write = (flags & 3) != 0 || (flags & (4u | 8u | 16u));
    int oflags = (flags & 3u) == 1u ? O_WRONLY : (flags & 3u) == 2u ? O_RDWR : O_RDONLY;
    if (flags & 4u) oflags |= O_CREAT;
    if (flags & 8u) oflags |= O_TRUNC;
    if (flags & 16u) oflags |= O_APPEND;
    int fd = kld_fs_open(d, path, oflags, write);
    if (fd < 0) return fd;
    int slot = file_slot(d);
    if (slot < 0) { close(fd); return slot; }
    d->files[slot] = (kld_file){ kld_stream_fd_new(fd), true };
    return slot;
}

static kld_file *file_get(kld_domain *d, uint64_t h)
{
    if (h >= (uint64_t)KLD_MAX_FILES || !d->files[h].used) return NULL;
    return &d->files[h];
}

int kld_file_add(kld_domain *d, kld_stream *st)
{
    int slot = file_slot(d);
    if (slot < 0) { kld_stream_unref(st); return slot; }
    d->files[slot] = (kld_file){ st, true };
    return slot;
}

kld_stream *kld_file_stream(kld_domain *d, int64_t h)
{
    kld_file *f = h < 0 ? NULL : file_get(d, (uint64_t)h);
    return f ? f->st : NULL;
}

/* kestrel.fs.read(handle, buf, len) -> bytes read (0 = end of file). Blocks
 * the task (not the worker) while a pipe or terminal has nothing to read. */
static int64_t api_read(kld_domain *d, const uint64_t *a)
{
    kld_file *f = file_get(d, a[0]);
    if (!f) return -EBADF;
    uint64_t len = a[2];
    if (len > KV_WINDOW_SIZE) return -EINVAL;
    void *buf = kld_mem_ptr(d, (uint32_t)a[1], (usize)len);
    if (!buf) return -EFAULT;
    return kld_stream_read(f->st, buf, (usize)len, true);
}

/* read_nb(h, buf, len): like read, but -EAGAIN instead of waiting (0 = end) */
static int64_t api_read_nb(kld_domain *d, const uint64_t *a)
{
    kld_file *f = file_get(d, a[0]);
    if (!f) return -EBADF;
    uint64_t len = a[2];
    if (len > KV_WINDOW_SIZE) return -EINVAL;
    void *buf = kld_mem_ptr(d, (uint32_t)a[1], (usize)len);
    if (!buf) return -EFAULT;
    return kld_stream_read(f->st, buf, (usize)len, false);
}

/* kestrel.fs.write(handle, buf, len) -> bytes written (all of them). */
static int64_t api_write(kld_domain *d, const uint64_t *a)
{
    kld_file *f = file_get(d, a[0]);
    if (!f) return -EBADF;
    uint64_t len = a[2];
    if (len > KV_WINDOW_SIZE) return -EINVAL;
    void *buf = kld_mem_ptr(d, (uint32_t)a[1], (usize)len);
    if (!buf) return -EFAULT;
    return kld_stream_write(f->st, buf, (usize)len);
}

void kld_file_close(kld_domain *d, int h)
{
    kld_file *f = h < (int)KLD_FIRST_OPEN ? NULL : file_get(d, (uint64_t)h);
    if (!f) return;
    kld_stream_unref(f->st);
    f->st = NULL;
    f->used = false;
}

static int64_t api_close(kld_domain *d, const uint64_t *a)
{
    kld_file *f = file_get(d, a[0]);
    if (!f) return -EBADF;
    if (a[0] < KLD_FIRST_OPEN) return -EACCES; /* stdio belongs to the starter */
    kld_file_close(d, (int)a[0]);
    return 0;
}

/* sync(h): the file's data reaches the disk before this returns (saves
 * survive a power cut) */
static int64_t api_sync(kld_domain *d, const uint64_t *a)
{
    kld_file *f = file_get(d, a[0]);
    if (!f) return -EBADF;
    int fd = kld_stream_fd(f->st);
    if (fd < 0) return 0; /* a pipe: nothing to sync */
    return fsync(fd) ? -errno : 0;
}

void kld_files_close_all(kld_domain *d)
{
    for (int i = 0; i < (int)KLD_MAX_FILES; i++) {
        if (d->files[i].used) { kld_stream_unref(d->files[i].st); d->files[i].used = false; }
    }
}

void kld_domain_set_stdio(kld_domain *d, kld_stream *in, kld_stream *out, kld_stream *err)
{
    kld_files_close_all(d);
    kld_stream *def[3] = { in, out, err };
    for (int i = 0; i < 3; i++) {
        kld_stream *st = def[i];
        if (!st) { /* default: the runtime's own fd 0/1/2, never closed; the table takes the new reference */
            st = kld_stream_fd_new(i);
            st->owned = false;
        }
        else kld_stream_ref(st);
        d->files[i] = (kld_file){ st, true };
    }
}

/* cap: bit mask; the import is linked when ANY bit is granted. read/write/
 * close need none: their handles come only from open (checked) or from the
 * starter's stdio (kld_domain_set_stdio), the handle model of ADR-0006. */
/* ---- setjmp/longjmp (KST-148): calls that may longjmp run through
 * env.invoke_<sig>(fn, args...); the program's longjmp ends the innermost one
 * through kestrel.krt.krt_unwind (sdk/wasi/kestrel_sjlj.c) ---------------- */
static int64_t api_invoke(kld_domain *d, const uint64_t *a)
{
    k_tcb *tcb = d->call_tcb;
    const char *sig = d->call_sig, *p = strchr(sig, ':');
    uint32_t idx = (uint32_t)a[0];
    if (!d->functable_size || idx >= d->functable_size / 8) kld_slot_end(tcb, 1, 0, 0); /* as call_indirect: trap */
    uint32_t ent[2];
    memcpy(ent, (const void *)(d->base + d->functable_off + 8 * (uintptr_t)idx), sizeof ent);
    if (ent[0] == 0xffffffffu || ent[1] == 0) kld_slot_end(tcb, 1, 0, 0);
    uint64_t res = 0, fres = 0;
    int r = kld_call_domain(d, tcb, ent[0], p + 2, a + 1, &res, &fres);
    if (r < 0) {
        K_WARN("loader", "domain '%s': nested call failed (%s)", d->name, strerror(-r));
        kld_slot_end(tcb, 1, 0, 0);
    }
    if (r == 1) return 0; /* a longjmp ended it: the program reads __THREW__ */
    return sig[0] == 'f' || sig[0] == 'd' ? (int64_t)fres : (int64_t)res;
}

static int64_t api_unwind(kld_domain *d, const uint64_t *a)
{
    (void)a;
    if (!kld_unwind(d->call_tcb)) { /* longjmp without a setjmp in progress */
        K_WARN("loader", "domain '%s': longjmp outside setjmp", d->name);
        kld_slot_end(d->call_tcb, 1, 0, 0);
    }
    return 0;
}

static const krt_api g_invoke = { "env", "invoke_*", "*", 0, api_invoke };

/* env.invoke_<letters>: result letter (v,i,j,f,d), then the parameters; the
 * first is the function table index. The kxe signature must agree. */
static bool invoke_sig_ok(const char *name, const char *sig)
{
    const char *l = name + 7, *p = strchr(sig, ':');
    if (!p || p - sig != 1 || p[1] != 'i' || strlen(p + 1) > KLD_MAX_ARGS) return false;
    static const char wl[] = "vijfd", sl[] = "vilfd";
    const char *w = strchr(wl, *l);
    if (!*l || !w || sl[w - wl] != sig[0]) return false;
    l++;
    for (p += 2; *p; p++, l++) {
        w = *l ? strchr(wl + 1, *l) : NULL;
        if (!w || sl[w - wl] != *p) return false;
    }
    return *l == 0;
}

static const krt_api g_api[] = {
    { "kestrel.krt",    "krt_unwind",   "v:",   0,                                api_unwind },
    { "kestrel.krt",    "krt_log",      "v:pi", KLD_CAP_LOG,                       api_log },
    { "kestrel.krt",    "krt_yield",    "v:",   0,                                api_yield },
    { "kestrel.krt",    "krt_now_ms",   "l:",   KLD_CAP_TIME,                      api_now_ms },
    { "kestrel.krt",    "fp_mode",      "i:i",  0,                                 api_fp_mode },
    { "kestrel.krt",    "utc_offset",   "i:l",  KLD_CAP_TIME,                      api_utc_offset },
    { "kestrel.krt",    "krt_sleep_ms", "v:l",  KLD_CAP_TIME,                      api_sleep_ms },
    { "kestrel.mem",    "grow",         "i:i",  0,                                 api_grow },
    { "kestrel.code",   "install",      "i:iii", 0,                                kld_api_code_install },
    { "kestrel.mem",    "copy",         "i:iii", 0,                                api_mem_copy },
    { "kestrel.mem",    "fill",         "i:iii", 0,                                api_mem_fill },
    { "kestrel.thread", "set_tp",       "v:l",  0,                                 api_set_tp },
    { "kestrel.args",   "load",         "i:pii", 0,                                api_args_load },
    { "kestrel.fs",     "open",         "i:pi", KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, api_open },
    { "kestrel.fs",     "read",         "i:pii", 0, api_read },
    { "kestrel.fs",     "read_nb",      "i:ipi", 0, api_read_nb },
    { "kestrel.fs",     "write",        "i:pii", 0, api_write },
    { "kestrel.fs",     "close",        "i:i",   0, api_close },
    { "kestrel.fs",     "sync",         "i:i",   0, api_sync },
};

/* 'i' and 'p' are the same 32-bit register at the call; the runtime's table
 * spells pointer parameters as 'p', the Wasm isolator as 'i'. */
static bool sig_equal(const char *a, const char *b)
{
    while (*a && *b) {
        char x = *a == 'i' ? 'p' : *a, y = *b == 'i' ? 'p' : *b;
        if (x != y) return false;
        a++, b++;
    }
    return *a == 0 && *b == 0;
}

static const krt_api *g_extra[4];
static usize g_extra_n[4], g_nextra;

void kld_api_register(const krt_api *table, usize n)
{
    if (g_nextra < K_ARRAY_LEN(g_extra)) g_extra[g_nextra] = table, g_extra_n[g_nextra++] = n;
}

const krt_api *kld_api_lookup(const char *module, const char *name, const char *sig, bool *sig_ok)
{
    *sig_ok = true;
    if (!strcmp(module, "env") && !strncmp(name, "invoke_", 7)) {
        *sig_ok = invoke_sig_ok(name, sig);
        return &g_invoke;
    }
    for (usize t = 0; t < g_nextra; t++)
        for (usize i = 0; i < g_extra_n[t]; i++) {
            const krt_api *e = &g_extra[t][i];
            if (strcmp(e->module, module) || strcmp(e->name, name)) continue;
            *sig_ok = sig_equal(e->sig, sig);
            return e;
        }
    for (usize i = 0; i < K_ARRAY_LEN(g_api) + kld_api_sys_count; i++) {
        const krt_api *e = i < K_ARRAY_LEN(g_api) ? &g_api[i] : &kld_api_sys[i - K_ARRAY_LEN(g_api)];
        if (strcmp(e->module, module) || strcmp(e->name, name)) continue;
        *sig_ok = sig_equal(e->sig, sig);
        return e;
    }
    for (usize i = 0; i < kld_api_threads_count; i++) {
        const krt_api *e = &kld_api_threads[i];
        if (strcmp(e->module, module) || strcmp(e->name, name)) continue;
        *sig_ok = sig_equal(e->sig, sig);
        return e;
    }
    for (usize i = 0; i < kld_api_wasi_count; i++) {
        const krt_api *e = &kld_api_wasi[i];
        if (strcmp(e->module, module) || strcmp(e->name, name)) continue;
        *sig_ok = sig_equal(e->sig, sig);
        return e;
    }
    return NULL;
}

/* ---- domain memory access (isolation-abi.md §3.3) -------------------------- */
/* A runtime-API pointer is a 32-bit offset into the domain's linear memory
 * (heap, window offset heap_off). It is valid only inside the bytes mapped so
 * far, so no runtime access to the window can fault. Native programs
 * (kestrel-cc, KST-88) pass window offsets instead (x32 pointers): valid in the
 * mapped heap or inside one of the program's stacks, which are all
 * read-write and never unmapped while the program lives. */
static usize mem_avail(kld_domain *d, uint32_t off)
{
    if (!d->native_ptrs) return off < d->heap_cur ? (usize)(d->heap_cur - off) : 0;
    uint64_t h = d->k.mem.heap_off;
    if (off >= h && off < h + d->heap_cur) return (usize)(h + d->heap_cur - off);
    if (!kld_stack_contains(d, d->base + off, 1)) return 0;
    uint64_t unit = (uint64_t)d->k.mem.stack_guard + d->k.mem.stack_size;
    return (usize)(unit - (off - d->k.mem.stack_area_off) % unit);
}

void *kld_mem_ptr(kld_domain *d, uint32_t off, usize len)
{
    if (!len) { /* an empty range: anywhere up to the end of the region */
        if (!d->native_ptrs) { if (off > d->heap_cur) return NULL; }
        else if (!mem_avail(d, off) && !(off && mem_avail(d, off - 1))) return NULL;
    } else if (mem_avail(d, off) < len) return NULL;
    return (void *)(d->base + (d->native_ptrs ? 0 : d->k.mem.heap_off) + off);
}

int kld_mem_str(kld_domain *d, uint32_t off, char *buf, usize bufsize)
{
    if (!kld_mem_ptr(d, off, 1)) return -EFAULT;
    const char *p = (const char *)kld_mem_ptr(d, off, 1);
    usize avail = mem_avail(d, off);
    const char *nul = memchr(p, 0, avail);
    if (!nul) return -EFAULT;
    usize n = (usize)(nul - p);
    if (n >= bufsize) n = bufsize - 1;
    memcpy(buf, p, n);
    buf[n] = 0;
    return 0;
}

/* ---- file-system view (ADR-0006: per-domain chroot) -------------------------- */

/* Domain paths are Kestrel paths (ADR-0014); relative ones start at the
 * domain's current folder. A path is reachable through a granted root that
 * contains it (writing: a writable one). The path is normalised lexically,
 * then opened beneath the root's directory with openat2(RESOLVE_BENEATH), so
 * the kernel keeps symlinks from leading out of the root, also when the tree
 * changes concurrently. On success *dfd is the root's directory (O_PATH) and
 * rel the path inside it ("." for the root itself). */
/* A program's own folder (/users/NAME/appdata/PROG, KST-46) is private: a
 * broad root ("fs:read:/") does not reach into another program's folder, so
 * e.g. sign's key stays sign's. Reachable by the installed program PROG
 * itself and through a root granted at or below that folder. */
static bool private_to_other(kld_domain *d, const char *full, const char *kp)
{
    char app[PATH_MAX];
    if (!k_path_from_host(k_path(KP_APPDATA), app, sizeof app)) return false;
    usize al = strlen(app);
    if (strncmp(full, app, al) || full[al] != '/' || !full[al + 1]) return false;
    const char *prog = full + al + 1, *end = strchr(prog, '/');
    usize pl = end ? (usize)(end - prog) : strlen(prog);
    if (d->installed && strlen(d->name) == pl && !strncmp(d->name, prog, pl)) return false;
    /* the root itself lies inside that program's folder */
    usize kl = strlen(kp);
    return !(kl > al + pl && !strncmp(kp, full, al + 1 + pl) && (kp[al + 1 + pl] == 0 || kp[al + 1 + pl] == '/'));
}

/* The appdata folder or one above it: never renamed or removed, or private
 * folders could be moved out from under the rule above. */
static bool holds_appdata(kld_domain *d, const char *path)
{
    char full[PATH_MAX], app[PATH_MAX];
    if (!k_path_normalize(d->cwd ? d->cwd : "/", path, full, sizeof full)) return true;
    if (!k_path_from_host(k_path(KP_APPDATA), app, sizeof app)) return false;
    usize fl = strlen(full);
    return !strncmp(app, full, fl) && (app[fl] == 0 || app[fl] == '/' || fl == 1);
}

/* files only the runtime reads: the users' password hashes and the Wi-Fi
 * networks with their passwords (KST-184). No grant reaches them, not even
 * fs:read:/ (Explorer, the browser): a program asks the runtime instead. */
static bool runtime_private(const char *full)
{
    static const char *const names[] = { "users", "wifi" };
    char cfg[PATH_MAX];
    if (!k_path_from_host(k_path(KP_CONFIG), cfg, sizeof cfg)) return false;
    usize cl = strlen(cfg);
    if (strncmp(full, cfg, cl) || full[cl] != '/') return false;
    const char *rest = full + cl + 1;
    for (usize i = 0; i < K_ARRAY_LEN(names); i++) {
        usize nl = strlen(names[i]);
        if (!strncmp(rest, names[i], nl) && (rest[nl] == 0 || rest[nl] == '/')) return true;
    }
    return false;
}

bool kld_request_permission(kld_domain *d, uint32_t cap);
static int root_for(kld_domain *d, const char *path, bool write, int *dfd, char *rel, usize reln)
{
    char full[PATH_MAX];
    if (!k_path_normalize(d->cwd ? d->cwd : "/", path, full, sizeof full)) return -ENAMETOOLONG;
    /* other users' folders are theirs alone (KST-165) */
    const char *me = ku_session_user();
    if (*me && !strncmp(full, "/users/", 7) && full[7]) {
        const char *who = full + 7;
        usize wl = strcspn(who, "/");
        if (wl != strlen(me) || strncmp(who, me, wl)) return -EACCES;
    }
    if (runtime_private(full)) return -EACCES;
    for (uint32_t i = 0; i < d->grants.nroots; i++) {
        if (write && !d->grants.roots[i].write) continue;
        const char *kp = d->grants.roots[i].kpath;
        if (private_to_other(d, full, kp)) continue;
        usize kl = strlen(kp);
        const char *rest;
        if (!strcmp(kp, "/")) rest = full + 1;
        else if (!strncmp(full, kp, kl) && (full[kl] == 0 || full[kl] == '/')) rest = full[kl] ? full + kl + 1 : "";
        else continue;
        int fd = open(d->grants.roots[i].path, O_PATH | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        snprintf(rel, reln, "%s", *rest ? rest : ".");
        *dfd = fd;
        return 0;
    }
    /* no file access at all: ask (the desktop) or explain; once granted, again */
    if (!d->grants.nroots && kld_request_permission(d, write ? KLD_CAP_FS_WRITE : KLD_CAP_FS_READ))
        return root_for(d, path, write, dfd, rel, reln);
    return -EACCES;
}

static int open_beneath(int dfd, const char *rel, int oflags)
{
    struct open_how how = { .flags = (uint64_t)(oflags | O_CLOEXEC), .mode = (oflags & O_CREAT) ? 0644 : 0,
                            .resolve = RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS };
    long fd = syscall(SYS_openat2, dfd, rel, &how, sizeof how);
    if (fd >= 0) return (int)fd;
    int e = errno;
    if (e == EXDEV || e == ELOOP) return -EACCES; /* escape attempt */
    if (e == ENOSYS) return -ENOSYS;              /* kernel < 5.6: refuse rather than fall back */
    return -e;
}

int kld_fs_open(kld_domain *d, const char *path, int oflags, bool write)
{
    /* /dev/null for every program: reads end at once, writes vanish (it
     * holds nothing, so it needs no permission) */
    if (!strcmp(path, "/dev/null")) {
        int fd = open("/dev/null", (oflags & O_ACCMODE) | O_CLOEXEC);
        return fd < 0 ? -errno : fd;
    }
    int dfd;
    char rel[PATH_MAX];
    int rc = root_for(d, path, write, &dfd, rel, sizeof rel);
    if (rc) return rc;
    rc = open_beneath(dfd, rel, oflags);
    close(dfd);
    return rc;
}

/* The parent folder of `path` (opened beneath its root, writable) and the
 * last component, for mkdir / remove / rename. */
static int open_parent(kld_domain *d, const char *path, int *pfd, char *base, usize basen)
{
    int dfd;
    char rel[PATH_MAX];
    int rc = root_for(d, path, true, &dfd, rel, sizeof rel);
    if (rc) return rc;
    if (!strcmp(rel, ".")) { close(dfd); return -EACCES; } /* the root itself */
    char *slash = strrchr(rel, '/');
    const char *last = slash ? slash + 1 : rel;
    if (strlen(last) >= basen) { close(dfd); return -ENAMETOOLONG; }
    memcpy(base, last, strlen(last) + 1);
    if (slash) *slash = 0;
    rc = open_beneath(dfd, slash ? rel : ".", O_PATH | O_DIRECTORY);
    close(dfd);
    if (rc < 0) return rc;
    *pfd = rc;
    return 0;
}

int kld_fs_mkdir(kld_domain *d, const char *path)
{
    int pfd;
    char base[NAME_MAX + 1];
    int rc = open_parent(d, path, &pfd, base, sizeof base);
    if (rc) return rc;
    rc = mkdirat(pfd, base, 0755) ? -errno : 0;
    close(pfd);
    return rc;
}

int kld_fs_remove(kld_domain *d, const char *path)
{
    if (holds_appdata(d, path)) return -EACCES;
    int pfd;
    char base[NAME_MAX + 1];
    int rc = open_parent(d, path, &pfd, base, sizeof base);
    if (rc) return rc;
    struct stat st;
    if (fstatat(pfd, base, &st, AT_SYMLINK_NOFOLLOW)) rc = -errno;
    else rc = unlinkat(pfd, base, S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) ? -errno : 0;
    close(pfd);
    return rc;
}

static int (*g_asker)(const char *title, const char *text);

void kld_set_permission_asker(int (*ask)(const char *title, const char *text)) { g_asker = ask; }

/* The running program gets `grants` now: its fs roots and capabilities are
 * replaced, imports it was refused and now may use are linked. */
static int regrant(kld_domain *d, const char *grants)
{
    char data[PATH_MAX], err[256];
    kld_grants g;
    bool have_data = kld_data_dir_path(d->name, data, sizeof data) == 0;
    int rc = kld_grants_parse(&g, grants, have_data ? data : NULL, err, sizeof err);
    if (rc) return rc;
    kld_grants_free(&d->grants);
    d->grants = g;
    for (uint32_t i = 0; i < d->k.n_imports; i++) {
        kld_imp *imp = &d->imports[i];
        if (imp->denied && (g.caps & imp->denied->cap)) imp->api = imp->denied, imp->denied = NULL;
    }
    return 0;
}

bool kld_request_permission(kld_domain *d, uint32_t cap)
{
    static const struct { uint32_t cap; const char *grant, *what; } G[] = {
        {KLD_CAP_UI, "ui", "open windows"},
        {KLD_CAP_NET, "net", "use the network"},
        {KLD_CAP_SPAWN, "spawn", "start other programs"},
        {KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, "fs:read:/ fs:write:~", "read all files and change the files in your folder"},
        {KLD_CAP_FS_READ, "fs:read:/", "read all files"},
        {KLD_CAP_FS_WRITE, "fs:write:~", "change the files in your folder"},
        {KLD_CAP_TIME, "time", "read the clock"},
        {KLD_CAP_LOG, "log", "write to the system log"},
        {KLD_CAP_PROCS, "procs", "see and end other programs"},
        {KLD_CAP_POLICY, "policy", "change the permissions of programs"},
        {KLD_CAP_SYSLOG, "syslog", "read the system log"},
        {KLD_CAP_INSTALL, "install", "install programs"},
    };
    if (!cap || (d->denied_told & cap) == cap) return false; /* asked (or told) once per run */
    d->denied_told |= cap;
    const char *grant = "?", *what = "do this";
    for (usize i = 0; i < K_ARRAY_LEN(G); i++)
        if (G[i].cap == cap) { grant = G[i].grant, what = G[i].what; break; }
    /* whose permissions: the installed name, the signing key, else the exact file */
    char who[160], key[200], kp[PATH_MAX], now[300] = "";
    const char *file = k_path_from_host(d->path, kp, sizeof kp) ? kp : d->path;
    if (d->installed) snprintf(who, sizeof who, "%s", d->name);
    else if (d->signer[0]) snprintf(who, sizeof who, "key:%s", d->signer);
    else snprintf(who, sizeof who, "%.150s", file);
    snprintf(key, sizeof key, "%s", who);
    if (!d->installed && !d->signer[0]) {
        char hex[65];
        kld_domain_hash(d, hex);
        snprintf(key, sizeof key, "sha256:%s", hex);
    }
    if (d->installed) kld_policy_effective(d->name, now, sizeof now);
    else if (!kld_policy_get(key, now, sizeof now)) snprintf(now, sizeof now, "log,time");
    for (char *c = now; *c; c++) if (*c == ',') *c = ' ';
    char want[400];
    snprintf(want, sizeof want, "%s%s%s", now, *now ? " " : "", grant); /* allow replaces: keep what it has */
    if (g_asker && ku_may_administer()) { /* permissions are the whole system's: an administrator decides */
        char text[900];
        if (d->installed)
            snprintf(text, sizeof text, "The program \"%s\" wants to %s.\n\nAllow it from now on?", d->name, what);
        else if (d->signer[0])
            snprintf(text, sizeof text, "%s wants to %s.\n\nProgram: %.200s\nSigned with key %s (sign -k shows your key).\n\n"
                     "Allow this for every program signed with this key?", d->name, what, file, d->signer);
        else
            snprintf(text, sizeof text, "%s wants to %s.\n\nProgram: %.200s (not signed)\n\n"
                     "Allow this for exactly this file? A changed file asks again.", d->name, what, file);
        K_INFO("loader", "%s: asking the user to allow %s (%s)", d->name, grant, key);
        if (g_asker("Permission", text)) {
            char err[256] = "";
            int rc = kld_policy_set(key, want, err, sizeof err);
            if (!rc) rc = regrant(d, want);
            if (!rc) {
                k_seclog(K_SEC_SUCCESS, "Permission", d->name, "the user allowed it to %s (%s may now: %s)", what, key, want);
                d->denied_told &= ~cap;
                return true;
            }
            K_WARN("loader", "%s: allowing %s failed: %s", d->name, grant, *err ? err : strerror(-rc));
        }
    }
    char msg[700];
    if (!ku_may_administer())
        snprintf(msg, sizeof msg, "%s: not allowed to %s. An administrator can allow it: allow %s %s\n", d->name, what, who, want);
    else snprintf(msg, sizeof msg, "%s: not allowed to %s. To allow it: allow %s %s\n", d->name, what, who, want);
    k_seclog(K_SEC_FAILURE, "Permission", d->name, "not allowed to %s (%s)", what, g_asker && ku_may_administer() ? "the user said no" : "no one asked");
    kld_stream *err = kld_file_stream(d, 2);
    if (err) kld_stream_write(err, msg, strlen(msg));
    return false;
}

int kld_fs_removable(kld_domain *d, const char *path)
{
    if (holds_appdata(d, path)) return -EACCES;
    int pfd;
    char base[NAME_MAX + 1];
    int rc = open_parent(d, path, &pfd, base, sizeof base);
    if (rc) return rc;
    struct stat st;
    rc = fstatat(pfd, base, &st, AT_SYMLINK_NOFOLLOW) ? -errno : 0;
    close(pfd);
    return rc;
}

int kld_fs_rename(kld_domain *d, const char *from, const char *to)
{
    if (holds_appdata(d, from) || holds_appdata(d, to)) return -EACCES;
    int a, b;
    char ba[NAME_MAX + 1], bb[NAME_MAX + 1];
    int rc = open_parent(d, from, &a, ba, sizeof ba);
    if (rc) return rc;
    if ((rc = open_parent(d, to, &b, bb, sizeof bb))) { close(a); return rc; }
    rc = renameat(a, ba, b, bb) ? -errno : 0;
    close(a), close(b);
    return rc;
}

/* Host path a domain path resolves to (tests, diagnostics). With create the
 * file is created in the first writable root. */
int kld_fs_resolve(kld_domain *d, const char *path, bool write, bool create, char *out, usize outsize)
{
    int fd = kld_fs_open(d, path, create ? (O_WRONLY | O_CREAT) : O_PATH, write);
    if (fd < 0) return fd;
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, out, outsize - 1);
    close(fd);
    if (n < 0) return -errno;
    out[n] = 0;
    return 0;
}
