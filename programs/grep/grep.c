/* grep [-ivnclrHhFw] PATTERN [FILE...]: lines that match.
 *   -i ignore case  -v lines that do not match  -n line numbers  -c count
 *   -l only file names  -r folders too (all files in them)  -H/-h with/without
 *   file names  -F the pattern is plain text  -w whole words
 * Patterns: . any character, [abc] [a-z] [^x], * + ? repeat the one before,
 * ^ line start, $ line end, \ makes the next character plain. */
#include <cmd.h>
#include <ctype.h>

static char F[128];
static const char *g_pat;
static int g_names, g_any;

static int eqc(int a, int b) { return F['i'] ? tolower(a) == tolower(b) : a == b; }

/* length of one pattern item at p (a char, ., \x or [...]) */
static int item_len(const char *p) {
    if (*p == '\\' && p[1]) return 2;
    if (*p == '[') {
        const char *q = p + 1;
        if (*q == '^') q++;
        if (*q == ']') q++;
        while (*q && *q != ']') q++;
        return *q ? (int)(q - p) + 1 : 1;
    }
    return 1;
}

static int item_match(const char *p, int c) {
    if (!c) return 0;
    if (*p == '.') return 1;
    if (*p == '\\' && p[1]) return eqc(p[1], c);
    if (*p == '[' && item_len(p) > 1) {
        const char *q = p + 1;
        int neg = *q == '^', ok = 0;
        if (neg) q++;
        for (int first = 1; *q && (first || *q != ']'); q++, first = 0) {
            if (q[1] == '-' && q[2] && q[2] != ']') {
                if ((c >= q[0] && c <= q[2]) || (F['i'] && tolower(c) >= tolower(q[0]) && tolower(c) <= tolower(q[2]))) ok = 1;
                q += 2;
            } else if (eqc(*q, c)) ok = 1;
        }
        return ok != neg;
    }
    return eqc(*p, c);
}

static int match_here(const char *p, const char *s, const char *line);

static int match_rep(const char *item, int ilen, int min, int max, const char *rest, const char *s, const char *line) {
    const char *t = s;
    int n = 0;
    while ((max < 0 || n < max) && *t && item_match(item, (unsigned char)*t)) t++, n++;
    for (; n >= min; n--, t--) /* longest first */
        if (match_here(rest, t, line)) return 1;
    (void)ilen;
    return 0;
}

static const char *g_end; /* where the match ended (for -w) */

static int match_here(const char *p, const char *s, const char *line) {
    if (!*p) { g_end = s; return 1; }
    if (p[0] == '$' && !p[1]) { if (!*s) { g_end = s; return 1; } return 0; }
    int il = item_len(p);
    char op = p[il];
    if (op == '*') return match_rep(p, il, 0, -1, p + il + 1, s, line);
    if (op == '+') return match_rep(p, il, 1, -1, p + il + 1, s, line);
    if (op == '?') return match_rep(p, il, 0, 1, p + il + 1, s, line);
    if (*s && item_match(p, (unsigned char)*s)) return match_here(p + il, s + 1, line);
    return 0;
}

static int is_word(int c) { return isalnum(c) || c == '_'; }

static int matches(const char *line) {
    if (F['F']) {
        size_t n = strlen(g_pat);
        for (const char *s = line; *s; s++) {
            size_t i = 0;
            while (i < n && s[i] && eqc((unsigned char)s[i], (unsigned char)g_pat[i])) i++;
            if (i == n && (!F['w'] || ((s == line || !is_word((unsigned char)s[-1])) && !is_word((unsigned char)s[n])))) return 1;
        }
        return !n;
    }
    if (g_pat[0] == '^') return match_here(g_pat + 1, line, line) && (!F['w'] || !is_word((unsigned char)*g_end));
    const char *s = line;
    do {
        if (match_here(g_pat, s, line) &&
            (!F['w'] || ((s == line || !is_word((unsigned char)s[-1])) && !is_word((unsigned char)*g_end))))
            return 1;
    } while (*s++);
    return 0;
}

static int grep_file(const char *name) {
    FILE *f = kc_open("grep", name);
    if (!f) return 2;
    static char line[16384];
    long n = 0, count = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        size_t l = strlen(line);
        int nl = l && line[l - 1] == '\n';
        if (nl) line[--l] = 0;
        if (matches(line) == !F['v']) {
            count++;
            g_any = 1;
            if (F['l']) break;
            if (F['c']) continue;
            if (g_names) printf("%s:", name);
            if (F['n']) printf("%ld:", n);
            printf("%s\n", line);
        }
    }
    if (f != stdin) fclose(f);
    if (F['l'] && count) printf("%s\n", name);
    else if (F['c']) { if (g_names) printf("%s:", name); printf("%ld\n", count); }
    return 0;
}

static int walk(const char *path) {
    if (!kc_is_dir(path)) return grep_file(path);
    int err = 0, pos = 0, rc = 0;
    char *buf = kc_list(path, &err), type, *name;
    if (!buf) { fprintf(stderr, "grep: %s: %s\n", path, strerror(-err)); return 2; }
    while ((name = kc_next(buf, &pos, &type))) {
        char full[1024];
        kc_join(path, name, full, sizeof full);
        if (type == 'd') rc |= walk(full);
        else if (type == 'f') rc |= grep_file(full);
    }
    free(buf);
    return rc;
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "ivnclrRHhFEw", "e", F, NULL, "grep [-ivnclrHhFw] PATTERN [FILE...]");
    if (first < 0) return 2;
    if (F['R']) F['r'] = 1;
    if (first >= argc) { fprintf(stderr, "usage: grep [-ivnclrHhFw] PATTERN [FILE...]\n"); return 2; }
    g_pat = argv[first++];
    int nfiles = argc - first, rc = 0;
    if (!nfiles) { if (F['r']) argv[argc++] = "."; else argv[argc++] = "-"; nfiles = 1; }
    g_names = !F['h'] && (F['H'] || nfiles > 1 || F['r']);
    for (int i = first; i < argc; i++) {
        if (kc_is_dir(argv[i])) {
            if (!F['r']) { fprintf(stderr, "grep: %s is a folder (use grep -r)\n", argv[i]); rc = 2; continue; }
            rc |= walk(argv[i]);
        } else rc |= grep_file(argv[i]);
    }
    return rc & 2 ? 2 : !g_any;
}
