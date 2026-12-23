/* Kestrel glue for xcc's wcc: see kestrel_wcc.h. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *tmp_dir(void)
{
    static char dir[512];
    if (dir[0]) return dir;
    const char *t = getenv("TMPDIR"), *home = getenv("HOME");
    if (t && *t) snprintf(dir, sizeof dir, "%s", t);
    else {
        snprintf(dir, sizeof dir, "%s/appdata", home ? home : ".");
        mkdir(dir, 0755);
        snprintf(dir, sizeof dir, "%s/appdata/wcc", home ? home : ".");
        mkdir(dir, 0755);
    }
    return dir;
}

void kestrel_tmpname(char *buf, size_t n) { snprintf(buf, n, "%s/xcc-XXXXXX.o", tmp_dir()); }

#undef tmpfile
FILE *kestrel_tmpfile(void)
{
    char path[600];
    snprintf(path, sizeof path, "%s/pp-XXXXXX", tmp_dir());
    int fd = mkstemp(path);
    if (fd < 0) return NULL;
    unlink(path); /* gone when closed */
    FILE *f = fdopen(fd, "w+b");
    if (!f) close(fd);
    return f;
}
