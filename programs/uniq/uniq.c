/* uniq [-cdu] [FILE]: lines, with repeated neighbours once.   -c count them
 *   -d only repeated lines  -u only lines that are not repeated */
#include <cmd.h>

static char F[128];

static void out(const char *l, long n) {
    if ((F['d'] && n < 2) || (F['u'] && n > 1)) return;
    if (F['c']) printf("%7ld %s\n", n, l);
    else printf("%s\n", l);
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "cdu", NULL, F, NULL, "uniq [-cdu] [FILE]");
    if (first < 0) return 2;
    FILE *f = kc_open("uniq", first < argc ? argv[first] : "-");
    if (!f) return 1;
    static char prev[16384], line[16384];
    long n = 0;
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        if (l && line[l - 1] == '\n') line[l - 1] = 0;
        if (n && !strcmp(line, prev)) { n++; continue; }
        if (n) out(prev, n);
        strcpy(prev, line);
        n = 1;
    }
    if (n) out(prev, n);
    return 0;
}
