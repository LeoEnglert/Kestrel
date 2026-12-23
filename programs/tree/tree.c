/* tree [-adL N] [FOLDER...]: folders and files as a tree.
 *   -a hidden ones too  -d folders only  -L N only N levels deep */
#include <cmd.h>

static char F[128];
static int g_max = -1, g_dirs, g_files;

static void walk(const char *path, const char *prefix, int depth) {
    if (g_max >= 0 && depth >= g_max) return;
    int err = 0, pos = 0, n = 0;
    char *buf = kc_list(path, &err), t, *name;
    if (!buf) { printf("%s[%s]\n", prefix, strerror(-err)); return; }
    /* collect, to know which one is last */
    char *names[4096], types[4096];
    while ((name = kc_next(buf, &pos, &t)) && n < 4096) {
        if (name[0] == '.' && !F['a']) continue;
        if (F['d'] && t != 'd') continue;
        names[n] = name, types[n++] = t;
    }
    for (int i = 0; i < n; i++) {
        int last = i == n - 1;
        printf("%s%s%s%s\n", prefix, last ? "`-- " : "|-- ", names[i], types[i] == 'd' ? "/" : "");
        if (types[i] == 'd') {
            g_dirs++;
            char full[1024], pre[512];
            kc_join(path, names[i], full, sizeof full);
            snprintf(pre, sizeof pre, "%s%s", prefix, last ? "    " : "|   ");
            walk(full, pre, depth + 1);
        } else g_files++;
    }
    free(buf);
}

int main(int argc, char **argv) {
    const char *V[128];
    int first = kc_opts(argc, argv, "ad", "L", F, V, "tree [-ad] [-L LEVELS] [FOLDER...]");
    if (first < 0) return 2;
    if (V['L']) g_max = atoi(V['L']);
    if (first >= argc) argv[argc++] = ".";
    for (int i = first; i < argc; i++) {
        printf("%s\n", argv[i]);
        walk(argv[i], "", 0);
    }
    printf("\n%d folder%s", g_dirs, g_dirs == 1 ? "" : "s");
    if (!F['d']) printf(", %d file%s", g_files, g_files == 1 ? "" : "s");
    putchar('\n');
    return 0;
}
