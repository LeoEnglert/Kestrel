/* Runtime API, second part (ADR-0015, docs/spec/runtime-api.md §5-9): what
 * a program needs to be a shell, a file tool or a desktop program without
 * being trusted. Every function here is linked only with its grant:
 *
 *   kestrel.krt.exit        always            end the program now
 *   kestrel.fs.*  extras    fs grants         stat, list, mkdir, remove, rename,
 *                                             getcwd, chdir, datadir
 *   kestrel.proc.*          spawn / procs     start programs (they get their OWN
 *                                             permissions, never the caller's),
 *                                             wait, kill, pipes; list / end any
 *   kestrel.policy.*        policy            read and change permissions
 *   kestrel.net.*           net               status, DNS lookup, HTTP GET
 *   kestrel.sys.log_read    syslog            the system log
 *
 * Handlers run on the calling program's task; blocking ones (wait, read on a
 * pipe, network) block only that task. */
#include "core/seclog.h"
#include "loader/loader_impl.h"
#include "loader/users.h"

#include "core/core.h"
#include "core/paths.h"
#include "net/net.h"
#include "net/wifi.h"
#include "verifier/kxe.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <sys/statvfs.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---- helpers --------------------------------------------------------------- */
static int str_arg(kld_domain *d, uint64_t off, char *buf, usize n) { return kld_mem_str(d, (uint32_t)off, buf, n); }

/* Copies `len` bytes of text to the domain's buffer (truncated to cap, NUL
 * terminated when there is room). Returns len (the full size). */
static int64_t put_text(kld_domain *d, uint64_t off, uint64_t cap, const char *text, usize len)
{
    if (cap > KV_WINDOW_SIZE) return -EINVAL;
    if (!cap) return (int64_t)len;
    char *p = kld_mem_ptr(d, (uint32_t)off, (usize)cap);
    if (!p) return -EFAULT;
    usize n = len < cap ? len : (usize)cap;
    memcpy(p, text, n);
    if (n < cap) p[n] = 0;
    return (int64_t)len;
}

/* ---- kestrel.krt.exit ------------------------------------------------------- */
static int64_t api_exit(kld_domain *d, const uint64_t *a)
{
    d->state = KLD_EXITED;
    d->exit_code = (int)(int32_t)a[0];
    sched_exit();
}

/* ---- kestrel.fs extras -------------------------------------------------------- */
typedef struct { int64_t size, mtime_ms; int32_t type, pad; } k_stat_t;

static int64_t api_stat(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    if (rc) return rc;
    k_stat_t *out = kld_mem_ptr(d, (uint32_t)a[1], sizeof *out);
    if (!out) return -EFAULT;
    int fd = kld_fs_open(d, path, O_PATH, false);
    if (fd < 0) return fd;
    struct stat st;
    rc = fstat(fd, &st) ? -errno : 0;
    close(fd);
    if (rc) return rc;
    k_stat_t r = { (int64_t)st.st_size, (int64_t)st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000,
                   S_ISREG(st.st_mode) ? 1 : S_ISDIR(st.st_mode) ? 2 : 3, 0 };
    memcpy(out, &r, sizeof r);
    return 0;
}

/* touch(path): set a file's or folder's modification time to now */
static int64_t api_touch(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    if (rc) return rc;
    int fd = kld_fs_open(d, path, O_RDONLY, true); /* write permission is checked */
    if (fd < 0) return fd;
    rc = futimens(fd, NULL) ? -errno : 0;
    close(fd);
    return rc;
}

/* space(path, out[2]): the disk holding path: total and free bytes (df) */
static int64_t api_space(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    if (rc) return rc;
    int64_t *out = kld_mem_ptr(d, (uint32_t)a[1], 2 * sizeof *out);
    if (!out) return -EFAULT;
    int fd = kld_fs_open(d, path, O_PATH, false);
    if (fd < 0) return fd;
    struct statvfs sv;
    rc = fstatvfs(fd, &sv) ? -errno : 0;
    close(fd);
    if (rc) return rc;
    int64_t r[2] = { (int64_t)sv.f_blocks * (int64_t)sv.f_frsize, (int64_t)sv.f_bavail * (int64_t)sv.f_frsize };
    memcpy(out, r, sizeof r);
    return 0;
}

static int name_cmp(const void *x, const void *y) { return strcmp(*(char *const *)x + 2, *(char *const *)y + 2); }

/* "d name\n" / "f name\n" / "o name\n", sorted, with the domain's own
 * permissions; *out is malloc'd (NUL-terminated), returns its length. */
