/* KST-26 + KST-43: Runtime API v1 and capability by linking (ADR-0006):
 * imports whose capability is not granted return an access error, a domain's
 * file access is limited to its granted directories, time and memory growth
 * work inside the domain. */
#include "ltest.h"
#include "core/paths.h"
#include "loader/loader_impl.h"

#include <stdio.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

static kld_domain *load(const char *module, const char *name, const char *grants, const char *data_dir)
{
    uint8_t *kxe;
    size_t size;
    if (lt_compile(module, name, &kxe, &size)) return NULL;
    char err[512];
    kld_opts o = { .name = name, .grants = grants, .data_dir = data_dir, .auto_release = true };
    kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
    if (!d) fprintf(stderr, "  load %s: %s\n", module, err);
    free(kxe);
    return d;
}

static int run(const char *module, const char *grants, const char *data_dir, int *code)
{
    kld_domain *d = load(module, "api", grants, data_dir);
    if (!d) return -1000;
    if (kld_domain_start(d, NULL)) { kld_domain_free(d); return -1001; }
    *code = kld_domain_wait(d);
    kld_state st = kld_domain_state(d);
    kld_domain_free(d);
    return st;
}

/* ---- KST-104: branch values and memory.grow --------------------------------- */
static void body_branch(void *p)
{
    (void)p;
    static const struct { const char *export; int code; } cases[] = {
        { "nested", 7 }, { "nested_taken", 0 }, { "under", 15 }, { "brif_taken", 35 },
        { "brif_fall", 5 }, { "if_br", 8 }, { "grow_size", 3 },
    };
    uint8_t *kxe;
    size_t size;
    KCHECK_EQ(lt_compile("tests/loader/data/branch.wasm", "branch", &kxe, &size), 0);
    if (!kxe) return;
    char err[512];
    kld_opts o = { .name = "branch", .auto_release = true };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        /* one domain per export: a start is one-shot */
        kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
        KCHECK(d != NULL);
        if (!d) break;
        KCHECK_EQ(kld_domain_start(d, cases[i].export), 0);
        KCHECK_EQ(kld_domain_wait(d), cases[i].code);
        kld_domain_free(d);
    }
    free(kxe);
}

KTEST(branch_with_value_reaches_its_block)
{
    lt_run(body_branch, NULL, NULL);
}

/* ---- KST-105: program arguments --------------------------------------------- */
static void body_args(void *p)
{
    (void)p;
    uint8_t *kxe;
    size_t size;
    KCHECK_EQ(lt_compile("tests/loader/data/args.wasm", "args", &kxe, &size), 0);
    if (!kxe) return;
    char err[512];
    kld_opts o = { .name = "args", .auto_release = true };
    kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { free(kxe); return; }
    const char *argv[] = { "args.kxe", "alpha", "beta" };
    KCHECK_EQ(kld_domain_start_argv(d, NULL, 3, argv), 0); /* the entry pulls the block */
    KCHECK_EQ(kld_domain_wait(d), 3);
    KCHECK(lt_logs_has("args.kxe") && lt_logs_has("alpha") && lt_logs_has("beta"));
    KCHECK_EQ(g_lt_logs.n, 3);
    kld_domain_free(d);
    /* one argument only: argv[0], nothing else is logged; argc 0 = { name } */
    lt_logs_reset();
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { free(kxe); return; }
    KCHECK_EQ(kld_domain_start_argv(d, NULL, 0, NULL), 0);
    KCHECK_EQ(kld_domain_wait(d), 1);
    KCHECK_EQ(g_lt_logs.n, 1);
    kld_domain_free(d);
    /* the default start: the entry export with argv = { name } */
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { free(kxe); return; }
    KCHECK_EQ(kld_domain_start(d, NULL), 0);
    KCHECK_EQ(kld_domain_wait(d), 1);
    kld_domain_free(d);
    free(kxe);
}

KTEST(program_arguments_reach_main)
{
    lt_run(body_args, NULL, NULL);
}

/* ---- file fixture ------------------------------------------------------------ */
static char g_dir[1024], g_other[1024], g_secret[1100], g_otherfile[1100];

