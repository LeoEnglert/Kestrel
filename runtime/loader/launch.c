/* Starting a program by name (ADR-0015): the one way programs are started,
 * from the Start menu, the console window and kestrel.proc.spawn alike.
 *
 * A name is looked up in /system/programs/NAME.kxe, then
 * /programs/NAME/NAME.kxe. The program gets the permissions saved for it
 * (allow), else the ones Kestrel ships for it: never those of whoever starts
 * it. Any program, also one started by path ("./tool.kxe"), gets the
 * permissions allowed for its exact contents (sha256:HASH) or for the key
 * that signed it (key:ID, KST-46), else "log,time": a file a user or program
 * wrote cannot borrow the permissions of an installed program by taking its
 * name, and a changed file loses what was allowed for it. A signed program
 * whose signature does not match is not started. The file is read once:
 * the bytes checked are the bytes loaded. */
#include "core/seclog.h"
#include "loader/users.h"
#include "loader/loader_impl.h"

#include "core/core.h"
#include "core/paths.h"
#include "verifier/cache.h"

#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static bool is_file(const char *p)
{
    struct stat st;
    return !stat(p, &st) && S_ISREG(st.st_mode);
}

int kld_find_program(const char *name, const char *cwd, char *host, size_t n, bool *installed)
{
    *installed = false;
    if (strchr(name, '/')) {
        char kp[PATH_MAX];
        if (!k_path_normalize(cwd ? cwd : "/", name, kp, sizeof kp)) return -ENAMETOOLONG;
        k_path_to_host(kp, host, n);
        if (!is_file(host)) { /* /system/programs/cc is cc.kxe (PATH, KST-203) */
            usize hl = strlen(host), kl = strlen(kp);
            const char *b = strrchr(kp, '/') + 1;
            if (strchr(b, '.') || hl + 5 > n || kl + 5 > sizeof kp) return -ENOENT;
            memcpy(host + hl, ".kxe", 5);
            memcpy(kp + kl, ".kxe", 5);
            if (!is_file(host)) return -ENOENT;
        }
        /* an installed program by its path (make starts /system/programs/shell.kxe):
         * the same file as by its name, so the same permissions */
        const char *base = strrchr(kp, '/') + 1;
        size_t bl = strlen(base);
        if (bl > 4 && !strcmp(base + bl - 4, ".kxe")) {
            char stem[KLD_NAME_MAX + 1], inst[PATH_MAX];
            snprintf(stem, sizeof stem, "%.*s", (int)(bl - 4), base);
            if (kld_program_name_ok(stem)) {
                snprintf(inst, sizeof inst, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), stem);
                if (!strcmp(inst, host)) *installed = true;
                snprintf(inst, sizeof inst, "%s/%s/%s.kxe", k_path(KP_PROGRAMS), stem, stem);
                if (!strcmp(inst, host)) *installed = true;
            }
        }
        return 0;
    }
    if (!kld_program_name_ok(name)) return -ENOENT;
    snprintf(host, n, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), name);
    if (is_file(host)) { *installed = true; return 0; }
    snprintf(host, n, "%s/%s/%s.kxe", k_path(KP_PROGRAMS), name, name);
    if (is_file(host)) { *installed = true; return 0; }
    return -ENOENT;
}

static u8 *read_all(const char *path, usize *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    u8 *buf = NULL;
    usize len = 0, cap = 0;
    for (;;) {
        if (len == cap) buf = k_xrealloc(buf, cap = cap * 2 + 65536);
        usize got = fread(buf + len, 1, cap - len, f);
        if (!got) break;
        len += got;
    }
    fclose(f);
    *n = len;
    return buf;
}

/* Programs verified in this session (until ADR-0011's store exists, KST-211):
 * a file is known by its identity: device, inode, size, modification and
 * change time, the same before and after it was read. Writing a file changes
 * its change time, which no program can set, so a match is the same bytes
 * and the verifier need not run again (7 s for WebKit). Hard links are one
 * file: WebKit's processes are the browser. Kept in the runtime's memory only. */
typedef struct { dev_t dev; ino_t ino; off_t size; struct timespec mtime, ctime; } file_id;
static file_id g_verified[64];
static int g_nverified, g_next_verified;

static bool same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static bool id_is(const file_id *f, const struct stat *st)
{
    return f->dev == st->st_dev && f->ino == st->st_ino && f->size == st->st_size &&
           f->mtime.tv_sec == st->st_mtim.tv_sec && f->mtime.tv_nsec == st->st_mtim.tv_nsec &&
           f->ctime.tv_sec == st->st_ctim.tv_sec && f->ctime.tv_nsec == st->st_ctim.tv_nsec;
}