int64_t kld_fs_list(kld_domain *d, const char *path, char **out)
{
    *out = NULL;
    int fd = kld_fs_open(d, path, O_RDONLY | O_DIRECTORY, false);
    if (fd < 0) return fd;
    /* Kestrel's top folder: Linux's own folders there (devices, the kernel's
     * views, its start files) are not shown: /system, /programs, /users are */
    struct stat here, top;
    bool is_top = !fstat(fd, &here) && !stat(k_path(KP_ROOT), &top) && here.st_dev == top.st_dev && here.st_ino == top.st_ino;
    static const char *const HIDDEN[] = { "boot", "dev", "proc", "sys", "run", "tmp", "lost+found", "mnt", "media", "root" };
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return -errno; }
    char **names = NULL;
    usize n = 0, cap = 0, total = 0;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strchr(e->d_name, '\n')) continue;
        bool hide = false;
        for (usize i = 0; is_top && i < K_ARRAY_LEN(HIDDEN); i++) hide |= !strcmp(e->d_name, HIDDEN[i]);
        if (hide) continue;
        struct stat st;
        char t = 'o';
        if (!fstatat(dirfd(dir), e->d_name, &st, 0)) t = S_ISDIR(st.st_mode) ? 'd' : S_ISREG(st.st_mode) ? 'f' : 'o';
        if (n == cap) names = k_xrealloc(names, (cap = cap * 2 + 64) * sizeof *names);
        usize l = strlen(e->d_name);
        names[n] = k_xmalloc(l + 4);
        names[n][0] = t, names[n][1] = ' ';
        memcpy(names[n] + 2, e->d_name, l);
        names[n][l + 2] = '\n', names[n][l + 3] = 0;
        total += l + 3;
        n++;
    }
    closedir(dir);
    if (n) qsort(names, n, sizeof *names, name_cmp);
    char *text = k_xmalloc(total + 1);
    usize at = 0;
    for (usize i = 0; i < n; i++) {
        usize l = strlen(names[i]);
        memcpy(text + at, names[i], l);
        at += l;
        free(names[i]);
    }
    free(names);
    text[total] = 0;
    *out = text;
    return (int64_t)total;
}

static int64_t api_list(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX], *text;
    int rc = str_arg(d, a[0], path, sizeof path);
    if (rc) return rc;
    int64_t n = kld_fs_list(d, path, &text);
    if (n < 0) return n;
    int64_t r = put_text(d, a[1], a[2], text, (usize)n);
    free(text);
    return r;
}

static int64_t api_mkdir(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    return rc ? rc : kld_fs_mkdir(d, path);
}

static int64_t api_removable(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    return rc ? rc : kld_fs_removable(d, path);
}

static int64_t api_remove(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    return rc ? rc : kld_fs_remove(d, path);
}

static int64_t api_rename(kld_domain *d, const uint64_t *a)
{
    char from[PATH_MAX], to[PATH_MAX];
    int rc = str_arg(d, a[0], from, sizeof from);
    if (!rc) rc = str_arg(d, a[1], to, sizeof to);
    return rc ? rc : kld_fs_rename(d, from, to);
}

static int64_t api_getcwd(kld_domain *d, const uint64_t *a)
{
    const char *c = d->cwd ? d->cwd : "/";
    usize l = strlen(c);
    if (a[1] <= l) return -ERANGE;
    return put_text(d, a[0], a[1], c, l);
}

static int64_t api_chdir(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX], full[PATH_MAX];
    int rc = str_arg(d, a[0], path, sizeof path);
    if (rc) return rc;
    if (!k_path_normalize(d->cwd ? d->cwd : "/", path, full, sizeof full)) return -ENAMETOOLONG;
    int fd = kld_fs_open(d, full, O_PATH | O_DIRECTORY, false);
    if (fd < 0) return fd == -ENOTDIR ? -ENOTDIR : fd;
    close(fd);
    free(d->cwd);
    d->cwd = k_xstrdup(full);
    return 0;
}

static int64_t api_datadir(kld_domain *d, const uint64_t *a)
{
    if (!d->data_kpath) return -ENOENT;
    char host[PATH_MAX]; /* made when the program first asks for it */
    k_path_to_host(d->data_kpath, host, sizeof host);
    kld_mkdirs(host);
    usize l = strlen(d->data_kpath);
    if (a[1] <= l) return -ERANGE;
    return put_text(d, a[0], a[1], d->data_kpath, l);
}

/* ---- kestrel.user (KST-165) ------------------------------------------------ */
/* whoami(buf, cap): the signed-in user's name; returns 1 for an administrator */
static int64_t api_whoami(kld_domain *d, const uint64_t *a)
{
    const char *u = ku_session_user();
    if (!*u) u = "user";
    int64_t rc = put_text(d, a[0], a[1], u, strlen(u));
    return rc < 0 ? rc : ku_may_administer();
}

/* users(buf, cap): "NAME ADMIN PASSWORD FULL NAME\n" lines; the bytes needed */
static int64_t api_users(kld_domain *d, const uint64_t *a)
{
    ku_user u[64];
    int n = ku_list(u, 64);
    if (n < 0) return n;
    char out[64 * 128];
    usize len = 0;
    for (int i = 0; i < n; i++)
        len += (usize)snprintf(out + len, sizeof out - len, "%s %d %d %s\n", u[i].name, u[i].admin, u[i].has_password, u[i].full);
    if (a[1] <= len) return (int64_t)len + 1;
    return put_text(d, a[0], a[1], out, len);
}

static int64_t api_user_add(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char name[64], pw[256], full[64];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (!rc) rc = str_arg(d, a[1], pw, sizeof pw);
    if (!rc) rc = str_arg(d, a[2], full, sizeof full);
    if (rc) return rc;
    rc = ku_add(name, pw, (int32_t)a[3] != 0, full);
    explicit_bzero(pw, sizeof pw);
    if (!rc) k_seclog(K_SEC_INFO, "Accounts", d->name, "added the user %s%s", name, (int32_t)a[3] ? " (administrator)" : "");
    return rc;
}

static int64_t api_user_remove(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char name[64];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (!rc) rc = ku_remove(name);
    if (!rc) k_seclog(K_SEC_INFO, "Accounts", d->name, "removed the user %s", name);
    return rc;
}