static void fs_setup(void)
{
    setenv("KESTREL_ROOT", lt_tmpdir(), 1); /* fresh; the Kestrel tree of the test */
    k_paths_init(false);
    snprintf(g_dir, sizeof g_dir, "%s/data", lt_tmpdir());
    snprintf(g_other, sizeof g_other, "%s/other", lt_tmpdir());
    mkdir(g_dir, 0755);
    mkdir(g_other, 0755);
    snprintf(g_secret, sizeof g_secret, "%s/secret.txt", g_dir);
    snprintf(g_otherfile, sizeof g_otherfile, "%s/secret.txt", g_other);
    FILE *f = fopen(g_secret, "w");
    fputs("top secret\n", f);
    fclose(f);
    f = fopen(g_otherfile, "w");
    fputs("other secret\n", f);
    fclose(f);
}

/* Exact file content: `content`, optionally followed by one NUL (the module
 * writes its NUL-terminated string). */
static bool file_is(const char *path, const char *content)
{
    size_t n = strlen(content);
    char buf[256];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t got = fread(buf, 1, sizeof buf, f);
    bool extra = fgetc(f) != EOF;
    fclose(f);
    return (got == n || (got == n + 1 && buf[n] == 0)) && !extra && !memcmp(buf, content, n);
}

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    fputs(content, f);
    fclose(f);
}

/* ---- cases ---------------------------------------------------------------------- */
typedef struct {
    const char *grants;
    int expected;
    bool logs_expected;
    const char *file_after;   /* content of secret.txt afterwards */
} fs_case;

static void body_fs(void *p)
{
    fs_case *c = p;
    fs_setup();
    int code;
    write_file(g_secret, "top secret\n");
    kld_state st = run("tests/loader/data/fs.wasm", c->grants, g_dir, &code);
    KCHECK_EQ(st, KLD_EXITED);
    KCHECK_EQ(code, c->expected);
    KCHECK_EQ(lt_logs_has("top secret"), c->logs_expected);
    KCHECK(!lt_logs_has("other secret"));
    KCHECK(file_is(g_secret, c->file_after));
    KCHECK(file_is(g_otherfile, "other secret\n")); /* never touched */
}

static void body_no_grants(void *p)
{
    (void)p;
    /* nothing granted: krt_log and the time calls return -EACCES; the module
     * sees dt = 0 and returns 99, and nothing was logged */
    int code;
    KCHECK_EQ(run("tests/loader/data/hello.wasm", "", NULL, &code), KLD_EXITED);
    KCHECK_EQ(code, 99);
    KCHECK_EQ(g_lt_logs.n, 0);
}

static void body_time_only(void *p)
{
    (void)p;
    /* time granted, log not: the program runs (sleep, grow) but cannot log */
    int code;
    KCHECK_EQ(run("tests/loader/data/hello.wasm", "time", NULL, &code), KLD_EXITED);
    KCHECK_EQ(code, 7);
    KCHECK_EQ(g_lt_logs.n, 0);
    /* log granted, time not: no sleep happens, dt is 0 -> 99 */
    KCHECK_EQ(run("tests/loader/data/hello.wasm", "log", NULL, &code), KLD_EXITED);
    KCHECK_EQ(code, 99);
    KCHECK_EQ(g_lt_logs.n, 2);
}