static bool verified_before(const struct stat *st)
{
    for (int i = 0; i < g_nverified; i++)
        if (id_is(&g_verified[i], st)) return true;
    return false;
}

static void remember_verified(const struct stat *st)
{
    if (verified_before(st)) return;
    file_id *f = &g_verified[g_next_verified];
    g_next_verified = (g_next_verified + 1) % (int)K_ARRAY_LEN(g_verified);
    if (g_nverified < (int)K_ARRAY_LEN(g_verified)) g_nverified++;
    *f = (file_id){ st->st_dev, st->st_ino, st->st_size, st->st_mtim, st->st_ctim };
}

/* the slow parts of a launch run on a helper thread (sched_offload), so
 * other programs keep running: reading the file, its signature and hash,
 * the verifier, and making the shared read-only copy */
typedef struct {
    const char *host;
    bool installed;
    kld_image *im;
    int read_err;
    bool known;             /* unchanged while read: after is its identity */
    struct stat after;
    int sig;
    char signer[17], hex[65];
    bool verify, stored;
    kv_result vr;
    int prep;
} launch_work;

static void launch_read(void *p)
{
    launch_work *w = p;
    struct stat before;
    w->known = !stat(w->host, &before);
    w->im = kld_image_read(w->host, &w->read_err);
    if (!w->im) return;
    usize n;
    kld_image_bytes(w->im, &n);
    w->known = w->known && !stat(w->host, &w->after) && same_file(&before, &w->after) && (usize)w->after.st_size == n;
    w->sig = kld_image_signature(w->im, w->signer);
    if (!w->installed && w->sig >= 0) kld_image_hex(w->im, w->hex); /* its grants may be by hash */
}

static void launch_verify(void *p)
{
    launch_work *w = p;
    usize n;
    const u8 *bytes = kld_image_bytes(w->im, &n);
    kv_kxe k;
    kv_kxe_result kr = kv_kxe_parse(bytes, n, &k);
    if (!w->verify) w->vr = (kv_result){.rule = KV_OK};
    else if (kr.err) w->vr = (kv_result){KV_R_CONTAINER, (uint32_t)kr.offset, (uint32_t)kr.err};
    else w->vr = kld_verify_with_store(kld_verify_store_path(), bytes, n, &w->stored); /* remembered across starts (ADR-0011) */
    if (w->vr.rule == KV_OK) w->prep = kld_image_prepare(w->im, true);
}

