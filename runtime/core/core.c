#include "core/core.h"

#include <execinfo.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static k_log_level g_log_level = K_LOG_INFO; /* written once at startup */
static bool g_log_level_init;

void k_log_set_level(k_log_level lvl) {
    g_log_level = lvl;
    g_log_level_init = true;
}

static void log_level_from_env(void) {
    if (g_log_level_init) return;
    g_log_level_init = true;
    const char *e = getenv("KESTREL_LOG");
    if (!e) return;
    if (!strcmp(e, "debug")) g_log_level = K_LOG_DEBUG;
    else if (!strcmp(e, "info")) g_log_level = K_LOG_INFO;
    else if (!strcmp(e, "warn")) g_log_level = K_LOG_WARN;
    else if (!strcmp(e, "error")) g_log_level = K_LOG_ERROR;
}

/* ---- log ring buffer and log file ------------------------------------------
 * Every printed line also goes into an in-memory ring (the shell's `log`
 * command, panic records) and, once k_log_set_fd() is called, into the log
 * file. Lines may come from several threads. */
#define K_LOG_RING (64 * 1024)
static char g_ring[K_LOG_RING];
static usize g_ring_head; /* total bytes ever written; position = head % size */
static int g_log_fd = -1;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static void (*g_panic_hook)(void);

static void log_append(const char *line, usize n) {
    pthread_mutex_lock(&g_log_mu);
    for (usize i = 0; i < n; i++) g_ring[(g_ring_head + i) % K_LOG_RING] = line[i];
    g_ring_head += n;
    if (g_log_fd >= 0 && write(g_log_fd, line, n) < 0) g_log_fd = -1;
    pthread_mutex_unlock(&g_log_mu);
}

void k_log_set_fd(int fd) {
    pthread_mutex_lock(&g_log_mu);
    g_log_fd = fd;
    /* what was logged before the file existed goes in first */
    if (fd >= 0) {
        usize n = K_MIN(g_ring_head, (usize)K_LOG_RING), start = g_ring_head - n;
        for (usize i = 0; i < n; i++) {
            char c = g_ring[(start + i) % K_LOG_RING];
            if (write(fd, &c, 1) < 0) break;
        }
    }
    pthread_mutex_unlock(&g_log_mu);
}

usize k_log_snapshot(char *out, usize cap) {
    pthread_mutex_lock(&g_log_mu);
    usize n = K_MIN(g_ring_head, (usize)K_LOG_RING);
    if (n > cap) n = cap;
    usize start = g_ring_head - n;
    /* start at a line boundary when the ring has wrapped */
    usize skip = 0;
    if (g_ring_head > K_LOG_RING || n < g_ring_head)
        while (skip < n && g_ring[(start + skip) % K_LOG_RING] != '\n') skip++;
    if (skip < n && skip) skip++;
    for (usize i = skip; i < n; i++) out[i - skip] = g_ring[(start + i) % K_LOG_RING];
    pthread_mutex_unlock(&g_log_mu);
    return n - skip;
}

void k_set_panic_hook(void (*hook)(void)) { g_panic_hook = hook; }

void k_log(k_log_level lvl, const char *module, const char *fmt, ...) {
    static const char *names[] = {"debug", "info", "warn", "error"};
    log_level_from_env();
    if (lvl < g_log_level) return;
    u64 ms = k_now_ms();
    char buf[1024];
    int n = snprintf(buf, sizeof buf, "[%5llu.%03llu] %-5s %-8s ",
                     (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000),
                     names[lvl], module);
    va_list ap;
    va_start(ap, fmt);
    if (n >= 0 && (usize)n < sizeof buf) vsnprintf(buf + n, sizeof buf - (usize)n, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", buf);
    usize len = strnlen(buf, sizeof buf - 1);
    buf[len++] = '\n';
    log_append(buf, len);
}

void k_panic_at(const char *file, int line, const char *fmt, ...) {
    static volatile int in_panic;
    char msg[1024];
    int n0 = snprintf(msg, sizeof msg, "\n*** KESTREL PANIC at %s:%d: ", file, line);
    va_list ap;
    va_start(ap, fmt);
    if (n0 >= 0 && (usize)n0 < sizeof msg) vsnprintf(msg + n0, sizeof msg - (usize)n0, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", msg);
    void *frames[64];
    int n = backtrace(frames, 64);
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    if (!in_panic++) {
        usize len = strnlen(msg, sizeof msg - 1);
        msg[len++] = '\n';
        log_append(msg, len);
        char **syms = backtrace_symbols(frames, n);
        for (int i = 0; syms && i < n; i++) {
            char l[600];
            int m = snprintf(l, sizeof l, "  %s\n", syms[i]);
            if (m > 0) log_append(l, K_MIN((usize)m, sizeof l - 1));
        }
        if (g_panic_hook) g_panic_hook(); /* PID 1: save a record, reboot */
    }
    abort();
}

void *k_xmalloc(usize n) {
    void *p = malloc(n ? n : 1);
    if (!p) k_panic("out of memory (%zu bytes)", n);
    return p;
}

void *k_xcalloc(usize count, usize size) {
    void *p = calloc(count ? count : 1, size ? size : 1);
    if (!p) k_panic("out of memory (%zu x %zu bytes)", count, size);
    return p;
}

void *k_xrealloc(void *p, usize n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) k_panic("out of memory (realloc %zu bytes)", n);
    return q;
}

char *k_xstrdup(const char *s) {
    usize n = strlen(s) + 1;
    char *d = k_xmalloc(n);
    memcpy(d, s, n);
    return d;
}

u64 k_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}
