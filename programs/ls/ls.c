/* ls [-laAhRSrtd1] [PATH...]: lists folders.
 *   -l long: type, may-change, size, modified, name   -a also hidden (. names), . and ..
 *   -A hidden, without . and ..   -h sizes as 1.5K   -R folders inside too
 *   -S by size   -t by time (newest first)   -r reversed   -d the folder itself   -1 one per line
 * Folders end with '/'. Long lines: type (d folder, - file), size, modified, name. */
#include <cmd.h>

typedef struct { char *name; char type; int64_t size, mtime; } ent;

static char F[128];
static int g_rc;

static int cmp(const void *pa, const void *pb) {
    const ent *a = pa, *b = pb;
    int r = 0;
    if (F['S']) r = a->size > b->size ? -1 : a->size < b->size;
    else if (F['t']) r = a->mtime > b->mtime ? -1 : a->mtime < b->mtime;
    if (!r) r = strcmp(a->name, b->name);
    return F['r'] ? -r : r;
}

static void fill(ent *e, const char *full) {
    k_stat_t st = {0};
    if (k_stat(full, &st) == 0) {
        e->size = st.size, e->mtime = st.mtime_ms;
        if (!e->type) e->type = st.type == K_FT_DIR ? 'd' : st.type == K_FT_FILE ? 'f' : 'o';
    }
}

static void print(ent *v, int n) {
    if (F['l']) {
        for (int i = 0; i < n; i++) {
            char size[32], when[32];
            if (F['h']) kc_human(v[i].size, size, sizeof size);
            else snprintf(size, sizeof size, "%lld", (long long)v[i].size);
            kc_fmt_time(v[i].mtime, when, sizeof when);
            printf("%c %9s  %s  %s%s\n", v[i].type == 'd' ? 'd' : v[i].type == 'f' ? '-' : '?',
                   size, when, v[i].name, v[i].type == 'd' ? "/" : "");
        }
        return;
    }
    if (F['1']) {
        for (int i = 0; i < n; i++) printf("%s%s\n", v[i].name, v[i].type == 'd' ? "/" : "");
        return;
    }
    /* columns, filled down, in 80 characters */
    int w = 0;
    for (int i = 0; i < n; i++) {
        int l = (int)strlen(v[i].name) + (v[i].type == 'd');
        if (l > w) w = l;
    }
    w += 2;
    int cols = 80 / w;
    if (cols < 1) cols = 1;
    int rows = (n + cols - 1) / cols;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int i = c * rows + r;
            if (i >= n) break;
            int l = printf("%s%s", v[i].name, v[i].type == 'd' ? "/" : "");
            if ((c + 1) * rows + r < n) printf("%*s", w - l, "");
        }
        putchar('\n');
    }
}

static void list(const char *path, int header) {
    int err = 0;
    char *buf = kc_list(path, &err);
    if (!buf) { fprintf(stderr, "ls: %s: %s\n", path, strerror(-err)); g_rc = 1; return; }
    if (header) printf("%s:\n", path);
    int cap = 64, n = 0, pos = 0;
    ent *v = malloc(sizeof *v * (size_t)cap);
    char type, *name, full[1024];
    if (F['a']) {
        const char *dots[2] = { ".", ".." };
        for (int i = 0; i < 2; i++) {
            v[n] = (ent){ (char *)dots[i], 'd', 0, 0 };
            kc_join(path, dots[i], full, sizeof full);
            fill(&v[n++], full);
        }
    }
    while ((name = kc_next(buf, &pos, &type))) {
        if (name[0] == '.' && !F['a'] && !F['A']) continue;
        if (n == cap) v = realloc(v, sizeof *v * (size_t)(cap *= 2));
        v[n] = (ent){ name, type, 0, 0 };
        if (F['l'] || F['S'] || F['t']) { kc_join(path, name, full, sizeof full); fill(&v[n], full); }
        n++;
    }
    qsort(v, (size_t)n, sizeof *v, cmp);
    if (F['l']) {
        int64_t total = 0;
        for (int i = 0; i < n; i++) if (v[i].type == 'f') total += v[i].size;
        char t[32];
        if (F['h']) kc_human(total, t, sizeof t); else snprintf(t, sizeof t, "%lld", (long long)total);
        printf("total %s\n", t);
    }
    print(v, n);
    if (F['R'])
        for (int i = 0; i < n; i++)
            if (v[i].type == 'd' && strcmp(v[i].name, ".") && strcmp(v[i].name, "..")) {
                kc_join(path, v[i].name, full, sizeof full);
                putchar('\n');
                list(full, 1);
            }
    free(v);
    free(buf);
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "laAhRStrd1C", NULL, F, NULL, "ls [-laAhRSrtd1] [PATH...]");
    if (first < 0) return 2;
    if (first >= argc) { argv[argc++] = "."; }
    /* files first, then the folders */
    int nfiles = 0, nops = argc - first;
    ent *files = malloc(sizeof *files * (size_t)(nops + 1));
    for (int i = first; i < argc; i++) {
        k_stat_t st;
        int r = k_stat(argv[i], &st);
        if (r < 0) { fprintf(stderr, "ls: %s: %s\n", argv[i], strerror(-r)); g_rc = 1; continue; }
        if (st.type != K_FT_DIR || F['d']) {
            files[nfiles] = (ent){ argv[i], 0, 0, 0 };
            fill(&files[nfiles++], argv[i]);
        }
    }
    qsort(files, (size_t)nfiles, sizeof *files, cmp);
    print(files, nfiles);
    int shown = nfiles;
    if (!F['d'])
        for (int i = first; i < argc; i++)
            if (kc_is_dir(argv[i])) {
                if (shown++) putchar('\n');
                list(argv[i], nops > 1 || F['R']);
            }
    free(files);
    return g_rc;
}