/* passwd(name, old, new): your own with the old password; anyone's as an administrator */
static int64_t api_user_passwd(kld_domain *d, const uint64_t *a)
{
    char name[64], old[256], pw[256];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (!rc) rc = str_arg(d, a[1], old, sizeof old);
    if (!rc) rc = str_arg(d, a[2], pw, sizeof pw);
    if (rc) return rc;
    const char *me = *ku_session_user() ? ku_session_user() : "user";
    if (!ku_session_admin() || !strcmp(name, me)) {
        if (strcmp(name, me) && !ku_may_administer()) rc = -EPERM;
        else if (ku_check(name, old)) { sched_sleep_ms(1000); rc = -EACCES; } /* slow down guessing */
    }
    if (!rc) rc = ku_set_password(name, pw);
    explicit_bzero(old, sizeof old);
    explicit_bzero(pw, sizeof pw);
    if (!rc) k_seclog(K_SEC_INFO, "Accounts", d->name, "changed the password of %s", name);
    else if (rc == -EACCES) k_seclog(K_SEC_FAILURE, "Accounts", d->name, "wrong old password for %s", name);
    return rc;
}

static int64_t api_user_admin(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char name[64];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (!rc) rc = ku_set_admin(name, (int32_t)a[1] != 0);
    if (!rc) k_seclog(K_SEC_INFO, "Accounts", d->name, "made %s %s", name, (int32_t)a[1] ? "an administrator" : "a standard user");
    return rc;
}

static void (*g_on_login)(const char *user);
void kld_on_login(void (*fn)(const char *user)) { g_on_login = fn; }

/* login(name, password): signs the user in (the login program) */
static int64_t api_login(kld_domain *d, const uint64_t *a)
{
    char name[64], pw[256];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (!rc) rc = str_arg(d, a[1], pw, sizeof pw);
    if (rc) return rc;
    if (*ku_session_user()) return -EBUSY;
    rc = ku_check(name, pw);
    explicit_bzero(pw, sizeof pw);
    if (rc) {
        k_seclog(K_SEC_FAILURE, "Logon", kld_domain_name(d), "wrong name or password for '%s'", name);
        sched_sleep_ms(1500); /* slow down guessing */
        return -EACCES;
    }
    rc = ku_session_begin(name);
    if (!rc) k_seclog(K_SEC_SUCCESS, "Logon", kld_domain_name(d), "%s signed in", name);
    if (!rc && g_on_login) g_on_login(name);
    return rc;
}

/* ---- kestrel.proc ---------------------------------------------------------- */
#define SPAWN_MAX_ARGS 2048 /* and at most 32 KiB in all: the argument block (kestrel.args.load) */

/* Frees a finished child that nobody waits for any more. */
static void orphan_fn(void *arg)
{
    kld_domain *c = arg;
    kld_domain_wait(c);
    kld_domain_free(c);
}

void kld_children_release(kld_domain *d)
{
    for (usize i = 0; i < KLD_MAX_CHILDREN; i++) {
        kld_domain *c = d->children[i];
        if (!c) continue;
        d->children[i] = NULL;
        if (!sched_spawn(d->sched, "orphan", orphan_fn, c)) kld_domain_free(c); /* no task: best effort */
    }
}

bool kld_children_running(const kld_domain *d)
{
    for (usize i = 0; i < KLD_MAX_CHILDREN; i++)
        if (d->children[i] && d->children[i]->started && !d->children[i]->finished) return true;
    return false;
}

int kld_kill_children(kld_domain *d)
{
    int n = 0;
    for (usize i = 0; i < KLD_MAX_CHILDREN; i++) {
        kld_domain *c = d->children[i];
        if (!c) continue;
        n += kld_kill_children(c); /* grandchildren first: nothing new starts meanwhile */
        n += kld_domain_kill(c) ? 1 : 0;
    }
    return n;
}

/* ---- kestrel.pkg (grant "install", KST-30) ---------------------------------- */
/* install(path, name): the image is read through the program's own read
 * grants, must pass the verifier, and becomes /programs/NAME/NAME.kxe. */
/* A program file, read with the caller's permissions. */
static int read_program(kld_domain *d, const char *path, u8 **img, usize *len)
{
    int fd = kld_fs_open(d, path, O_RDONLY, false);
    if (fd < 0) return fd;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > (off_t)256 << 20) { close(fd); return -EINVAL; }
    *img = k_xmalloc((usize)st.st_size + 1);
    usize got = 0;
    while (got < (usize)st.st_size) {
        ssize_t n = read(fd, *img + got, (usize)st.st_size - got);
        if (n <= 0) break;
        got += (usize)n;
    }
    close(fd);
    if (got != (usize)st.st_size) { free(*img); return -EIO; }
    *len = got;
    return 0;
}

static int64_t api_pkg_install(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM; /* programs are for every user: administrators install them */
    char path[PATH_MAX], name[KLD_NAME_MAX + 1];
    int rc = kld_mem_str(d, (uint32_t)a[0], path, sizeof path);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[1], name, sizeof name);
    if (rc) return rc;
    u8 *img;
    usize got;
    if ((rc = read_program(d, path, &img, &got))) return rc;
    char err[256];
    rc = kld_program_install(img, got, name, err, sizeof err);
    free(img);
    if (rc && err[0]) K_INFO("loader", "domain '%s': install %s: %s", d->name, name, err);
    return rc;
}

/* system(path, name) / system_undo(name) / runtime(path) / system_status(buf, n):
 * your build as the system's (KST-174); administrators only */
static int64_t api_pkg_system(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char path[PATH_MAX], name[KLD_NAME_MAX + 1];
    int rc = kld_mem_str(d, (uint32_t)a[0], path, sizeof path);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[1], name, sizeof name);
    if (rc) return rc;
    u8 *img;
    usize got;
    if ((rc = read_program(d, path, &img, &got))) return rc;
    char err[256];
    rc = kld_system_install(img, got, name, err, sizeof err);
    free(img);
    if (rc && err[0]) K_INFO("loader", "domain '%s': system %s: %s", d->name, name, err);
    return rc;
}

