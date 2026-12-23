/* log [N]: the last N lines (default 20) of the system log. */
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    static char buf[64 * 1024 + 1];
    int want = argc > 1 ? atoi(argv[1]) : 20;
    int n = k_syslog_read(buf, sizeof buf - 1);
    if (n < 0) { fprintf(stderr, "log: %s\n", strerror(-n)); return 1; }
    if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
    buf[n] = 0;
    int lines = 0;
    char *p = buf + n;
    while (p > buf && lines <= want) if (*--p == '\n') lines++;
    if (lines > want) p++;
    fputs(p, stdout);
    return 0;
}