kld_domain *kld_launch(const char *name, int argc, const char *const *argv, const char *cwd,
                       kld_stream *in, kld_stream *out, kld_stream *errs, char *err, size_t errsize)
{
    char host[PATH_MAX];
    bool installed;
    if (kld_find_program(name, cwd, host, sizeof host, &installed)) {
        snprintf(err, errsize, "program not found");
        return NULL;
    }
    char stem[KLD_NAME_MAX];
    const char *base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    snprintf(stem, sizeof stem, "%s", base);
    char *dot = strrchr(stem, '.');
    if (dot && !strcmp(dot, ".kxe")) *dot = 0;
    /* the login screen (KST-238): nothing starts before someone signs in
     * but the system's login and screen saver (not a program of that name
     * elsewhere: only from /system/programs) */
    if (ku_locked()) {
        char sys[PATH_MAX];
        struct stat a, b;
        bool allowed = (!strcmp(stem, "login") || !strcmp(stem, "scrnsave")) &&
                       snprintf(sys, sizeof sys, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), stem) < (int)sizeof sys &&
                       !stat(sys, &a) && !stat(host, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
        if (!allowed) {
            snprintf(err, errsize, "nobody is signed in");
            k_seclog(K_SEC_FAILURE, "Launch", stem, "refused to start at the login screen");
            return NULL;
        }
    }
    launch_work w = {.host = host, .installed = installed};
    struct stat now;
    kld_image *live = !stat(host, &now) ? kld_image_find(&now) : NULL;
    if (live) { /* running already (WebKit's helpers): verified, shared, not read again */
        w.im = kld_image_ref(live);
        w.known = true;
        w.after = now;
        w.sig = kld_image_signature(live, w.signer);
        if (!installed && w.sig >= 0) kld_image_hex(live, w.hex);
    } else {
        if (!kld_memguard_allows((u64)now.st_size * 2)) { /* its file and its shared copy */
            snprintf(err, errsize, "not enough free memory to start it");
            return NULL;
        }
        sched_offload(launch_read, &w);
        if (!w.im) {
            snprintf(err, errsize, "cannot read the program: %s", strerror(-w.read_err));
            return NULL;
        }
    }
    kld_image *im = w.im;
    if (w.sig < 0) {
        snprintf(err, errsize, "the signature does not match: the program was changed after it was signed");
        k_seclog(K_SEC_FAILURE, "Launch", stem, "refused to start: %s", err);
        kld_image_unref(im);
        return NULL;
    }
    char grants[1024];
    kld_policy_grants(stem, installed, w.hex, w.signer, grants, sizeof grants);
    if (!live) {
        w.verify = !(w.known && verified_before(&w.after));
        sched_offload(launch_verify, &w);
        if (w.vr.rule != KV_OK || w.prep) {
            if (w.prep) snprintf(err, errsize, "cannot load the program: %s", strerror(-w.prep));
            else if (w.vr.rule == KV_R_CONTAINER)
                snprintf(err, errsize, "verifier: container rejected: %s at offset %u", kv_kxe_err_name((kv_kxe_err)w.vr.index), w.vr.offset);
            else
                snprintf(err, errsize, "verifier: rejected: %s at code offset %u", kv_rule_name(w.vr.rule), w.vr.offset);
            if (!w.prep) k_seclog(K_SEC_FAILURE, "Launch", stem, "refused to start: %s", err);
            kld_image_unref(im);
            return NULL;
        }
        usize n;
        kld_image_bytes(im, &n);
        if (w.verify) K_INFO("loader", "verified %s (%zu bytes)%s", host, n, w.stored ? " [remembered]" : "");
        else K_INFO("loader", "%s: verified earlier in this session", host);
        if (w.known) {
            remember_verified(&w.after);
            kld_image_key(im, &w.after); /* shared by the next domains of this file */
        }
    }
    kld_opts o = { .name = stem, .grants = grants, .cwd = cwd, .verified = true };
    kld_domain *d = kld_load_shared(im, &o, err, errsize);
    kld_image_unref(im);
    if (!d) return NULL;
    snprintf(d->path, sizeof d->path, "%.1000s", host);
    d->installed = installed;
    if (w.signer[0]) snprintf(d->signer, sizeof d->signer, "%s", w.signer);
    kld_domain_set_stdio(d, in, out, errs);
    int rc = kld_domain_start_argv(d, NULL, argc, argv);
    if (rc) {
        snprintf(err, errsize, "cannot start: %s", strerror(-rc));
        kld_domain_free(d);
        return NULL;
    }
    return d;
}


/* Copies `from` to `to` if they differ, atomically (write to.new, rename).
 * Returns 0 or -1. */
static int install_file(const char *from, const char *to)
{
    usize na, nb;
    u8 *a = read_all(from, &na), *b = read_all(to, &nb);
    bool same = a && b && na == nb && !memcmp(a, b, na);
    free(b);
    if (!a) return -1;
    int rc = 0;
    if (!same) {
        char tmp[PATH_MAX + 8];
        snprintf(tmp, sizeof tmp, "%s.new", to);
        FILE *f = fopen(tmp, "wb");
        bool ok = f && fwrite(a, 1, na, f) == na;
        if (f && fclose(f)) ok = false;
        if (!ok || rename(tmp, to)) { unlink(tmp); rc = -1; }
    }
    free(a);
    return rc;
}

/* Copies the built programs (*.kxe of src) into /system/programs and the
 * system files they need (src/config/ *, e.g. the CA certificates) into
 * /system/config, where they differ. Returns how many failed. */
/* Copy the tree `from` into `to` (folders created, changed files replaced). */
static int install_tree(const char *from, const char *to, int depth)
{
    DIR *d = opendir(from);
    if (!d || depth > 8) {
        if (d) closedir(d);
        return 1;
    }
    mkdir(to, 0755);
    int failed = 0;
    struct dirent *e;
    char a[PATH_MAX], b[PATH_MAX];
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (snprintf(a, sizeof a, "%s/%s", from, e->d_name) >= (int)sizeof a ||
            snprintf(b, sizeof b, "%s/%s", to, e->d_name) >= (int)sizeof b) {
            failed++;
            continue;
        }
        struct stat st;
        if (stat(a, &st)) failed++;
        else if (S_ISDIR(st.st_mode)) failed += install_tree(a, b, depth + 1);
        else if (install_file(a, b)) failed++;
    }
    closedir(d);
    return failed;
}