static int64_t api_pkg_system_undo(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char name[KLD_NAME_MAX + 1];
    int rc = kld_mem_str(d, (uint32_t)a[0], name, sizeof name);
    return rc ? rc : kld_system_undo(name);
}

static int64_t api_pkg_runtime(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char path[PATH_MAX];
    int rc = kld_mem_str(d, (uint32_t)a[0], path, sizeof path);
    if (rc) return rc;
    u8 *img;
    usize got;
    if ((rc = read_program(d, path, &img, &got))) return rc;
    char err[256];
    rc = kld_runtime_install(img, got, err, sizeof err);
    free(img);
    if (rc && err[0]) K_INFO("loader", "domain '%s': runtime: %s", d->name, err);
    return rc;
}

static int64_t api_pkg_system_status(kld_domain *d, const uint64_t *a)
{
    char out[8192];
    int n = kld_system_status(out, sizeof out);
    uint32_t cap = (uint32_t)a[1];
    if (cap <= (uint32_t)n) return n + 1;
    char *p = kld_mem_ptr(d, (uint32_t)a[0], (usize)n + 1);
    if (!p) return -EFAULT;
    memcpy(p, out, (usize)n + 1);
    return n;
}

/* identify(path, buf, n): "sha256:HEX\n" and, for a validly signed
 * program, "key:ID\n" (KST-46). -EPERM: signed, but the signature does not
 * match; -ENOEXEC: not a .kxe program. */
static int64_t api_pkg_identify(kld_domain *d, const uint64_t *a)
{
    char path[PATH_MAX];
    int rc = kld_mem_str(d, (uint32_t)a[0], path, sizeof path);
    if (rc) return rc;
    u8 *img;
    usize len;
    if ((rc = read_program(d, path, &img, &len))) return rc;
    kv_kxe k;
    char hex[65], id[17], text[128];
    int pub = kv_kxe_parse(img, len, &k).err ? -2 : kv_kxe_publisher(&k, id);
    kld_image_hash(img, len, hex);
    free(img);
    if (pub == -2) return -ENOEXEC;
    if (pub < 0) return -EPERM;
    int n = snprintf(text, sizeof text, "sha256:%s\n%s%s%s", hex, pub ? "key:" : "", pub ? id : "", pub ? "\n" : "");
    return put_text(d, a[1], a[2], text, (usize)n);
}

static int64_t api_pkg_remove(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char name[KLD_NAME_MAX + 1];
    int rc = kld_mem_str(d, (uint32_t)a[0], name, sizeof name);
    return rc ? rc : kld_program_remove(name);
}

/* spawn(argv, count, stdio[3]); spawn_fds(..., fds, nfds) also gives the
 * child nfds of the parent's descriptors: pairs fds[2i] (the parent's
 * number) → fds[2i+1] (the child's number, above 3) */
#define SPAWN_MAX_FDS 16
static int64_t spawn(kld_domain *d, const uint64_t *a, const int32_t *fds, uint32_t nfds);
static int64_t api_spawn(kld_domain *d, const uint64_t *a) { return spawn(d, a, NULL, 0); }
static int64_t api_spawn_fds(kld_domain *d, const uint64_t *a)
{
    uint32_t n = (uint32_t)a[4];
    if (n > SPAWN_MAX_FDS) return -EINVAL;
    int32_t *fds = n ? kld_mem_ptr(d, (uint32_t)a[3], n * 8u) : NULL;
    if (n && !fds) return -EFAULT;
    int32_t copy[2 * SPAWN_MAX_FDS];
    if (n) memcpy(copy, fds, n * 8u);
    return spawn(d, a, copy, n);
}

