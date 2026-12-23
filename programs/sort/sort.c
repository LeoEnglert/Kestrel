/* sort [-rnuf] [FILE...]: the lines, sorted.   -r reversed  -n by number
 *   -u each line once  -f ignore case */
#include <cmd.h>
#include <ctype.h>

static char F[128];

static int cmp_text(const char *a, const char *b) {
    if (!F['f']) return strcmp(a, b);
    for (;; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
}

static int cmp(const void *pa, const void *pb) {
    const char *a = *(char *const *)pa, *b = *(char *const *)pb;
    int r = 0;
    if (F['n']) { long x = strtol(a, NULL, 10), y = strtol(b, NULL, 10); r = x < y ? -1 : x > y; }
    if (!r) r = cmp_text(a, b);
    return F['r'] ? -r : r;
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "rnuf", NULL, F, NULL, "sort [-rnuf] [FILE...]");
    if (first < 0) return 2;
    if (first >= argc) argv[argc++] = "-";
    char **lines = NULL;
    int n = 0, cap = 0, rc = 0;
    for (int i = first; i < argc; i++) {
        FILE *f = kc_open("sort", argv[i]);
        if (!f) { rc = 2; continue; }
        int len;
        char *s = kc_slurp(f, &len);
        if (f != stdin) fclose(f);
        if (!s) continue;
        for (char *l = s; *l;) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            if (n == cap) lines = realloc(lines, sizeof *lines * (size_t)(cap = cap ? cap * 2 : 1024));
            lines[n++] = l;
            if (!nl) break;
            l = nl + 1;
        }
    }
    qsort(lines, (size_t)n, sizeof *lines, cmp);
    for (int i = 0; i < n; i++) {
        if (F['u'] && i && !cmp(&lines[i - 1], &lines[i])) continue;
        printf("%s\n", lines[i]);
    }
    return rc;
}
