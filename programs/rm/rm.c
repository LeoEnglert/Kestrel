/* rm [-rfv] PATH...: removes files and folders (-r: with their contents;
 * -f: missing ones are no error; -v: name each one removed).
 *
 * With -r the whole tree is checked first: if anything in it may not be
 * removed (a protected or private folder, the system), nothing is deleted.
 * Like POSIX rm, "." and ".." are refused. */
#include <cmd.h>

static char F[128];

/* the entries of a folder ("t name\n" lines), or NULL with *err */
static char *list(const char *path, int *err) {
    int cap = 8192, n;
    char *buf = NULL;
    for (;;) { buf = realloc(buf, (size_t)cap + 1); n = k_list(path, buf, cap); if (n < 0 || n <= cap) break; cap = n; }
    if (n < 0) { free(buf); *err = n; return NULL; }
    buf[n] = 0;
    return buf;
}

/* walk the tree; check: report the first entry that may not go (1), else
 * remove: delete it (1 on error) */
static int walk(const char *path, int rec, int remove) {
    k_stat_t st;
    if (rec && k_stat(path, &st) == 0 && st.type == K_FT_DIR) {
        int err = 0;
        char *buf = list(path, &err);
        if (!buf) { fprintf(stderr, "rm: %s: %s%s\n", path, strerror(-err), remove ? "" : " (nothing was removed)"); return 1; }
        for (char *line = buf; *line;) {
            char *end = strchr(line, '\n');
            if (!end) break;
            *end = 0;
            char full[1024];
            snprintf(full, sizeof full, "%s/%s", path, line + 2);
            if (walk(full, 1, remove)) { free(buf); return 1; }
            line = end + 1;
        }
        free(buf);
    }
    int r = remove ? k_remove(path) : k_removable(path);
    if (r == 0 && remove && F['v']) printf("removed '%s'\n", path);
    if (r < 0) { fprintf(stderr, "rm: %s: %s%s\n", path, strerror(-r), remove ? "" : " (nothing was removed)"); return 1; }
    return 0;
}

static int dot_path(const char *p) {
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    const char *b = p + n;
    while (b > p && b[-1] != '/') b--;
    size_t bl = (size_t)(p + n - b);
    return (bl == 1 && b[0] == '.') || (bl == 2 && b[0] == '.' && b[1] == '.') || (n == 1 && p[0] == '/');
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "rRfv", NULL, F, NULL, "rm [-rfv] PATH..."), rc = 0;
    if (first < 0) return 2;
    int rec = F['r'] || F['R'];
    if (first >= argc) { if (F['f']) return 0; fprintf(stderr, "usage: rm [-rfv] PATH...\n"); return 2; }
    for (int i = first; i < argc; i++) {
        if (dot_path(argv[i])) { fprintf(stderr, "rm: refusing to remove '%s'\n", argv[i]); rc = 1; continue; }
        k_stat_t st;
        if (F['f'] && k_stat(argv[i], &st) == -ENOENT) continue;
        if (!rec && kc_is_dir(argv[i])) { fprintf(stderr, "rm: %s is a folder (use rm -r)\n", argv[i]); rc = 1; continue; }
        if (rec && walk(argv[i], 1, 0)) { rc = 1; continue; } /* check the whole tree first */
        rc |= walk(argv[i], rec, 1);
    }
    return rc;
}