static int64_t spawn(kld_domain *d, const uint64_t *a, const int32_t *fds, uint32_t nfds)
{
    uint32_t count = (uint32_t)a[1];
    if (count < 1 || count > SPAWN_MAX_ARGS) return -E2BIG;
    uint32_t *offs = kld_mem_ptr(d, (uint32_t)a[0], count * 4u);
    if (!offs) return -EFAULT;
    int32_t *hs = kld_mem_ptr(d, (uint32_t)a[2], 12);
    if (!hs) return -EFAULT;
    char **argv = k_xcalloc(count, sizeof *argv);
    usize total = 4 + 4 * ((usize)count + 1); /* the block: argc, offsets */
    int rc = 0;
    uint32_t got = 0;
    for (; got < count; got++) {
        char buf[4096];
        uint32_t off;
        memcpy(&off, offs + got, 4);
        if ((rc = kld_mem_str(d, off, buf, sizeof buf))) break;
        total += strlen(buf) + 1;
        if (total > 32 * 1024) { rc = -E2BIG; break; }
        argv[got] = k_xstrdup(buf);
    }
    kld_stream *io[3] = { NULL, NULL, NULL };
    if (!rc) {
        for (int i = 0; i < 3; i++) {
            int32_t h;
            memcpy(&h, hs + i, 4);
            io[i] = kld_file_stream(d, h == -1 ? i : h);
            if (!io[i]) { rc = -EBADF; break; }
        }
    }
    usize slot = KLD_MAX_CHILDREN;
    for (usize i = 0; i < KLD_MAX_CHILDREN && !rc; i++)
        if (!d->children[i]) { slot = i; break; }
    if (!rc && slot == KLD_MAX_CHILDREN) {
        /* full: programs that never wait (a desktop starting programs from
         * its icons) get back the places of children that have ended */
        for (usize i = 0; i < KLD_MAX_CHILDREN && slot == KLD_MAX_CHILDREN; i++)
            if (d->children[i] && kld_domain_finished(d->children[i]) && !d->children[i]->waiters) {
                kld_domain_free(d->children[i]);
                d->children[i] = NULL;
                slot = i;
            }
    }
    if (!rc && slot == KLD_MAX_CHILDREN) {
        rc = -EMFILE;
        K_WARN("loader", "'%s' has %d programs started that it neither waits for nor releases", d->name, KLD_MAX_CHILDREN);
    }
    kld_domain *c = NULL;
    if (!rc) {
        char err[512];
        c = kld_launch(argv[0], (int)count, (const char *const *)argv, d->cwd, io[0], io[1], io[2], err, sizeof err);
        if (!c) {
            K_INFO("loader", "cannot start %s: %s", argv[0], err);
            rc = strstr(err, "not found") ? -ENOENT : strstr(err, "permission") ? -EACCES : -ENOEXEC;
            char msg[700];
            snprintf(msg, sizeof msg, "%s: %s\n", argv[0], err);
            if (io[2] && rc != -ENOENT) kld_stream_write(io[2], msg, strlen(msg)); /* the reason, for the user */
        }
    }
    for (uint32_t i = 0; i < got; i++) free(argv[i]);
    free(argv);
    for (uint32_t i = 0; !rc && i < nfds; i++) {
        rc = kld_wasi_give(d, fds[2 * i], c, fds[2 * i + 1]);
        if (rc) K_INFO("loader", "'%s' starts a program: cannot give it our descriptor %d as its %d: %s", d->name, fds[2 * i], fds[2 * i + 1], strerror(-rc));
    }
    if (rc) {
        if (c) { kld_domain_set_auto_release(c, true); kld_domain_kill(c); }
        return rc;
    }
    /* its place in memory is given back as soon as it has ended, whether or
     * not the parent waits for it: programs started from icons never wait,
     * and after 64 of them nothing could be started any more */
    kld_domain_set_auto_release(c, true);
    d->children[slot] = c;
    return (int64_t)slot;
}

/* fork() -> child + 1 in the parent; the child resumes here with 0
 * (KST-195: a copy of this program in a new window, kld_domain_fork). */
static int64_t api_fork(kld_domain *d, const uint64_t *a)
{
    (void)a;
    usize slot = KLD_MAX_CHILDREN;
    for (usize i = 0; i < KLD_MAX_CHILDREN; i++)
        if (!d->children[i]) { slot = i; break; }
    for (usize i = 0; i < KLD_MAX_CHILDREN && slot == KLD_MAX_CHILDREN; i++)
        if (d->children[i] && kld_domain_finished(d->children[i]) && !d->children[i]->waiters) {
            kld_domain_free(d->children[i]);
            d->children[i] = NULL;
            slot = i;
        }
    if (slot == KLD_MAX_CHILDREN) return -EAGAIN;
    int rc;
    kld_domain *c = kld_domain_fork(d, d->call_tcb, &rc);
    if (!c) return rc;
    d->children[slot] = c;
    return (int64_t)slot + 1;
}

static kld_domain *child_get(kld_domain *d, uint64_t h)
{
    return h < KLD_MAX_CHILDREN ? d->children[h] : NULL;
}

/* release(proc): the parent does not need the exit code; the place is free
 * again at once and Kestrel clears the child away when it has ended */
static int64_t api_release(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    d->children[a[0]] = NULL;
    if (c->waiters) return 0; /* another thread waits for it: that one frees it */
    if (c->started && !c->finished && sched_spawn(d->sched, "orphan", orphan_fn, c)) return 0;
    kld_domain_free(c);
    return 0;
}

/* An ended child is collected once: the first wait/poll gets its exit code
 * and frees the place; another thread of the parent that was waiting for the
 * same child at that moment gets -ECHILD. The record is freed by the last
 * one still referencing it, never under a waiter (a program with a SIGCHLD
 * watcher thread polls while its main thread waits). */
static int64_t child_collect(kld_domain *d, uint64_t h, kld_domain *c, int code)
{
    bool first = d->children[h] == c;
    if (first) d->children[h] = NULL;
    if (!c->waiters) kld_domain_free(c);
    return first ? code : -ECHILD;
}

static int64_t api_wait(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    c->waiters++;
    int code = kld_domain_wait(c);
    c->waiters--;
    return child_collect(d, a[0], c, code);
}

/* poll(h): -EAGAIN while the child runs, else like wait (exit code, handle
 * freed). Lets a program with windows stay responsive (IDE, KST-33). */
static int64_t api_poll(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    if (!kld_domain_finished(c)) return -EAGAIN;
    return child_collect(d, a[0], c, kld_domain_exit_code(c));
}

static int64_t api_kill(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    return kld_domain_kill(c) ? 0 : -ESRCH;
}

static int64_t pipe_make(kld_domain *d, const uint64_t *a, bool terminal)
{
    int32_t *out = kld_mem_ptr(d, (uint32_t)a[0], 8);
    if (!out) return -EFAULT;
    kld_pipe *p = kld_pipe_create();
    if (terminal) kld_pipe_set_terminal(p); /* the reader / writer is a terminal (isatty) */
    int r = kld_file_add(d, kld_stream_pipe_end(p, false));
    int w = r < 0 ? r : kld_file_add(d, kld_stream_pipe_end(p, true));
    kld_pipe_unref(p);
    if (r < 0 || w < 0) {
        if (r >= 0) { kld_stream_unref(d->files[r].st); d->files[r].used = false; }
        return -EMFILE;
    }
    int32_t v[2] = { r, w };
    memcpy(out, v, 8);
    return 0;
}