int kld_install_programs(const char *src)
{
    DIR *d = opendir(src);
    if (!d) return -1;
    int failed = 0;
    struct dirent *e;
    char from[PATH_MAX], to[PATH_MAX];
    /* one program under several names (hard links: WebKit's processes are
     * the browser) stays one file */
    struct { dev_t dev; ino_t ino; char to[PATH_MAX]; } seen[8];
    int nseen = 0;
    while ((e = readdir(d))) {
        usize l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".kxe")) continue;
        if (snprintf(from, sizeof from, "%s/%s", src, e->d_name) >= (int)sizeof from ||
            snprintf(to, sizeof to, "%s/%s", k_path(KP_SYSTEM_PROGRAMS), e->d_name) >= (int)sizeof to) {
            failed++;
            continue;
        }
        struct stat sa, sb, sc;
        int i = 0;
        bool linked = !stat(from, &sa) && sa.st_nlink > 1;
        while (linked && i < nseen && (seen[i].dev != sa.st_dev || seen[i].ino != sa.st_ino)) i++;
        if (linked && i < nseen) { /* another name of a program installed above */
            if (!stat(to, &sb) && !stat(seen[i].to, &sc) && sb.st_dev == sc.st_dev && sb.st_ino == sc.st_ino) continue;
            char tmp[PATH_MAX + 8];
            snprintf(tmp, sizeof tmp, "%s.new", to);
            unlink(tmp);
            if (link(seen[i].to, tmp) || rename(tmp, to)) { unlink(tmp); failed++; }
            continue;
        }
        if (install_file(from, to)) { failed++; continue; }
        if (linked && nseen < (int)K_ARRAY_LEN(seen)) {
            seen[nseen].dev = sa.st_dev, seen[nseen].ino = sa.st_ino;
            snprintf(seen[nseen++].to, PATH_MAX, "%s", to);
        }
    }
    closedir(d);
    char cfg[PATH_MAX];
    snprintf(cfg, sizeof cfg, "%s/config", src);
    if ((d = opendir(cfg))) {
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            if (snprintf(from, sizeof from, "%s/%s", cfg, e->d_name) >= (int)sizeof from ||
                snprintf(to, sizeof to, "%s/%s", k_path(KP_CONFIG), e->d_name) >= (int)sizeof to || install_file(from, to))
                failed++;
        }
        closedir(d);
    }
    snprintf(cfg, sizeof cfg, "%s/sdk", src); /* cc's headers, libraries, examples */
    struct stat st;
    if (!stat(cfg, &st) && S_ISDIR(st.st_mode)) failed += install_tree(cfg, k_path(KP_SDK), 0);
    snprintf(cfg, sizeof cfg, "%s/lang", src); /* string tables (KST-56) */
    if (!stat(cfg, &st) && S_ISDIR(st.st_mode)) {
        char to2[PATH_MAX];
        snprintf(to2, sizeof to2, "%s/lang", k_path(KP_SYSTEM));
        failed += install_tree(cfg, to2, 0);
    }
    snprintf(cfg, sizeof cfg, "%s/src", src); /* the programs' sources: they build inside Kestrel (KST-172) */
    if (!stat(cfg, &st) && S_ISDIR(st.st_mode)) {
        char to2[PATH_MAX];
        snprintf(to2, sizeof to2, "%s/src", k_path(KP_SYSTEM));
        failed += install_tree(cfg, to2, 0);
    }
    snprintf(cfg, sizeof cfg, "%s/data", src); /* shared data of programs (ICU, KST-198) */
    if (!stat(cfg, &st) && S_ISDIR(st.st_mode)) {
        char to2[PATH_MAX];
        snprintf(to2, sizeof to2, "%s/data", k_path(KP_SYSTEM));
        failed += install_tree(cfg, to2, 0);
    }
    return failed;
}

/* Hosted: the programs built next to the runtime (build/programs). */
int kld_install_built_programs(void)
{
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 16);
    if (n <= 0) return -1;
    exe[n] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash) return -1;
    snprintf(slash, sizeof exe - (usize)(slash - exe), "/programs");
    return kld_install_programs(exe);
}

/* ---- installing programs (KST-30) ------------------------------------------- */
static void (*g_changed)(void *ud);
static void *g_changed_ud;

void kld_on_programs_changed(void (*fn)(void *ud), void *ud)
{
    g_changed = fn;
    g_changed_ud = ud;
}

