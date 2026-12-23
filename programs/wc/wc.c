/* wc [-lwc] [FILE...]: lines, words and bytes (all three without options). */
#include <cmd.h>

static char F[128];

static void show(long l, long w, long c, const char *name) {
    if (F['l']) printf("%7ld ", l);
    if (F['w']) printf("%7ld ", w);
    if (F['c']) printf("%7ld ", c);
    if (!*name) { printf("\n"); return; }
    printf("%s\n", *name ? name : "");
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "lwcm", NULL, F, NULL, "wc [-lwc] [FILE...]");
    if (first < 0) return 2;
    if (F['m']) F['c'] = 1;
    if (!F['l'] && !F['w'] && !F['c']) F['l'] = F['w'] = F['c'] = 1;
    int rc = 0, n = argc - first;
    long tl = 0, tw = 0, tc = 0;
    if (!n) argv[argc++] = "-";
    for (int i = first; i < argc; i++) {
        FILE *f = kc_open("wc", argv[i]);
        if (!f) { rc = 1; continue; }
        long l = 0, w = 0, c = 0;
        int ch, inword = 0;
        while ((ch = fgetc(f)) != EOF) {
            c++;
            if (ch == '\n') l++;
            int sp = ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r';
            if (!sp && !inword) w++;
            inword = !sp;
        }
        if (f != stdin) fclose(f);
        show(l, w, c, n ? argv[i] : "");
        tl += l, tw += w, tc += c;
    }
    if (n > 1) show(tl, tw, tc, "total");
    return rc;
}
