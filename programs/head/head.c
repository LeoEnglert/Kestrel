/* head [-n N] [-c N] [FILE...]: the first 10 (N) lines, or N bytes. "-5" = -n 5. */
#include <cmd.h>

int main(int argc, char **argv) {
    char F[128];
    const char *V[128];
    int lines = 10;
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9') { lines = atoi(argv[1] + 1); argv[1] = argv[0]; argv++, argc--; }
    int first = kc_opts(argc, argv, "q", "nc", F, V, "head [-n LINES] [-c BYTES] [FILE...]");
    if (first < 0) return 2;
    if (V['n']) lines = atoi(V['n']);
    int bytes = V['c'] ? atoi(V['c']) : -1, rc = 0, nfiles = argc - first;
    if (!nfiles) argv[argc++] = "-", nfiles = 1;
    for (int i = first; i < argc; i++) {
        FILE *f = kc_open("head", argv[i]);
        if (!f) { rc = 1; continue; }
        if (nfiles > 1 && !F['q']) printf("%s==> %s <==\n", i > first ? "\n" : "", argv[i]);
        int c, n = 0;
        if (bytes >= 0) while (n < bytes && (c = fgetc(f)) != EOF) putchar(c), n++;
        else while (n < lines && (c = fgetc(f)) != EOF) { putchar(c); if (c == '\n') n++; }
        if (f != stdin) fclose(f);
    }
    return rc;
}
