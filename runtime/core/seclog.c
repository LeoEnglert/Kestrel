/* Security log (KST-73); see seclog.h. */
#include "core/seclog.h"
#include "core/core.h"
#include "core/paths.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static void log_path(char *out, size_t n) { snprintf(out, n, "%s/security.log", k_path(KP_LOGS)); }

/* tabs and newlines would break the line format */
static void clean(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

void k_seclog(int type, const char *category, const char *prog, const char *fmt, ...) {
    static const char *TYPES[] = {"info", "success", "failure"};
    char what[400], who[100], line[700], when[32], path[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    snprintf(who, sizeof who, "%s", prog && *prog ? prog : "system");
    clean(what), clean(who);
    const char *t = TYPES[type >= 0 && type <= 2 ? type : 0];
    if (type == K_SEC_FAILURE) K_WARN("security", "%s %s: %s", category, who, what);
    else K_INFO("security", "%s %s: %s", category, who, what);
    time_t now = time(NULL);
    struct tm tm;
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime_r(&now, &tm));
    int len = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%s\n", when, t, category, who, what);
    if (len >= (int)sizeof line) len = (int)sizeof line - 1, line[len - 1] = '\n';
    log_path(path, sizeof path);
    pthread_mutex_lock(&g_mu);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        if (write(fd, line, (size_t)len) < 0) { /* the log is best effort */ }
        close(fd);
    }
    pthread_mutex_unlock(&g_mu);
}

int k_seclog_read(char *buf, int cap) {
    char path[600];
    if (cap <= 0) return 0;
    log_path(path, sizeof path);
    pthread_mutex_lock(&g_mu);
    int fd = open(path, O_RDONLY | O_CLOEXEC), n = 0;
    struct stat st;
    if (fd >= 0 && !fstat(fd, &st)) {
        off_t from = st.st_size > cap ? st.st_size - cap : 0;
        ssize_t r = pread(fd, buf, (size_t)cap, from);
        n = r > 0 ? (int)r : 0;
        if (from > 0) { /* start at a whole line */
            char *nl = memchr(buf, '\n', (size_t)n);
            int skip = nl ? (int)(nl - buf) + 1 : n;
            memmove(buf, buf + skip, (size_t)(n - skip));
            n -= skip;
        }
    }
    if (fd >= 0) close(fd);
    pthread_mutex_unlock(&g_mu);
    return n;
}