static int64_t api_pipe(kld_domain *d, const uint64_t *a) { return pipe_make(d, a, false); }

/* tpipe(fds): a pipe that counts as a terminal: a terminal program's way to
 * run a shell (KST-162) */
static int64_t api_tpipe(kld_domain *d, const uint64_t *a) { return pipe_make(d, a, true); }

/* busy(proc): 1 while a program the child started is still running */
static int64_t api_busy(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    return kld_children_running(c) ? 1 : 0;
}

/* interrupt(proc): Ctrl+C: ends the programs the child started; how many */
static int64_t api_interrupt(kld_domain *d, const uint64_t *a)
{
    kld_domain *c = child_get(d, a[0]);
    if (!c) return -ECHILD;
    return kld_kill_children(c);
}

static int64_t api_proc_list(kld_domain *d, const uint64_t *a)
{
    static const char *states[] = { "loaded", "running", "exited", "trapped", "killed" };
    char *text = NULL;
    usize len = 0;
    for (int i = 0; i < (int)kld_window_capacity(); i++) {
        kld_domain *x = kld_domain_at(i);
        if (!x) continue;
        char line[128];
        int n = snprintf(line, sizeof line, "%d %s %s\n", kld_domain_id(x), states[kld_domain_state(x)], kld_domain_name(x));
        text = k_xrealloc(text, len + (usize)n + 1);
        memcpy(text + len, line, (usize)n + 1);
        len += (usize)n;
    }
    int64_t r = put_text(d, a[0], a[1], text ? text : "", len);
    free(text);
    return r;
}

/* the bytes of [p, p + len) that are really in RAM (pages touched) */
static u64 resident(uintptr_t p, u64 len)
{
    if (!len) return 0;
    static unsigned char vec[1 << 16];
    long pg = sysconf(_SC_PAGESIZE);
    u64 total = 0;
    p &= ~(uintptr_t)(pg - 1);
    while (len > 0) {
        u64 chunk = K_MIN(len, (u64)sizeof vec * (u64)pg);
        if (mincore((void *)p, chunk, vec) == 0)
            for (u64 i = 0; i < (chunk + (u64)pg - 1) / (u64)pg; i++) total += vec[i] & 1;
        p += chunk;
        len -= chunk;
    }
    return total * (u64)pg;
}

/* kestrel.proc.info: "id state cpu_ms mem_kb files name\n" per program, for
 * the Task Manager (KST-190). cpu_ms: the time it has run so far; mem_kb:
 * its code plus the RAM its heap and stacks really use (touched pages);
 * files: open handles. */
static int64_t api_proc_info(kld_domain *d, const uint64_t *a)
{
    static const char *states[] = { "loaded", "running", "exited", "trapped", "killed" };
    char *text = NULL;
    usize len = 0;
    for (int i = 0; i < (int)kld_window_capacity(); i++) {
        kld_domain *x = kld_domain_at(i);
        if (!x) continue;
        int files = 0;
        for (int f = KLD_FIRST_OPEN; f < (int)KLD_MAX_FILES; f++) files += x->files[f].used;
        char line[160];
        int n = snprintf(line, sizeof line, "%d %s %llu %llu %d %s\n", kld_domain_id(x), states[kld_domain_state(x)],
                         (unsigned long long)(sched_domain_cpu_ns(x->sd) / 1000000u),
                         (unsigned long long)(x->mapped ? (x->file_size + resident(x->base + x->k.mem.heap_off, x->heap_cur) +
                                                           resident(x->base + x->k.mem.stack_area_off,
                                                                    x->stack_next - x->k.mem.stack_area_off)) / 1024u : 0),
                         files, kld_domain_name(x));
        text = k_xrealloc(text, len + (usize)n + 1);
        memcpy(text + len, line, (usize)n + 1);
        len += (usize)n;
    }
    int64_t r = put_text(d, a[0], a[1], text ? text : "", len);
    free(text);
    return r;
}

static int64_t api_kill_id(kld_domain *d, const uint64_t *a)
{
    int id = (int)(int32_t)a[0];
    for (int i = 0; i < (int)kld_window_capacity(); i++) {
        kld_domain *x = kld_domain_at(i);
        if (x && kld_domain_id(x) == id) return x == d ? -EINVAL : kld_domain_kill(x) ? 0 : -ESRCH;
    }
    return -ESRCH;
}

/* ---- kestrel.policy ----------------------------------------------------------- */
static int64_t api_policy_get(kld_domain *d, const uint64_t *a)
{
    char prog[80], g[1024];
    int rc = str_arg(d, a[0], prog, sizeof prog);
    if (rc) return rc;
    if (!kld_policy_key_ok(prog)) return -EINVAL;
    bool saved = kld_policy_get(prog, g, sizeof g);
    if (!saved) kld_policy_effective(prog, g, sizeof g);
    rc = (int)put_text(d, a[1], a[2], g, strlen(g));
    return rc < 0 ? rc : saved;
}

static int64_t api_policy_set(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM; /* permissions hold for every user */
    char prog[80], g[1024], err[256] = "";
    int rc = str_arg(d, a[0], prog, sizeof prog);
    if (!rc) rc = str_arg(d, a[1], g, sizeof g);
    if (rc) return rc;
    rc = kld_policy_set(prog, g, err, sizeof err);
    if (rc && a[3]) put_text(d, a[2], a[3], err, strlen(err));
    if (!rc) K_INFO("policy", "'%s' changed the permissions of %s: %s", d->name, prog, *g ? g : "nothing");
    return rc;
}

