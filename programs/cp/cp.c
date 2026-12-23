/* cp [-rnv] FROM... TO: copies files; -r folders with everything in them.
 *   -n never overwrite   -v name each copy
 * TO may be a folder (the copies go into it). */
#include <cmd.h>

static char F[128];

static int copy_file(const char *from, const char *to) {
    if (F['n'] && k_stat(to, &(k_stat_t){0}) == 0) return 0;
    int in = k_open(from, K_O_READ);
    if (in < 0) { fprintf(stderr, "cp: %s: %s\n", from, strerror(-in)); return 1; }
    int out = k_open(to, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (out < 0) { k_close(in); fprintf(stderr, "cp: %s: %s\n", to, strerror(-out)); return 1; }
    static char buf[65536];
    int n, rc = 0;
    while ((n = k_read(in, buf, sizeof buf)) > 0)
        for (int off = 0; off < n;) {
            int w = k_write(out, buf + off, n - off);
            if (w <= 0) { fprintf(stderr, "cp: %s: %s\n", to, strerror(w < 0 ? -w : 5)); rc = 1; n = -1; break; }
            off += w;
        }
    if (n < 0 && !rc) { fprintf(stderr, "cp: %s: %s\n", from, strerror(-n)); rc = 1; }
    k_close(in);
    k_close(out);
    if (!rc && F['v']) printf("'%s' -> '%s'\n", from, to);
    return rc;
}

static int copy(const char *from, const char *to) {
    if (!kc_is_dir(from)) return copy_file(from, to);
    if (!F['r'] && !F['R']) { fprintf(stderr, "cp: %s is a folder (use cp -r)\n", from); return 1; }
    size_t fl = strlen(from);
    if (!strncmp(to, from, fl) && to[fl] == '/') { fprintf(stderr, "cp: cannot copy %s into itself\n", from); return 1; }
    int r = k_mkdir(to);
    if (r < 0 && !(r == -EEXIST && kc_is_dir(to))) { fprintf(stderr, "cp: %s: %s\n", to, strerror(-r)); return 1; }
    if (r == 0 && F['v']) printf("'%s' -> '%s'\n", from, to);
    int err = 0, pos = 0, rc = 0;
    char *buf = kc_list(from, &err), type, *name;
    if (!buf) { fprintf(stderr, "cp: %s: %s\n", from, strerror(-err)); return 1; }
    while ((name = kc_next(buf, &pos, &type))) {
        char a[1024], b[1024];
        kc_join(from, name, a, sizeof a);
        kc_join(to, name, b, sizeof b);
        rc |= copy(a, b);
    }
    free(buf);
    return rc;
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "rRnv", NULL, F, NULL, "cp [-rnv] FROM... TO");
    if (first < 0) return 2;
    if (argc - first < 2) { fprintf(stderr, "usage: cp [-rnv] FROM... TO\n"); return 2; }
    const char *dest = argv[argc - 1];
    int dir = kc_is_dir(dest);
    if (argc - first > 2 && !dir) { fprintf(stderr, "cp: %s is not a folder\n", dest); return 2; }
    int rc = 0;
    for (int i = first; i < argc - 1; i++) {
        char to[1024];
        if (dir) kc_join(dest, kc_base(argv[i]), to, sizeof to);
        else snprintf(to, sizeof to, "%s", dest);
        rc |= copy(argv[i], to);
    }
    return rc;
}