int kld_program_install(const uint8_t *image, size_t size, const char *name, char *err, size_t errsize)
{
    if (err && errsize) err[0] = 0;
    if (!kld_program_name_ok(name)) { snprintf(err, errsize, "a program name has letters, digits, - and _"); return -EINVAL; }
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(path, sizeof path, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), name);
    if (is_file(path)) { snprintf(err, errsize, "%s is a Kestrel program; choose another name", name); return -EEXIST; }
    /* only images the verifier accepts */
    bool cached;
    kv_result vr = kv_verify_cached(NULL, image, size, &cached);
    if (vr.rule != KV_OK) { snprintf(err, errsize, "not a verified Kestrel program (.kxe)"); return -ENOEXEC; }
    int n = snprintf(path, sizeof path, "%s/%s", k_path(KP_PROGRAMS), name);
    if (n < 0 || n >= (int)sizeof path) return -ENAMETOOLONG;
    mkdir(k_path(KP_PROGRAMS), 0755);
    if (mkdir(path, 0755) && errno != EEXIST) return -errno;
    snprintf(path + n, sizeof path - (usize)n, "/%s.kxe", name);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -errno;
    bool ok = fwrite(image, 1, size, f) == size;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, path)) { unlink(tmp); return -EIO; }
    k_seclog(K_SEC_INFO, "Install", name, "installed as /programs/%s", name);
    if (g_changed) g_changed(g_changed_ud);
    return 0;
}

/* ---- your own build as the system's (KST-174) -------------------------------
 * An administrator's sysupdate replaces system programs with ones built inside
 * Kestrel: verified, signed (by any key: the build's), the one before kept in
 * /system/programs.prev (undo puts it back). The runtime goes to
 * /system/kestrel.new and runs on trial at the next start (init.c). */
static void prev_dir(char *out, size_t n) { snprintf(out, n, "%s/programs.prev", k_path(KP_SYSTEM)); }

int kld_system_install(const uint8_t *image, size_t size, const char *name, char *err, size_t errsize)
{
    if (err && errsize) err[0] = 0;
    if (!kld_program_name_ok(name)) { snprintf(err, errsize, "a program name has letters, digits, - and _"); return -EINVAL; }
    bool cached;
    kv_result vr = kv_verify_cached(NULL, image, size, &cached);
    if (vr.rule != KV_OK) { snprintf(err, errsize, "not a verified Kestrel program (.kxe)"); return -ENOEXEC; }
    char grants[512], signer[17] = "";
    int rc = kld_policy_for_image(image, size, name, false, grants, sizeof grants, signer, err, errsize);
    if (rc < 0) return rc;
    if (!signer[0]) { snprintf(err, errsize, "not signed: a system program carries its builder's signature (sign)"); return -EPERM; }
    char path[PATH_MAX], tmp[PATH_MAX + 8], prev[PATH_MAX + 80], pdir[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), name);
    prev_dir(pdir, sizeof pdir);
    snprintf(prev, sizeof prev, "%s/%s.kxe", pdir, name);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -errno;
    bool ok = fwrite(image, 1, size, f) == size;
    ok &= fclose(f) == 0;
    if (!ok) { unlink(tmp); return -EIO; }
    if (is_file(path)) { /* the one before stays: a second name for its file */
        mkdir(pdir, 0755);
        unlink(prev);
        if (link(path, prev)) { int e = errno; unlink(tmp); snprintf(err, errsize, "cannot keep the old one"); return -e; }
    }
    if (rename(tmp, path)) { int e = errno; unlink(tmp); return -e; }
    k_seclog(K_SEC_SUCCESS, "Install", name, "your build is now the system program (key:%s; the old one in %s)", signer, pdir);
    return 0;
}

int kld_system_undo(const char *name)
{
    if (!kld_program_name_ok(name)) return -EINVAL;
    char path[PATH_MAX], prev[PATH_MAX + 80], pdir[PATH_MAX];
    prev_dir(pdir, sizeof pdir);
    snprintf(prev, sizeof prev, "%s/%s.kxe", pdir, name);
    snprintf(path, sizeof path, "%s/%s.kxe", k_path(KP_SYSTEM_PROGRAMS), name);
    if (!is_file(prev)) return -ENOENT;
    if (rename(prev, path)) return -errno;
    k_seclog(K_SEC_INFO, "Install", name, "the system program before your build is back");
    return 0;
}

