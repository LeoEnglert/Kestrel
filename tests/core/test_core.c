#include "ktest.h"
#include "core/core.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

KTEST(macros) {
    KCHECK_EQ(K_MIN(3, 5), 3);
    KCHECK_EQ(K_MAX(3, 5), 5);
    KCHECK_EQ(K_CLAMP(9, 0, 4), 4);
    KCHECK_EQ(K_ALIGN_UP(13u, 8u), 16u);
}

KTEST(alloc_and_strdup) {
    char *s = k_xstrdup("kestrel");
    KCHECK_STR(s, "kestrel");
    free(s);
    int *z = k_xcalloc(16, sizeof(int));
    for (int i = 0; i < 16; i++) KCHECK_EQ(z[i], 0);
    free(z);
}

KTEST(monotonic_time) {
    u64 a = k_now_ns(), b = k_now_ns();
    KCHECK(b >= a);
}

KTEST(log_ring_and_file) {
    char path[] = "/tmp/kestrel-logtest-XXXXXX";
    int fd = mkstemp(path);
    KCHECK(fd >= 0);
    K_WARN("test", "before the file %d", 1);
    k_log_set_fd(fd);
    K_WARN("test", "after the file %d", 2);
    /* the ring wraps: whole lines remain, newest last */
    for (int i = 0; i < 2000; i++) K_WARN("test", "filler line %04d with some padding text", i);
    k_log_set_fd(-1);
    static char buf[70000];
    usize n = k_log_snapshot(buf, sizeof buf - 1);
    buf[n] = 0;
    KCHECK(n > 1000 && n <= 64 * 1024);
    KCHECK(buf[0] == '[');                       /* starts at a line boundary */
    KCHECK(strstr(buf, "filler line 1999") != NULL);
    KCHECK(strstr(buf, "before the file") == NULL); /* overwritten */
    /* the file has everything, including what came before it was set */
    char head[4096];
    ssize_t r = pread(fd, head, sizeof head - 1, 0);
    KCHECK(r > 0);
    head[r > 0 ? r : 0] = 0;
    KCHECK(strstr(head, "before the file 1") != NULL);
    KCHECK(strstr(head, "after the file 2") != NULL);
    close(fd);
    unlink(path);
    /* a small snapshot gives the newest whole lines */
    char small[200];
    n = k_log_snapshot(small, sizeof small - 1);
    small[n] = 0;
    KCHECK(strstr(small, "filler line 1999") != NULL);
    KCHECK(small[0] == '[');
}

KTEST_MAIN()
