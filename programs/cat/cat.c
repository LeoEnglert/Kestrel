/* cat [-n] [FILE...]: writes the files (or standard input, also "-") out.
 *   -n number the lines */
#include <cmd.h>

static int g_line = 1, g_bol = 1;

static int copy(int h, int number) {
    static char buf[8192];
    int n;
    while ((n = k_read(h, buf, sizeof buf)) > 0) {
        if (!number) { if (k_write(1, buf, n) < 0) return -1; continue; }
        for (int i = 0; i < n; i++) {
            if (g_bol) { printf("%6d  ", g_line++); g_bol = 0; }
            putchar(buf[i]);
            if (buf[i] == '\n') g_bol = 1;
        }
    }
    fflush(stdout);
    return n;
}

int main(int argc, char **argv) {
    char F[128];
    int first = kc_opts(argc, argv, "n", NULL, F, NULL, "cat [-n] [FILE...]");
    if (first < 0) return 2;
    if (first >= argc) return copy(0, F['n']) < 0;
    int rc = 0;
    for (int i = first; i < argc; i++) {
        int h = strcmp(argv[i], "-") ? k_open(argv[i], K_O_READ) : 0;
        if (h < 0) { fprintf(stderr, "cat: %s: %s\n", argv[i], strerror(-h)); rc = 1; continue; }
        if (copy(h, F['n']) < 0) { fprintf(stderr, "cat: %s: cannot read it\n", argv[i]); rc = 1; }
        if (h) k_close(h);
    }
    return rc;
}