int kld_runtime_install(const uint8_t *image, size_t size, char *err, size_t errsize)
{
    if (err && errsize) err[0] = 0;
    /* a 64-bit x86 Linux program (cc --linux builds it static) */
    if (size < 64 || memcmp(image, "\x7f" "ELF", 4) || image[4] != 2 || image[18] != 62 || image[19] != 0) {
        snprintf(err, errsize, "not a runtime (an x86-64 Linux program: make kestrel in /system/src)");
        return -ENOEXEC;
    }
    char nw[PATH_MAX], tmp[PATH_MAX + 8], other[PATH_MAX];
    snprintf(nw, sizeof nw, "%s.new", k_path(KP_RUNTIME));
    snprintf(tmp, sizeof tmp, "%s.tmp", nw);
    int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0755);
    if (fd < 0) return -errno;
    usize done = 0;
    while (done < size) {
        ssize_t w = write(fd, image + done, size - done);
        if (w <= 0) break;
        done += (usize)w;
    }
    bool ok = done == size && !fsync(fd);
    close(fd);
    if (!ok || rename(tmp, nw)) { unlink(tmp); return -EIO; }
    snprintf(other, sizeof other, "%s.trial", k_path(KP_RUNTIME)), unlink(other);
    snprintf(other, sizeof other, "%s.failed", k_path(KP_RUNTIME)), unlink(other);
    k_seclog(K_SEC_SUCCESS, "Install", "kestrel", "your runtime runs on trial at the next start (%s)", nw);
    return 0;
}

int kld_system_status(char *out, size_t cap)
{
    size_t o = 0;
    out[0] = 0;
    static const char *const kinds[] = {".new", ".trial", ".failed", ".prev"};
    for (int i = 0; i < 4; i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof p, "%s%s", k_path(KP_RUNTIME), kinds[i]);
        if (!access(p, F_OK) && o < cap) o += (size_t)snprintf(out + o, cap - o, "runtime%s\n", kinds[i]);
    }
    char pdir[PATH_MAX];
    prev_dir(pdir, sizeof pdir);
    DIR *d = opendir(pdir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        usize l = strlen(e->d_name);
        if (l > 4 && !strcmp(e->d_name + l - 4, ".kxe") && o < cap)
            o += (size_t)snprintf(out + o, cap - o, "prev %.*s\n", (int)(l - 4), e->d_name);
    }
    if (d) closedir(d);
    return (int)K_MIN(o, cap);
}

int kld_program_remove(const char *name)
{
    if (!kld_program_name_ok(name)) return -EINVAL;
    char dir[PATH_MAX], path[PATH_MAX + 80];
    snprintf(dir, sizeof dir, "%s/%s", k_path(KP_PROGRAMS), name);
    snprintf(path, sizeof path, "%s/%s.kxe", dir, name);
    if (unlink(path)) return -errno;
    rmdir(dir); /* only when nothing else is in it */
    kld_policy_clear(name); /* a later program of that name starts without them */
    k_seclog(K_SEC_INFO, "Install", name, "removed (and its permissions)");
    if (g_changed) g_changed(g_changed_ud);
    return 0;
}

static int name_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void kld_installed_programs(void (*fn)(const char *name, bool windowed, void *ud), void *ud)
{
    DIR *d = opendir(k_path(KP_PROGRAMS));
    if (!d) return;
    char *names[256];
    usize n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < K_ARRAY_LEN(names))
        if (kld_program_name_ok(e->d_name)) names[n++] = k_xstrdup(e->d_name);
    closedir(d);
    if (n) qsort(names, n, sizeof *names, name_cmp);
    for (usize i = 0; i < n; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s/%s.kxe", k_path(KP_PROGRAMS), names[i], names[i]);
        usize len;
        u8 *img = is_file(path) ? read_all(path, &len) : NULL;
        kv_kxe k;
        bool windowed = false;
        if (img && kv_kxe_parse(img, len, &k).err == KV_KXE_OK)
            for (uint32_t j = 0; j < k.n_imports && !windowed; j++) {
                kv_kxe_import im;
                const char *mod, *nm;
                windowed = kv_kxe_get_import(&k, j, &im).err == KV_KXE_OK && kv_kxe_string(&k, im.module, &mod).err == KV_KXE_OK &&
                           kv_kxe_string(&k, im.name, &nm).err == KV_KXE_OK && !strcmp(mod, "kestrel.ui") && !strcmp(nm, "window");
            }
        if (img) fn(names[i], windowed, ud);
        free(img);
        free(names[i]);
    }
}