static void body_paths(void *p)
{
    (void)p;
    fs_setup();
    char grants[2400];
    snprintf(grants, sizeof grants, "fs:read:%s,fs:write:%s/notes", g_dir, g_dir);
    kld_domain *d = load("tests/loader/data/fs.wasm", "paths", grants, g_dir);
    KCHECK(d != NULL);
    if (!d) return;
    char out[1024], other[1100];
    /* Paths are Kestrel paths (the test's tree: /data, /other); relative ones
     * start at the current folder (the data folder) */
    KCHECK_EQ(kld_fs_resolve(d, "/data/secret.txt", false, false, out, sizeof out), 0);
    KCHECK(!strcmp(out, g_secret));
    KCHECK_EQ(kld_fs_resolve(d, "secret.txt", false, false, out, sizeof out), 0);
    KCHECK(!strcmp(out, g_secret));
    KCHECK_EQ(kld_fs_resolve(d, "/data/secret.txt", true, false, out, sizeof out), -EACCES); /* read-only there */
    KCHECK_EQ(kld_fs_resolve(d, "notes/x.txt", true, true, out, sizeof out), 0);       /* the writable root */
    KCHECK(strstr(out, "/data/notes/x.txt") != NULL);
    /* outside the roots: other folders, "..", host paths */
    KCHECK_EQ(kld_fs_resolve(d, "/other/secret.txt", false, false, out, sizeof out), -EACCES);
    KCHECK_EQ(kld_fs_resolve(d, "/data/../other/secret.txt", false, false, out, sizeof out), -EACCES);
    KCHECK_EQ(kld_fs_resolve(d, "../../../../etc/passwd", false, false, out, sizeof out), -EACCES);
    KCHECK_EQ(kld_fs_resolve(d, g_otherfile, false, false, out, sizeof out), -EACCES);
    /* symlink pointing out of the root is refused */
    char link[1100];
    snprintf(link, sizeof link, "%s/link", g_dir);
    unlink(link);
    KCHECK(symlink(g_otherfile, link) == 0);
    KCHECK_EQ(kld_fs_resolve(d, "/data/link", false, false, out, sizeof out), -EACCES);
    snprintf(other, sizeof other, "%s/rel", g_dir);
    KCHECK(symlink("../other/secret.txt", other) == 0);
    KCHECK_EQ(kld_fs_resolve(d, "/data/rel", false, false, out, sizeof out), -EACCES);
    /* relative symlinks: climbing out is refused, staying inside works */
    char rlink[1100];
    snprintf(rlink, sizeof rlink, "%s/rlink", g_dir);
    unlink(rlink);
    KCHECK(symlink("../../../../../../../../etc/passwd", rlink) == 0);
    KCHECK_EQ(kld_fs_resolve(d, "rlink", false, false, out, sizeof out), -EACCES);
    unlink(rlink);
    KCHECK(symlink("secret.txt", rlink) == 0);
    KCHECK_EQ(kld_fs_resolve(d, "rlink", false, false, out, sizeof out), 0);
    KCHECK(!strcmp(out, g_secret));
    unlink(rlink);
    kld_domain_free(d);
    /* a domain with no fs grant at all: everything is -EACCES */
    d = load("tests/loader/data/fs.wasm", "paths", "log", g_dir);
    KCHECK(d != NULL);
    if (d) {
        KCHECK_EQ(kld_fs_resolve(d, "/data/secret.txt", false, false, out, sizeof out), -EACCES);
        kld_domain_free(d);
    }
    /* bad grant strings */
    kld_grants g;
    char err[128];
    KCHECK_EQ(kld_grants_parse(&g, "log,network", NULL, err, sizeof err), -EINVAL);
    KCHECK(strstr(err, "network") != NULL);
    KCHECK_EQ(kld_grants_parse(&g, "fs:read", NULL, err, sizeof err), -EINVAL); /* no data dir */
    kld_grants_free(&g);
    KCHECK_EQ(kld_grants_parse(&g, "log, time,fs:write:/scratch", NULL, err, sizeof err), 0);
    KCHECK(g.caps == (KLD_CAP_LOG | KLD_CAP_TIME | KLD_CAP_FS_READ | KLD_CAP_FS_WRITE));
    KCHECK_EQ(g.nroots, 1);
    KCHECK(g.roots[0].write);
    KCHECK_STR(g.roots[0].kpath, "/scratch");
    kld_grants_free(&g);
}

KTEST(fs_without_grant_is_denied)
{
    fs_case c = { "log", -EACCES, false, "top secret\n" };
    lt_run(body_fs, &c, NULL);
}

KTEST(fs_read_root)
{
    fs_case c = { "log,fs:read", -EACCES, true, "top secret\n" }; /* read works, the write-open is denied */
    lt_run(body_fs, &c, NULL);
}

KTEST(fs_write_root)
{
    fs_case c = { "log,fs:write", 1020, true, "written by a domain\n" };
    lt_run(body_fs, &c, NULL);
}

KTEST(nothing_granted_means_access_errors)
{
    lt_run(body_no_grants, NULL, NULL);
}

KTEST(time_without_log)
{
    lt_run(body_time_only, NULL, NULL);
}

KTEST(fs_paths_are_confined_to_granted_roots)
{
    lt_run(body_paths, NULL, NULL);
}

/* ---- KST-194: POSIX threads as tasks of one program ------------------------- */
static void body_threads(void *p)
{
    (void)p;
    int code;
    /* mutex, condition variable, join values, thread-local data, 200 short threads */
    KCHECK_EQ(run("tests/loader/data/threads.wasm", "log,time", NULL, &code), KLD_EXITED);
    KCHECK_EQ(code, 0);
    /* exit(7) in a thread ends the program while main sleeps and a thread spins */
    KCHECK_EQ(run("tests/loader/data/threads_exit.wasm", "log,time", NULL, &code), KLD_EXITED);
    KCHECK_EQ(code, 7);
}

KTEST(threads_share_memory_and_end_with_the_program)
{
    lt_run(body_threads, NULL, NULL);
}

KTEST_MAIN()
