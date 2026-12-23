/* du [-shac] [PATH...]: how much space folders take.   -s only the total
 *   of each PATH  -h sizes as 1.5K  -a files too  -c a grand total
 * Sizes in KB (1024 bytes) without -h. */
#include <cmd.h>

static char F[128];

static void show(int64_t bytes, const char *path) {
    char t[32];
    if (F['h']) kc_human(bytes, t, sizeof t);
    else snprintf(t, sizeof t, "%lld", (long long)((bytes + 1023) / 1024));
    printf("%-7s %s\n", t, path);
}

static int64_t walk(const char *path, int depth) {
    k_stat_t st;
    if (k_stat(path, &st) < 0) { fprintf(stderr, "du: %s: cannot read it\n", path); return 0; }
    if (st.type != K_FT_DIR) {
        if (F['a'] && !F['s'] && depth) show(st.size, path);
        return st.size;
    }
    int64_t total = 0;
    int err = 0, pos = 0;
    char *buf = kc_list(path, &err), t, *name;
    if (!buf) { fprintf(stderr, "du: %s: %s\n", path, strerror(-err)); return 0; }
    while ((name = kc_next(buf, &pos, &t))) {
        char full[1024];
        kc_join(path, name, full, sizeof full);
        total += walk(full, depth + 1);
    }
    free(buf);
    if (!F['s'] || !depth) show(total, path);
    return total;
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "shac", NULL, F, NULL, "du [-shac] [PATH...]");
    if (first < 0) return 2;
    if (first >= argc) argv[argc++] = ".";
    int64_t all = 0;
    for (int i = first; i < argc; i++) {
        int64_t n = walk(argv[i], 0);
        if (!kc_is_dir(argv[i])) show(n, argv[i]);
        all += n;
    }
    if (F['c']) show(all, "total");
    return 0;
}
