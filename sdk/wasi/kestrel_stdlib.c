/* Kestrel SDK: mkstemp, mkstemps, mkdtemp for WASI programs (wasi-libc has
 * none). The last six X before the suffix become random letters; the file
 * is created exclusively, so two programs never share it. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fill(char *tmpl, int suffixlen, char **x)
{
    size_t n = strlen(tmpl);
    if (suffixlen < 0 || n < (size_t)suffixlen + 6) return -1;
    *x = tmpl + n - suffixlen - 6;
    for (int i = 0; i < 6; i++)
        if ((*x)[i] != 'X') return -1;
    return 0;
}

static void randomize(char *x)
{
    static const char abc[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    unsigned char r[6];
    arc4random_buf(r, sizeof r);
    for (int i = 0; i < 6; i++) x[i] = abc[r[i] % (sizeof abc - 1)];
}

int mkostemps(char *tmpl, int suffixlen, int flags)
{
    char *x;
    if (fill(tmpl, suffixlen, &x)) { errno = EINVAL; return -1; }
    for (int tries = 0; tries < 100; tries++) {
        randomize(x);
        int fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL | (flags & ~O_ACCMODE), 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST;
    return -1;
}

int mkstemps(char *tmpl, int suffixlen) { return mkostemps(tmpl, suffixlen, 0); }
int mkostemp(char *tmpl, int flags) { return mkostemps(tmpl, 0, flags); }
int mkstemp(char *tmpl) { return mkostemps(tmpl, 0, 0); }

char *mkdtemp(char *tmpl)
{
    char *x;
    if (fill(tmpl, 0, &x)) { errno = EINVAL; return NULL; }
    for (int tries = 0; tries < 100; tries++) {
        randomize(x);
        if (!mkdir(tmpl, 0700)) return tmpl;
        if (errno != EEXIST) return NULL;
    }
    return NULL;
}

/* tmpfile(3): a file that is gone when closed, in $TMPDIR, /tmp or the
 * working folder (whichever the program may write) */
FILE *tmpfile(void)
{
    const char *dirs[3] = { getenv("TMPDIR"), "/tmp", "." };
    for (int i = 0; i < 3; i++) {
        if (!dirs[i]) continue;
        char path[512];
        snprintf(path, sizeof path, "%s/tmpfileXXXXXX", dirs[i]);
        int fd = mkstemp(path);
        if (fd < 0) continue;
        unlink(path);
        FILE *f = fdopen(fd, "w+");
        if (f) return f;
        close(fd);
    }
    return NULL;
}

/* time zones (time.h overlay): local time is UTC */
char *tzname[2] = { "UTC", "UTC" };
int daylight;
long timezone;
void tzset(void) {}

/* glibc's getenv for programs that may run setuid: Kestrel has no setuid,
 * a program's rights never exceed what its starter gave it */
char *secure_getenv(const char *name) { return getenv(name); }
