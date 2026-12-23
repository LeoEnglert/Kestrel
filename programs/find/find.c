/* find [PATH...] [-name PATTERN] [-iname PATTERN] [-type f|d] [-maxdepth N] [-size +N|-N[K|M]]:
 * every file and folder under PATH (.) that fits, one per line. */
#include <cmd.h>
#include <ctype.h>

static const char *g_name, *g_iname;
static char g_type;
static int g_maxdepth = -1, g_size_sign;
static int64_t g_size;

static int ifit(const char *p, const char *s) {
    char a[256], b[256];
    int i;
    for (i = 0; p[i] && i < 255; i++) a[i] = (char)tolower((unsigned char)p[i]);
    a[i] = 0;
    for (i = 0; s[i] && i < 255; i++) b[i] = (char)tolower((unsigned char)s[i]);
    b[i] = 0;
    return kc_match(a, b);
}

static void visit(const char *path, char type, int depth) {
    const char *base = kc_base(path);
    int ok = 1;
    if (g_name && !kc_match(g_name, base)) ok = 0;
    if (g_iname && !ifit(g_iname, base)) ok = 0;
    if (g_type && g_type != type) ok = 0;
    if (ok && g_size_sign) {
        k_stat_t st = {0};
        k_stat(path, &st);
        if (type != 'f' || (g_size_sign > 0 ? st.size <= g_size : st.size >= g_size)) ok = 0;
    }
    if (ok) printf("%s\n", path);
    if (type != 'd' || (g_maxdepth >= 0 && depth >= g_maxdepth)) return;
    int err = 0, pos = 0;
    char *buf = kc_list(path, &err), t, *name;
    if (!buf) { fprintf(stderr, "find: %s: %s\n", path, strerror(-err)); return; }
    while ((name = kc_next(buf, &pos, &t))) {
        char full[1024];
        kc_join(path, name, full, sizeof full);
        visit(full, t, depth + 1);
    }
    free(buf);
}

int main(int argc, char **argv) {
    int i = 1, nstart = 0;
    const char *starts[64];
    for (; i < argc && argv[i][0] != '-' && nstart < 64; i++) starts[nstart++] = argv[i];
    for (; i < argc; i += 2) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!v) { fprintf(stderr, "find: %s needs a value\n", o); return 2; }
        if (!strcmp(o, "-name")) g_name = v;
        else if (!strcmp(o, "-iname")) g_iname = v;
        else if (!strcmp(o, "-type")) g_type = v[0];
        else if (!strcmp(o, "-maxdepth")) g_maxdepth = atoi(v);
        else if (!strcmp(o, "-size")) {
            g_size_sign = v[0] == '-' ? -1 : 1;
            char *end;
            g_size = strtol(v + (v[0] == '+' || v[0] == '-'), &end, 10);
            if (*end == 'k' || *end == 'K') g_size *= 1024;
            else if (*end == 'M') g_size *= 1024 * 1024;
            else if (*end == 'G') g_size *= 1024LL * 1024 * 1024;
        } else { fprintf(stderr, "find: unknown %s\nusage: find [PATH...] [-name P] [-iname P] [-type f|d] [-maxdepth N] [-size +N]\n", o); return 2; }
    }
    if (!nstart) starts[nstart++] = ".";
    int rc = 0;
    for (int s = 0; s < nstart; s++) {
        k_stat_t st;
        int r = k_stat(starts[s], &st);
        if (r < 0) { fprintf(stderr, "find: %s: %s\n", starts[s], strerror(-r)); rc = 1; continue; }
        visit(starts[s], st.type == K_FT_DIR ? 'd' : st.type == K_FT_FILE ? 'f' : 'o', 0);
    }
    return rc;
}
