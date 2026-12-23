/* Gap telemetry (KST-51): see gaps.h. */
#include "core/gaps.h"
#include "core/core.h"
#include "core/paths.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define GAP_SLOTS 512 /* different gaps remembered per run; later ones are only counted */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static u64 g_seen[GAP_SLOTS];
static unsigned g_count, g_dropped;

static u64 hash(const char *s, u64 h) {
    while (*s) h = (h ^ (u8)*s++) * 0x100000001b3ull;
    return h;
}

void k_gap(const char *kind, const char *who, const char *fmt, ...) {
    char what[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    if (!who) who = "-";
    u64 h = hash(what, hash(who, hash(kind, 0xcbf29ce484222325ull)));
    if (!h) h = 1;
    pthread_mutex_lock(&g_mu);
    unsigned i = (unsigned)(h % GAP_SLOTS), n = 0;
    while (g_seen[i] && g_seen[i] != h && n < GAP_SLOTS) i = (i + 1) % GAP_SLOTS, n++;
    bool fresh = n < GAP_SLOTS && !g_seen[i];
    if (fresh) g_seen[i] = h, g_count++;
    else if (n == GAP_SLOTS) g_dropped++;
    pthread_mutex_unlock(&g_mu);
    if (!fresh) return;
    K_INFO("gap", "%s %s: %s", kind, who, what);
    /* one short line, appended: rare (the first time each gap is met) */
    char path[600], line[512], when[32];
    snprintf(path, sizeof path, "%s/gaps.log", k_path(KP_LOGS));
    time_t t = time(NULL);
    struct tm tm;
    strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime_r(&t, &tm));
    int len = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\n", when, kind, who, what);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        if (write(fd, line, (size_t)(len < (int)sizeof line ? len : (int)sizeof line - 1)) < 0) { /* nothing to do */ }
        close(fd);
    }
}

unsigned k_gap_count(void) {
    pthread_mutex_lock(&g_mu);
    unsigned n = g_count;
    pthread_mutex_unlock(&g_mu);
    return n;
}