static int64_t api_policy_clear(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char prog[80];
    int rc = str_arg(d, a[0], prog, sizeof prog);
    if (rc) return rc;
    rc = kld_policy_clear(prog);
    return rc == -ENOENT ? 0 : rc;
}

static int64_t api_policy_list(kld_domain *d, const uint64_t *a)
{
    DIR *dir = opendir(kld_policy_dir());
    char *text = NULL;
    usize len = 0;
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        char g[1024], key[96];
        if (e->d_name[0] == '.' || !kld_policy_key_from_file(e->d_name, key, sizeof key) ||
            !kld_policy_get(key, g, sizeof g))
            continue;
        usize n = strlen(key) + strlen(g) + 2;
        text = k_xrealloc(text, len + n + 1);
        snprintf(text + len, n + 1, "%s %s\n", key, g);
        len += n;
    }
    if (dir) closedir(dir);
    int64_t r = put_text(d, a[0], a[1], text ? text : "", len);
    free(text);
    return r;
}

/* effective(prog, buf, cap): what the program may do now (default or changed),
 * "*" first if an administrator changed it */
static int64_t api_policy_effective(kld_domain *d, const uint64_t *a)
{
    char key[96], g[1024], out[1100];
    int rc = str_arg(d, a[0], key, sizeof key);
    if (rc) return rc;
    if (!kld_policy_key_ok(key)) return -EINVAL;
    bool changed = kld_policy_get(key, g, sizeof g);
    kld_policy_effective(key, g, sizeof g);
    int n = snprintf(out, sizeof out, "%s%s", changed ? "* " : "", g);
    return put_text(d, a[1], a[2], out, (usize)n);
}

/* ---- kestrel.net ------------------------------------------------------------ */
static void ip_str(u32 be, char *out, usize n)
{
    struct in_addr in = { be };
    snprintf(out, n, "%s", inet_ntoa(in));
}

static int64_t api_net_status(kld_domain *d, const uint64_t *a)
{
    net_status st;
    net_get_status(&st);
    char ip[20], gw[20], dns[20], text[256];
    ip_str(st.addr, ip, sizeof ip), ip_str(st.gateway, gw, sizeof gw), ip_str(st.dns, dns, sizeof dns);
    int n = st.state == NET_UP
                ? snprintf(text, sizeof text, "%s %s %s %s %u", net_state_name(st.state), ip, gw, dns, st.lease_s)
                : snprintf(text, sizeof text, "%s %s", net_state_name(st.state), st.error);
    return put_text(d, a[0], a[1], text, (usize)n);
}

/* wifi(cmd, a, b, out, cap): see runtime/net/wifi.h (KST-184) */
static int64_t api_wifi(kld_domain *d, const uint64_t *a)
{
    char cmd[16], x[160] = "", y[300] = "";
    int rc = str_arg(d, a[0], cmd, sizeof cmd);
    if (!rc && a[1]) rc = str_arg(d, a[1], x, sizeof x);
    if (!rc && a[2]) rc = str_arg(d, a[2], y, sizeof y);
    if (rc) return rc;
    static char out[16384];
    int n = wifi_request(cmd, x, y, out, sizeof out);
    explicit_bzero(y, sizeof y); /* a password */
    if (n < 0) return n;
    return put_text(d, a[3], a[4], out, (usize)n);
}

static int64_t api_net_lookup(kld_domain *d, const uint64_t *a)
{
    char name[256], ip[20];
    int rc = str_arg(d, a[0], name, sizeof name);
    if (rc) return rc;
    u32 addr;
    if ((rc = net_resolve(name, &addr))) return rc;
    ip_str(addr, ip, sizeof ip);
    return put_text(d, a[1], a[2], ip, strlen(ip));
}

/* HTTP GET: the body goes to handle h, the result is the HTTP status. */
static int64_t api_http_get(kld_domain *d, const uint64_t *a)
{
    char url[2048];
    int rc = str_arg(d, a[0], url, sizeof url);
    if (rc) return rc;
    kld_stream *st = kld_file_stream(d, (int64_t)a[1]);
    if (!st) return -EBADF;
    usize cap = 4u << 20;
    char *buf = k_xmalloc(cap);
    i64 n = net_http_get(url, buf, cap);
    if (n < 0) { free(buf); return n; }
    int status = 0;
    sscanf(buf, "HTTP/%*s %d", &status);
    char *body = strstr(buf, "\r\n\r\n");
    if (body) {
        body += 4;
        kld_stream_write(st, body, (usize)(buf + n - body));
    }
    free(buf);
    return status;
}

/* ---- kestrel.sys ------------------------------------------------------------ */
/* the security log (KST-73): its last len bytes, whole lines */
static int64_t api_seclog_read(kld_domain *d, const uint64_t *a)
{
    static char buf[256 * 1024];
    int n = k_seclog_read(buf, sizeof buf);
    return put_text(d, a[0], a[1], buf, (usize)n);
}

static int64_t api_syslog_read(kld_domain *d, const uint64_t *a)
{
    static char buf[64 * 1024];
    usize n = k_log_snapshot(buf, sizeof buf);
    return put_text(d, a[0], a[1], buf, n);
}

