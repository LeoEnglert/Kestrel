/* tail [-n N] [-c N] [FILE...]: the last 10 (N) lines, or N bytes. "-5" = -n 5;
 * -n +N: from line N on. */
#include <cmd.h>

int main(int argc, char **argv) {
    char F[128];
    const char *V[128];
    int lines = 10, from = 0;
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9') { lines = atoi(argv[1] + 1); argv[1] = argv[0]; argv++, argc--; }
    int first = kc_opts(argc, argv, "q", "nc", F, V, "tail [-n LINES] [-c BYTES] [FILE...]");
    if (first < 0) return 2;
    if (V['n']) { from = V['n'][0] == '+'; lines = atoi(V['n'] + from); }
    int bytes = V['c'] ? atoi(V['c']) : -1, rc = 0, nfiles = argc - first;
    if (!nfiles) argv[argc++] = "-", nfiles = 1;
    for (int i = first; i < argc; i++) {
        FILE *f = kc_open("tail", argv[i]);
        if (!f) { rc = 1; continue; }
        int len;
        char *s = kc_slurp(f, &len);
        if (f != stdin) fclose(f);
        if (!s) { rc = 1; continue; }
        if (nfiles > 1 && !F['q']) printf("%s==> %s <==\n", i > first ? "\n" : "", argv[i]);
        int start;
        if (bytes >= 0) start = len > bytes ? len - bytes : 0;
        else if (from) { /* from line N */
            start = 0;
            for (int l = 1; l < lines && start < len; start++) if (s[start] == '\n') l++;
        } else {
            start = len;
            int n = 0;
            if (start > 0 && s[start - 1] == '\n') start--; /* the last line's end */
            while (start > 0) { if (s[start - 1] == '\n' && ++n == lines) break; start--; }
        }
        fwrite(s + start, 1, (size_t)(len - start), stdout);
        free(s);
    }
    return rc;
}
