/* Shared helpers for tests/loader (header-only: every test binary gets its
 * own copy): run a test body as a task on a fresh scheduler with the loader
 * initialised, compile test modules, capture krt_log output. Not a test. */
#ifndef KESTREL_LTEST_H
#define KESTREL_LTEST_H

#include "ktest.h"
#include "isolator/iso_wasm.h"
#include "loader/loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- captured logs --------------------------------------------------------- */
#define LT_LOG_MAX 64
typedef struct {
    char lines[LT_LOG_MAX][256];
    int levels[LT_LOG_MAX];
    int n;
} lt_logs;
static lt_logs g_lt_logs;

static inline void lt_sink(const kld_domain *d, int level, const char *msg)
{
    (void)d;
    if (g_lt_logs.n < LT_LOG_MAX) {
        snprintf(g_lt_logs.lines[g_lt_logs.n], sizeof g_lt_logs.lines[0], "%s", msg);
        g_lt_logs.levels[g_lt_logs.n++] = level;
    }
}

static inline void lt_logs_reset(void) { g_lt_logs.n = 0; }
static inline bool lt_logs_has(const char *needle)
{
    for (int i = 0; i < g_lt_logs.n; i++) if (strstr(g_lt_logs.lines[i], needle)) return true;
    return false;
}

/* ---- run a body as a task --------------------------------------------------- */
typedef struct {
    void (*fn)(void *);
    void *arg;
    int *result;
    int ran;
} lt_job;

static inline void lt_task(void *p)
{
    lt_job *j = p;
    j->fn(j->arg);
    j->ran = 1;
}

static inline int lt_run(void (*fn)(void *), void *arg, int *result)
{
    lt_logs_reset();
    kld_set_log_sink(lt_sink);
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    lt_job j = { fn, arg, result, 0 };
    sched_spawn(s, "test", lt_task, &j);
    sched_run(s);
    sched_destroy(s);
    return j.ran ? 0 : -1;
}

/* ---- modules ------------------------------------------------------------------ */
static inline uint8_t *lt_read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

static inline int lt_compile(const char *wasm_path, const char *name, uint8_t **kxe, size_t *size)
{
    size_t len;
    uint8_t *wasm = lt_read_file(wasm_path, &len);
    if (!wasm) { fprintf(stderr, "  cannot read %s\n", wasm_path); return -1; }
    iso_wasm_options opt = { 0, name, 0, NULL };
    char err[512];
    int rc = iso_wasm_compile(wasm, len, &opt, kxe, size, err, sizeof err);
    free(wasm);
    if (rc) { fprintf(stderr, "  compile %s: %s\n", wasm_path, err); return -1; }
    return 0;
}

/* ---- temp dir ------------------------------------------------------------------ */
static inline void lt_rmdir(const char *path);
/* Fresh (always re-created) temporary directory for this process. */
static inline const char *lt_tmpdir(void)
{
    static char path[256];
    snprintf(path, sizeof path, "/tmp/kestrel-ltest-%ld", (long)getpid());
    lt_rmdir(path);
    mkdir(path, 0755);
    return path;
}

static inline void lt_rmdir(const char *path)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", path);
    if (system(cmd)) {}
}
#endif