const krt_api kld_api_sys[] = {
    { "kestrel.krt",    "exit",     "v:i",    0,                                  api_exit },
    { "kestrel.fs",     "stat",     "i:pp",   KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, api_stat },
    { "kestrel.fs",     "touch",    "i:p",    KLD_CAP_FS_WRITE,                  api_touch },
    { "kestrel.fs",     "space",    "i:pp",   KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, api_space },
    { "kestrel.fs",     "list",     "i:ppi",  KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, api_list },
    { "kestrel.fs",     "mkdir",    "i:p",    KLD_CAP_FS_WRITE,                   api_mkdir },
    { "kestrel.fs",     "remove",   "i:p",    KLD_CAP_FS_WRITE,                   api_remove },
    { "kestrel.fs",     "removable","i:p",    KLD_CAP_FS_WRITE,                   api_removable },
    { "kestrel.fs",     "rename",   "i:pp",   KLD_CAP_FS_WRITE,                   api_rename },
    { "kestrel.fs",     "getcwd",   "i:pi",   0,                                  api_getcwd },
    { "kestrel.fs",     "chdir",    "i:p",    KLD_CAP_FS_READ | KLD_CAP_FS_WRITE, api_chdir },
    { "kestrel.fs",     "datadir",  "i:pi",   0,                                  api_datadir },
    { "kestrel.proc",   "spawn",    "i:pip",  KLD_CAP_SPAWN,                      api_spawn },
    { "kestrel.proc",   "spawn_fds", "i:pippi", KLD_CAP_SPAWN,                    api_spawn_fds },
    { "kestrel.user",   "whoami",   "i:pi",   0,                                  api_whoami },
    { "kestrel.user",   "list",     "i:pi",   0,                                  api_users },
    { "kestrel.user",   "add",      "i:pppi", KLD_CAP_USERS,                      api_user_add },
    { "kestrel.user",   "remove",   "i:p",    KLD_CAP_USERS,                      api_user_remove },
    { "kestrel.user",   "passwd",   "i:ppp",  KLD_CAP_USERS,                      api_user_passwd },
    { "kestrel.user",   "admin",    "i:pi",   KLD_CAP_USERS,                      api_user_admin },
    { "kestrel.user",   "login",    "i:pp",   KLD_CAP_SESSION,                    api_login },
    { "kestrel.pkg",    "install",  "i:pp",   KLD_CAP_INSTALL,                    api_pkg_install },
    { "kestrel.pkg",    "remove",   "i:p",    KLD_CAP_INSTALL,                    api_pkg_remove },
    { "kestrel.pkg",    "identify", "i:ppi",  KLD_CAP_FS_READ,                    api_pkg_identify },
    { "kestrel.pkg",    "system",   "i:pp",   KLD_CAP_INSTALL,                    api_pkg_system },
    { "kestrel.pkg",    "system_undo", "i:p", KLD_CAP_INSTALL,                    api_pkg_system_undo },
    { "kestrel.pkg",    "runtime",  "i:p",    KLD_CAP_INSTALL,                    api_pkg_runtime },
    { "kestrel.pkg",    "system_status", "i:pi", 0,                               api_pkg_system_status },
    { "kestrel.proc",   "wait",     "i:i",    KLD_CAP_SPAWN,                      api_wait },
    { "kestrel.proc",   "fork",     "i:",     KLD_CAP_SPAWN,                      api_fork },
    { "kestrel.proc",   "release",  "i:i",    KLD_CAP_SPAWN,                      api_release },
    { "kestrel.proc",   "poll",     "i:i",    KLD_CAP_SPAWN,                      api_poll },
    { "kestrel.proc",   "kill",     "i:i",    KLD_CAP_SPAWN,                      api_kill },
    { "kestrel.proc",   "pipe",     "i:p",    0,                                  api_pipe }, /* a pipe within the program: no permission */
    { "kestrel.proc",   "tpipe",    "i:p",    KLD_CAP_SPAWN,                      api_tpipe },
    { "kestrel.proc",   "busy",     "i:i",    KLD_CAP_SPAWN,                      api_busy },
    { "kestrel.proc",   "interrupt", "i:i",   KLD_CAP_SPAWN,                      api_interrupt },
    { "kestrel.proc",   "list",     "i:pi",   KLD_CAP_PROCS,                      api_proc_list },
    { "kestrel.proc",   "info",     "i:pi",   KLD_CAP_PROCS,                      api_proc_info },
    { "kestrel.proc",   "kill_id",  "i:i",    KLD_CAP_PROCS,                      api_kill_id },
    { "kestrel.policy", "get",      "i:ppi",  KLD_CAP_POLICY,                     api_policy_get },
    { "kestrel.policy", "set",      "i:pppi", KLD_CAP_POLICY,                     api_policy_set },
    { "kestrel.policy", "clear",    "i:p",    KLD_CAP_POLICY,                     api_policy_clear },
    { "kestrel.policy", "list",     "i:pi",   KLD_CAP_POLICY,                     api_policy_list },
    { "kestrel.policy", "effective", "i:ppi", KLD_CAP_POLICY,                     api_policy_effective },
    { "kestrel.net",    "status",   "i:pi",   KLD_CAP_NET,                        api_net_status },
    { "kestrel.net",    "wifi",     "i:pppii", KLD_CAP_SETTINGS,                  api_wifi },
    { "kestrel.net",    "lookup",   "i:ppi",  KLD_CAP_NET,                        api_net_lookup },
    { "kestrel.net",    "http_get", "i:pi",   KLD_CAP_NET,                        api_http_get },
    { "kestrel.sys",    "log_read", "i:pi",   KLD_CAP_SYSLOG,                     api_syslog_read },
    { "kestrel.sys",    "security_log", "i:pi", KLD_CAP_SYSLOG,                   api_seclog_read },
};
const usize kld_api_sys_count = K_ARRAY_LEN(kld_api_sys);
