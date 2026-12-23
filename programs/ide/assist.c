/* Kestrel IDE: code assistance (KST-234).
 *
 * - Errors while typing: shortly after the text changes, the current file is
 *   checked by wcc -fsyntax-only (the compiler cc uses); its errors become
 *   red underlines in the editor, the message is shown under the mouse and
 *   in the status bar.
 * - Completion and parameter hints: the editor control does them itself
 *   from a word list: every function, macro, type and constant of the SDK's
 *   headers (/system/sdk/c/include) with its declaration and the comment
 *   that documents it, plus the names of the file being edited.
 * - The Library Reference (Help, F1): every library name, searchable, with
 *   its declaration and documentation; Insert writes a call into the code. */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assist.h"

#define SDK_INC "/system/sdk/c/include"
#define SDK_DOC "/system/sdk/c/doc/libc.txt"
#define SIG_MAX 300
#define DOC_MAX 900

typedef struct { char *name, *sig, *doc; const char *origin; } word;
typedef struct { word *w; int n, cap; } wlist;

static wlist g_lib, g_file;
static int g_win, g_code;
static char g_dir[900];         /* the IDE's data folder */
static char g_home[900];
static char *g_text;            /* the text being checked */
static int g_check = -1;        /* the wcc process */
static int g_gen = -1, g_dirty;
static int64_t g_changed;
static char g_marks_path[1100], g_check_c[1100];
/* the errors of the last check (for the status bar) */
typedef struct { int line; char msg[200]; } err;
static err g_err[64];
static int g_nerr;

/* ---- word lists ---- */
static const char *const KEYWORDS[] = {
    "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
    "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed",
    "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while", "bool",
    "true", "false", "NULL", "_Bool", NULL };

static int is_keyword(const char *s, int n) {
    for (int i = 0; KEYWORDS[i]; i++)
        if ((int)strlen(KEYWORDS[i]) == n && !memcmp(KEYWORDS[i], s, (size_t)n)) return 1;
    return 0;
}
static int ident(int c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* s, n with runs of white space as one space, trimmed; tabs and newlines never stay (the list's separators) */
static char *squeeze(const char *s, int n, int max) {
    char *o = malloc((size_t)(n < max ? n : max) + 4);
    int k = 0;
    for (int i = 0; i < n && k < max; i++) {
        char c = s[i] == '\t' || s[i] == '\n' || s[i] == '\r' ? ' ' : s[i];
        if (c == ' ' && (k == 0 || o[k - 1] == ' ')) continue;
        o[k++] = c;
    }
    while (k > 0 && o[k - 1] == ' ') k--;
    if (k == max) o[k++] = '.', o[k++] = '.', o[k++] = '.';
    o[k] = 0;
    return o;
}

static word *add(wlist *L, const char *name, int nl, const char *sig, int sl, const char *doc, int dl, const char *origin) {
    if (nl <= 0 || nl > 80 || name[0] == '_' || (name[0] >= '0' && name[0] <= '9') || is_keyword(name, nl)) return NULL;
    if (L->n == L->cap) L->w = realloc(L->w, (size_t)(L->cap = L->cap ? L->cap * 2 : 512) * sizeof *L->w);
    word *w = &L->w[L->n++];
    w->name = squeeze(name, nl, 80);
    w->sig = squeeze(sig ? sig : "", sig ? sl : 0, SIG_MAX);
    w->doc = squeeze(doc ? doc : "", doc ? dl : 0, DOC_MAX);
    w->origin = origin;
    return w;
}

static void clear(wlist *L) {
    for (int i = 0; i < L->n; i++) free(L->w[i].name), free(L->w[i].sig), free(L->w[i].doc);
    L->n = 0;
}

/* the Library Reference lists Kestrel's ui.h first, then the headers most programs use */
static int rank(const char *origin) {
    static const char *const first[] = { "<ui.h>", "<stdio.h>", "<stdlib.h>", "<string.h>", "<math.h>", "<ctype.h>", "<time.h>", NULL };
    for (int i = 0; origin && first[i]; i++) if (!strcmp(origin, first[i])) return i;
    return 20;
}
static int by_header(const void *a, const void *b) {
    const word *x = &g_lib.w[*(const int *)a], *y = &g_lib.w[*(const int *)b];
    int r = rank(x->origin) - rank(y->origin);
    if (r) return r;
    if (x->origin && y->origin && (r = strcmp(x->origin, y->origin))) return r;
    return strcasecmp(x->name, y->name);
}

static int by_name(const void *a, const void *b) {
    const word *x = a, *y = b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}

/* ---- a C reader good enough for headers: declarations, macros, enum
 * constants, typedefs, each with the comment above it or behind it ---- */
typedef struct {
    wlist *L;
    const char *origin;
    const char *p;
    int line;
    char doc[DOC_MAX];   /* the comment before the next declaration */
    int doc_end;         /* the line it ended on */
    word *last;          /* the last word added, and its line: a comment behind it is its documentation */
    int last_line;
} reader;

static void set_doc(word *w, const char *c) {
    if (!w || w->doc[0]) return;
    free(w->doc);
    w->doc = squeeze(c, (int)strlen(c), DOC_MAX);
}

/* a comment at r->p; returns its text (without the markers) */
static int comment(reader *r, char *out, int cap) {
    int k = 0, block = r->p[1] == '*';
    r->p += 2;
    while (*r->p) {
        if (block && r->p[0] == '*' && r->p[1] == '/') { r->p += 2; break; }
        if (!block && *r->p == '\n') break;
        if (*r->p == '\n') r->line++;
        if (k < cap - 1) {
            char c = *r->p;
            if (block && c == '*' && k > 0 && out[k - 1] == ' ') { r->p++; continue; } /* the " * " of each line */
            out[k++] = c == '\n' ? ' ' : c;
        }
        r->p++;
    }
    out[k] = 0;
    return k;
}

/* the comment just read: whose documentation is it? */
static void place_comment(reader *r, const char *c, int start_line, int stmt_len) {
    while (*c == ' ') c++;
    if (!strncmp(c, "---", 3)) { r->doc[0] = 0; return; } /* a section's title, not documentation */
    if (r->last && start_line == r->last_line && !stmt_len) { set_doc(r->last, c); return; }
    if (stmt_len) return;
    if (r->doc[0] && r->doc_end >= start_line - 1) { /* one more line of the same comment */
        size_t n = strlen(r->doc);
        snprintf(r->doc + n, sizeof r->doc - n, " %s", c);
    } else snprintf(r->doc, sizeof r->doc, "%s", c);
    r->doc_end = r->line;
}

static const char *doc_for(reader *r, int line) { return r->doc[0] && r->doc_end >= line - 1 ? r->doc : ""; }

/* past the block at r->p ('{'), strings and comments included */
static void skip_block(reader *r) {
    int depth = 0;
    while (*r->p) {
        char c = *r->p;
        if (c == '\n') r->line++;
        if (c == '/' && (r->p[1] == '*' || r->p[1] == '/')) { char tmp[4]; comment(r, tmp, sizeof tmp); continue; }
        if (c == '"' || c == '\'') {
            r->p++;
            while (*r->p && *r->p != c) { if (*r->p == '\\' && r->p[1]) r->p++; if (*r->p == '\n') r->line++; r->p++; }
        } else if (c == '{') depth++;
        else if (c == '}' && --depth == 0) { r->p++; return; }
        if (*r->p) r->p++;
    }
}

/* last identifier in s[0, n) */
static const char *last_ident(const char *s, int n, int *len) {
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == ']')) { /* int table[8]: table */
        if (s[n - 1] == ']') while (n > 0 && s[n - 1] != '[') n--;
        if (n > 0) n--;
    }
    int e = n;
    while (e > 0 && !ident(s[e - 1])) e--;
    int b = e;
    while (b > 0 && ident(s[b - 1])) b--;
    *len = e - b;
    return s + b;
}

static void declaration(reader *r, char *s, int n, int line) {
    while (n > 0 && s[n - 1] == ' ') n--;
    while (n > 0 && *s == ' ') s++, n--;
    if (n <= 0) return;
    s[n] = 0;
    static const char *const cut[] = { " K_IMPORT(", "K_IMPORT(", " __attribute__", " __asm__", " __THROW", NULL };
    for (int i = 0; cut[i]; i++) {
        char *q = strstr(s, cut[i]);
        if (q) *q = 0, n = (int)(q - s);
    }
    static const char *const drop[] = { "extern ", "static inline ", "static ", "inline ", NULL };
    for (int i = 0; drop[i]; i++)
        if (!strncmp(s, drop[i], strlen(drop[i]))) s += strlen(drop[i]), n -= (int)strlen(drop[i]);
    const char *doc = doc_for(r, line);
    const char *name;
    int nl;
    char *paren = strchr(s, '(');
    if (!strncmp(s, "typedef ", 8)) {
        char *fp = strstr(s, "(*");
        if (fp) { name = fp + 2; while (*name == ' ') name++; nl = 0; while (ident(name[nl])) nl++; }
        else name = last_ident(s, n, &nl);
    } else if (paren) {
        char *fp = strstr(s, "(*");
        if (fp && fp < paren + 1) { name = fp + 2; while (*name == ' ') name++; nl = 0; while (ident(name[nl])) nl++; }
        else {
            int e = (int)(paren - s);
            while (e > 0 && s[e - 1] == ' ') e--;
            int b = e;
            while (b > 0 && ident(s[b - 1])) b--;
            name = s + b, nl = e - b;
        }
    } else {
        if ((!strncmp(s, "struct ", 7) || !strncmp(s, "union ", 6) || !strncmp(s, "enum ", 5)) && !strchr(strchr(s, ' ') + 1, ' '))
            return; /* struct x; */
        name = last_ident(s, n, &nl);
    }
    word *w = add(r->L, name, nl, s, n, doc, (int)strlen(doc), r->origin);
    if (w) r->last = w, r->last_line = r->line;
    r->doc[0] = 0;
}

/* the constants of enum { ... } at r->p ('{') */
static void enum_body(reader *r) {
    r->p++;
    char e[400];
    int k = 0, depth = 0, start = r->line;
    for (;;) {
        char c = *r->p;
        if (!c) return;
        if (c == '/' && (r->p[1] == '*' || r->p[1] == '/')) {
            char cm[DOC_MAX];
            int l0 = r->line;
            comment(r, cm, sizeof cm);
            place_comment(r, cm, l0, k);
            continue;
        }
        if (c == '\n') r->line++;
        if (c == '(') depth++;
        if (c == ')') depth--;
        if ((c == ',' && !depth) || c == '}') {
            e[k] = 0;
            int nl = 0;
            const char *s = e;
            while (*s == ' ' || *s == '\n' || *s == '\t') s++;
            while (ident(s[nl])) nl++;
            if (nl) {
                const char *doc = doc_for(r, start);
                word *w = add(r->L, s, nl, s, (int)strlen(s), doc, (int)strlen(doc), r->origin);
                if (w) r->last = w, r->last_line = r->line;
                r->doc[0] = 0;
            }
            k = 0;
            r->p++;
            if (c == '}') return;
            continue;
        }
        if (k == 0 && (c == ' ' || c == '\n' || c == '\t')) { r->p++; continue; }
        if (k == 0) start = r->line;
        if (k < (int)sizeof e - 1) e[k++] = c;
        r->p++;
    }
}

/* the members of a struct's body [b, e) as words "TYPE.member" (the editor
 * lists them after '.' and '->'); int x, y; gives two, comments document them */
static void members(wlist *L, const char *b, const char *e, const char *T, const char *origin) {
    char st[1024], doc[DOC_MAX] = "", base[400];
    int k = 0, first = -1;
    const char *p = b;
    while (p < e) {
        char c = *p;
        if (c == '/' && p + 1 < e && (p[1] == '*' || p[1] == '/')) { /* behind a member: its documentation; else the next one's */
            int block = p[1] == '*';
            const char *from = p + 2, *q = from;
            while (q < e && (block ? !(q[0] == '*' && q + 1 < e && q[1] == '/') : *q != '\n')) q++;
            p = block && q < e ? q + 2 : q;
            char *txt = squeeze(from, (int)(q - from), DOC_MAX);
            if (first >= 0 && !k) for (int i = first; i < L->n; i++) set_doc(&L->w[i], txt);
            else if (!k) snprintf(doc, sizeof doc, "%s", txt);
            free(txt);
            continue;
        }
        if (c == '\n') { first = -1; p++; if (k && st[k - 1] != ' ') st[k++] = ' '; continue; }
        if (c == '{') { /* a struct or union inside: its members are not listed (only its name) */
            int d = 0;
            while (p < e) { if (*p == '{') d++; else if (*p == '}' && --d == 0) { p++; break; } p++; }
            if (k < (int)sizeof st - 8) memcpy(st + k, "{...}", 5), k += 5;
            continue;
        }
        if (c == ';') {
            st[k] = 0;
            /* split at commas outside brackets: int x, *y, z[4] */
            int depth = 0, s0 = 0, part = 0, start_n = L->n;
            char *sp = st;
            while (*sp == ' ') sp++;
            int sl = (int)strlen(sp);
            for (int i = 0; i <= sl; i++) {
                char ch = sp[i];
                if (ch == '(' || ch == '[') depth++;
                else if (ch == ')' || ch == ']') depth--;
                if (ch && (ch != ',' || depth)) continue;
                char d[400];
                int dl = i - s0;
                if (dl <= 0 || dl >= (int)sizeof d) { s0 = i + 1; continue; }
                memcpy(d, sp + s0, (size_t)dl), d[dl] = 0;
                int nl = 0;
                const char *name;
                char *fp = strstr(d, "(*");
                if (fp) { name = fp + 2; while (*name == ' ') name++; while (ident(name[nl])) nl++; }
                else name = last_ident(d, dl, &nl);
                if (part == 0) { /* the type: what comes before the first name */
                    int bl = (int)(name - d);
                    while (bl > 0 && (d[bl - 1] == ' ' || d[bl - 1] == '*')) bl--;
                    snprintf(base, sizeof base, "%.*s", bl, d);
                }
                if (nl > 0 && !(name[0] >= '0' && name[0] <= '9')) {
                    char full[300], sig[800];
                    int fl = snprintf(full, sizeof full, "%s.%.*s", T, nl, name);
                    const char *decl = d;
                    while (*decl == ' ') decl++;
                    int gl = part == 0 ? snprintf(sig, sizeof sig, "%s", decl) : snprintf(sig, sizeof sig, "%s %s", base, decl);
                    if (fl > 0 && fl < (int)sizeof full && gl > 0 && gl < (int)sizeof sig) add(L, full, fl, sig, gl, doc, (int)strlen(doc), origin);
                }
                part++;
                s0 = i + 1;
            }
            first = L->n > start_n ? start_n : -1;
            doc[0] = 0;
            k = 0;
            p++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') { if (k && st[k - 1] != ' ') st[k++] = ' '; p++; continue; }
        if (k < (int)sizeof st - 8) st[k++] = c;
        p++;
    }
}

/* after "struct NAME {" or "typedef struct {": the tag (NAME) */
static int struct_tag(const char *st, char *tag, int cap) {
    const char *n = NULL;
    for (const char *q = st; *q; q++) {
        if (q != st && ident(q[-1])) continue;
        if (!strncmp(q, "struct", 6) && !ident(q[6])) { n = q + 6; break; }
        if (!strncmp(q, "union", 5) && !ident(q[5])) { n = q + 5; break; }
    }
    if (!n) return -1;
    while (*n == ' ') n++;
    int l = 0;
    while (ident(n[l])) l++;
    if (l >= cap) l = 0;
    memcpy(tag, n, (size_t)l), tag[l] = 0;
    return l;
}

static void read_c(wlist *L, const char *text, const char *origin) {
    reader r = { L, origin, text, 1, "", -10, NULL, -10 };
    static char st[4096];
    int k = 0, st_line = 1, bol = 1;
    const char *pend_b = NULL, *pend_e = NULL; /* the body of the struct in this statement */
    int pend_typedef = 0;
    while (*r.p) {
        char c = *r.p;
        if (c == '\n') { r.line++; r.p++; bol = 1; if (k && st[k - 1] != ' ') st[k++] = ' '; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { r.p++; if (k && st[k - 1] != ' ') st[k++] = ' '; continue; }
        if (c == '/' && (r.p[1] == '*' || r.p[1] == '/')) {
            char cm[DOC_MAX];
            int l0 = r.line;
            comment(&r, cm, sizeof cm);
            place_comment(&r, cm, l0, k);
            continue;
        }
        if (bol && c == '#') { /* a directive: #define NAME ... */
            char d[600];
            int n = 0, l0 = r.line;
            char trail[DOC_MAX] = "";
            while (*r.p && *r.p != '\n') {
                if (r.p[0] == '\\' && r.p[1] == '\n') { r.p += 2; r.line++; continue; }
                if (r.p[0] == '/' && (r.p[1] == '*' || r.p[1] == '/')) { comment(&r, trail, sizeof trail); continue; }
                if (n < (int)sizeof d - 1) d[n++] = *r.p;
                r.p++;
            }
            d[n] = 0;
            const char *q = d + 1;
            while (*q == ' ') q++;
            if (!strncmp(q, "define ", 7) && !k) {
                const char *name = q + 7;
                while (*name == ' ') name++;
                int nl = 0;
                while (ident(name[nl])) nl++;
                const char *val = name + nl;
                while (*val == ' ' || *val == '\t') val++;
                int guard = !*val && nl > 2 && !strcmp(name + nl - 2, "_H");
                if (!guard && strncmp(name, "K_IMPORT", 8)) {
                    const char *doc = trail[0] ? trail : doc_for(&r, l0);
                    word *w = add(L, name, nl, d, n, doc, (int)strlen(doc), origin);
                    if (w) r.last = w, r.last_line = r.line;
                }
            }
            r.doc[0] = 0;
            continue;
        }
        bol = 0;
        if (!k) st_line = r.line;
        if (c == '"' || c == '\'') { /* literals pass through */
            st[k++] = *r.p++;
            while (*r.p && *r.p != c && *r.p != '\n') {
                if (*r.p == '\\' && r.p[1]) { if (k < (int)sizeof st - 4) st[k++] = *r.p; r.p++; }
                if (k < (int)sizeof st - 4) st[k++] = *r.p;
                r.p++;
            }
            if (*r.p == c) st[k++] = *r.p++;
            continue;
        }
        if (c == ';') {
            word *before = r.last;
            declaration(&r, st, k, st_line);
            if (pend_b && pend_typedef && r.last && r.last != before) { /* typedef struct { ... } NAME; */
                char tn[100];
                snprintf(tn, sizeof tn, "%s", r.last->name);
                members(L, pend_b, pend_e, tn, origin);
            }
            pend_b = NULL;
            k = 0;
            r.p++;
            continue;
        }
        if (c == '{') {
            st[k] = 0;
            if (strstr(st, "extern \"C\"")) { k = 0; r.p++; continue; }
            char *en = strstr(st, "enum");
            if (en && (en == st || en[-1] == ' ') && !ident(en[4])) {
                char before[DOC_MAX]; /* a comment above an enum also describes what follows it */
                snprintf(before, sizeof before, "%s", doc_for(&r, st_line));
                enum_body(&r);
                if (before[0]) snprintf(r.doc, sizeof r.doc, "%s", before), r.doc_end = r.line;
                memcpy(st + k, "{...}", 5), k += 5;
                continue;
            }
            if (strchr(st, '(') && !strstr(st, "=")) { /* a function's definition */
                declaration(&r, st, k, st_line);
                k = 0;
                skip_block(&r);
                continue;
            }
            char tag[100];
            const char *body = r.p;
            int is_struct = !strchr(st, '=') && struct_tag(st, tag, sizeof tag) >= 0;
            skip_block(&r); /* a struct's members, an initializer */
            if (is_struct) { /* its members: under its tag now, under its typedef name at the ';' */
                if (tag[0]) members(L, body + 1, r.p - 1, tag, origin);
                pend_b = body + 1, pend_e = r.p - 1, pend_typedef = !strncmp(st[0] == ' ' ? st + 1 : st, "typedef", 7);
            }
            if (k < (int)sizeof st - 8) memcpy(st + k, "{...}", 5), k += 5;
            continue;
        }
        if (k < (int)sizeof st - 8) st[k++] = c;
        r.p++;
    }
}

static int read_file(const char *path, char **out) {
    k_stat_t st;
    if (k_stat(path, &st) < 0 || st.size > (8 << 20)) return -1;
    int h = k_open(path, K_O_READ);
    if (h < 0) return -1;
    char *b = malloc((size_t)st.size + 1);
    int got = 0, n;
    while (got < st.size && (n = k_read(h, b + got, (int)st.size - got)) > 0) got += n;
    k_close(h);
    b[got] = 0;
    *out = b;
    return got;
}

/* every header of the SDK, once */
static void index_dir(const char *dir, const char *prefix) {
    static char list[16384];
    int n = k_list(dir, list, sizeof list - 1);
    if (n <= 0 || n >= (int)sizeof list) return;
    list[n] = 0;
    for (char *l = list; *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        size_t len = strlen(l);
        if (l[0] == 'f' && len > 4 && !strcmp(l + len - 2, ".h") && strcmp(l + 2, "elf.h") && strcmp(l + 2, "ar.h")) {
            char path[1200], *text;
            snprintf(path, sizeof path, "%s/%s", dir, l + 2);
            if (read_file(path, &text) >= 0) {
                char origin[200];
                snprintf(origin, sizeof origin, "<%s%s>", prefix, l + 2);
                read_c(&g_lib, text, strdup(origin));
                free(text);
            }
        }
        if (!nl) break;
        l = nl + 1;
    }
}

/* documentation for the C library (its headers have none): "name\tdoc" lines */
static void libc_docs(void) {
    char *t;
    if (read_file(SDK_DOC, &t) < 0) return;
    for (char *l = t; *l;) {
        char *nl = strchr(l, '\n'), *tab = strchr(l, '\t');
        if (nl) *nl = 0;
        if (tab && (!nl || tab < nl)) {
            *tab = 0;
            for (int i = 0; i < g_lib.n; i++)
                if (!strcmp(g_lib.w[i].name, l)) set_doc(&g_lib.w[i], tab + 1);
        }
        if (!nl) break;
        l = nl + 1;
    }
    free(t);
}

/* the editor's word list: the library's and the file's, sorted, each name once */
static void send_words(void) {
    int n = g_lib.n + g_file.n;
    word *all = malloc((size_t)(n ? n : 1) * sizeof *all);
    memcpy(all, g_lib.w, (size_t)g_lib.n * sizeof *all);
    memcpy(all + g_lib.n, g_file.w, (size_t)g_file.n * sizeof *all);
    qsort(all, (size_t)n, sizeof *all, by_name);
    size_t cap = 1 << 16, len = 0;
    char *s = malloc(cap);
    for (int i = 0; i < n; i++) {
        if (i && !strcmp(all[i].name, all[i - 1].name)) continue;
        int j = i; /* among words of one name: the one with a declaration */
        for (int q = i; q < n && !strcmp(all[q].name, all[i].name); q++)
            if ((all[q].doc[0] && !all[j].doc[0]) || (all[q].sig[0] && !all[j].sig[0])) j = q;
        const word *w = &all[j];
        size_t need = strlen(w->name) + strlen(w->sig) + strlen(w->doc) + (w->origin ? strlen(w->origin) : 0) + 8;
        if (len + need >= cap) s = realloc(s, cap = cap * 2 + need);
        len += (size_t)sprintf(s + len, "%s\t%s\t%s%s%s\n", w->name, w->sig, w->origin ? w->origin : "",
                               w->origin && w->doc[0] ? " " : "", w->doc);
    }
    s[len] = 0;
    static char *sent; /* only when the list changed */
    if (!sent || strcmp(sent, s)) {
        ui_code(g_win, g_code, UI_CODE_WORDS, s);
        free(sent);
        sent = s;
    } else free(s);
    free(all);
}

/* the file's own names: its declarations, then every other name in it */
static void file_words(const char *text) {
    clear(&g_file);
    read_c(&g_file, text, NULL);
    for (const char *p = text; *p;) {
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (p[0] == '/' && p[1] == '*') { p += 2; while (*p && !(p[0] == '*' && p[1] == '/')) p++; if (*p) p += 2; continue; }
        if (*p == '"' || *p == '\'') { char q = *p++; while (*p && *p != q && *p != '\n') { if (*p == '\\' && p[1]) p++; p++; } if (*p) p++; continue; }
        if (ident(*p) && !(*p >= '0' && *p <= '9')) {
            const char *b = p;
            while (ident(*p)) p++;
            int n = (int)(p - b), dup = 0;
            if (n < 3) continue;
            for (int i = 0; i < g_file.n && !dup; i++) dup = (int)strlen(g_file.w[i].name) == n && !memcmp(g_file.w[i].name, b, (size_t)n);
            if (!dup) add(&g_file, b, n, NULL, 0, NULL, 0, NULL);
            continue;
        }
        p++;
    }
}

static const word *lib_find(const char *name) {
    for (int i = 0; i < g_lib.n; i++)
        if (!strcmp(g_lib.w[i].name, name)) return &g_lib.w[i];
    return NULL;
}

void assist_init(int win, int code_id, const char *home) {
    g_win = win, g_code = code_id;
    snprintf(g_home, sizeof g_home, "%s", home);
    if (k_datadir(g_dir, sizeof g_dir) < 0) strcpy(g_dir, ".");
    snprintf(g_marks_path, sizeof g_marks_path, "%s/check.txt", g_dir);
    char sys[300];
    index_dir(SDK_INC, "");
    snprintf(sys, sizeof sys, "%s/sys", SDK_INC);
    index_dir(sys, "sys/");
    libc_docs();
    qsort(g_lib.w, (size_t)g_lib.n, sizeof *g_lib.w, by_name);
    send_words();
}

void assist_changed(void) {
    g_dirty = 1;
    g_changed = k_now_ms() - 1000;
    g_nerr = 0;
}

/* wcc's report: "FILE(LINE): [warning: ]MESSAGE", the source line, the caret line "   ^~~~" */
static void read_check(void) {
    char *t;
    g_nerr = 0;
    size_t cap = 4096, len = 0;
    char *marks = malloc(cap);
    marks[0] = 0;
    if (read_file(g_marks_path, &t) >= 0) {
        size_t cl = strlen(g_check_c);
        char *l = t;
        while (*l) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            if (!strncmp(l, g_check_c, cl) && l[cl] == ':' && l[cl + 1] >= '0' && l[cl + 1] <= '9') {
                /* GCC: FILE:LINE:COL: error|warning: MESSAGE (no caret lines: -fno-diagnostics-show-caret) */
                char *p = l + cl + 1;
                int line = atoi(p), col = 1, warn = 0;
                p = strchr(p, ':');
                if (p && p[1] >= '0' && p[1] <= '9') col = atoi(p + 1), p = strchr(p + 1, ':');
                char *msg = p ? p + 1 : l;
                while (*msg == ' ') msg++;
                if (!strncmp(msg, "warning: ", 9)) warn = 1, msg += 9;
                else if (!strncmp(msg, "error: ", 7)) msg += 7;
                else if (!strncmp(msg, "fatal error: ", 13)) msg += 13;
                else { l = nl ? nl + 1 : l + strlen(l); continue; } /* note: ... */
                char m[600];
                int ml = snprintf(m, sizeof m, "%d %d %d %d %s\n", line, col, 1, warn, msg);
                if (ml > 0 && ml < (int)sizeof m) {
                    if (len + (size_t)ml + 1 > cap) marks = realloc(marks, cap = cap * 2 + (size_t)ml);
                    memcpy(marks + len, m, (size_t)ml + 1);
                    len += (size_t)ml;
                }
                if (g_nerr < 64) {
                    g_err[g_nerr].line = line;
                    snprintf(g_err[g_nerr].msg, sizeof g_err[g_nerr].msg, "%s%s", warn ? "Warning: " : "", msg);
                    g_nerr++;
                }
                l = nl ? nl + 1 : l + strlen(l);
                continue;
            }
            if (!strncmp(l, g_check_c, cl) && l[cl] == '(') {
                int line = atoi(l + cl + 1), col = 1, n = 9999, warn = 0;
                char *msg = strstr(l + cl, "): ");
                msg = msg ? msg + 3 : l;
                if (!strncmp(msg, "warning: ", 9)) warn = 1, msg += 9;
                char *src = nl ? nl + 1 : NULL, *src_nl = src ? strchr(src, '\n') : NULL;
                char *car = src_nl ? src_nl + 1 : NULL;
                if (car) {
                    char *car_nl = strchr(car, '\n');
                    size_t cn = car_nl ? (size_t)(car_nl - car) : strlen(car);
                    char *hat = memchr(car, '^', cn);
                    int only_space = 1;
                    for (char *q = car; q < (hat ? hat : car); q++) if (*q != ' ' && *q != '\t') only_space = 0;
                    if (hat && only_space) {
                        col = (int)(hat - car) + 1, n = 1;
                        while (hat + n < car + cn && hat[n] == '~') n++;
                        nl = car_nl; /* the two lines are read */
                    }
                }
                if (strstr(msg, "' expected") && g_text) { /* `;' expected: at the end of the line before, where it is missing */
                    const char *p = g_text, *prev_end = NULL;
                    int ln = 1, prev = 0;
                    while (*p && ln < line) {
                        const char *e = strchr(p, '\n');
                        if (!e) break;
                        const char *q = p;
                        while (q < e && (*q == ' ' || *q == '\t')) q++;
                        if (q < e) prev = ln, prev_end = e;
                        p = e + 1, ln++;
                    }
                    const char *q = p;
                    while (*q == ' ' || *q == '\t') q++;
                    if (prev && (int)(q - p) + 1 >= col) { /* the token is the first on its line */
                        const char *ls = prev_end;
                        while (ls > g_text && ls[-1] != '\n') ls--;
                        line = prev, col = (int)(prev_end - ls) + 1, n = 1;
                    }
                }
                char extra[200] = "";
                const char *u = strstr(msg, "' undeclared"); /* a library name: say which header has it */
                if (msg[0] == '`' && u) {
                    char nm[80];
                    snprintf(nm, sizeof nm, "%.*s", (int)(u - msg - 1), msg + 1);
                    const word *w = lib_find(nm);
                    if (w && w->origin) snprintf(extra, sizeof extra, " (it is in %s: add #include %s)", w->origin, w->origin);
                }
                char m[600];
                int ml = snprintf(m, sizeof m, "%d %d %d %d %s%s\n", line, col, n, warn, msg, extra);
                if (len + (size_t)ml + 1 > cap) marks = realloc(marks, cap = cap * 2 + (size_t)ml);
                memcpy(marks + len, m, (size_t)ml + 1);
                len += (size_t)ml;
                if (g_nerr < 64) {
                    g_err[g_nerr].line = line;
                    snprintf(g_err[g_nerr].msg, sizeof g_err[g_nerr].msg, "%s%s%s", warn ? "Warning: " : "", msg, extra);
                    g_nerr++;
                }
            }
            else if (!strncmp(l, "Cannot open file: ", 18) && g_text) { /* a header that is not there: its #include */
                const char *f = l + 18, *p = g_text;
                int line = 1;
                for (; *p; line++) {
                    const char *e = strchr(p, '\n');
                    size_t ln = e ? (size_t)(e - p) : strlen(p);
                    char row[400];
                    snprintf(row, sizeof row, "%.*s", (int)(ln < 399 ? ln : 399), p);
                    char *hit = strstr(row, "#include") ? strstr(row, f[0] == '<' || f[0] == '"' ? f + 1 : f) : NULL;
                    if (hit) {
                        char m[300];
                        int ml = snprintf(m, sizeof m, "%d 1 %d 0 header not found: %s\n", line, (int)ln, f);
                        if (len + (size_t)ml + 1 > cap) marks = realloc(marks, cap = cap * 2 + (size_t)ml);
                        memcpy(marks + len, m, (size_t)ml + 1);
                        len += (size_t)ml;
                        if (g_nerr < 64) g_err[g_nerr].line = line, snprintf(g_err[g_nerr++].msg, sizeof g_err[0].msg, "header not found: %s", f);
                        break;
                    }
                    if (!e) break;
                    p = e + 1;
                }
            }
            if (!nl) break;
            l = nl + 1;
        }
        free(t);
    }
    ui_code(g_win, g_code, UI_CODE_MARKS, marks);
    free(marks);
}

static void start_check(const char *path, const char *project) {
    int n = ui_get_text(g_win, g_code, NULL, 0);
    if (n < 0) return;
    free(g_text);
    g_text = malloc((size_t)n + 1);
    ui_get_text(g_win, g_code, g_text, n + 1);
    file_words(g_text);
    send_words();
    /* the copy keeps the file's name: its folder comes in with -I for "quoted" headers */
    const char *base = path && path[0] ? strrchr(path, '/') : NULL;
    /* not in the IDE's own folder: only the IDE may read that, and wcc reads the copy */
    char cache[1000];
    snprintf(cache, sizeof cache - 20, "%s", g_home);
    size_t cl = strlen(cache);
    snprintf(cache + cl, sizeof cache - cl, "/.cache");
    k_mkdir(cache);
    snprintf(cache + cl, sizeof cache - cl, "/.cache/ide");
    k_mkdir(cache);
    snprintf(g_check_c, sizeof g_check_c, "%s/%s", cache, base ? base + 1 : "untitled.c");
    int h = k_open(g_check_c, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (h < 0) return;
    k_write(h, g_text, n);
    k_close(h);
    static char inc[1100];
    if (base) snprintf(inc, sizeof inc, "-I%.*s", (int)(base - path), path);
    else snprintf(inc, sizeof inc, "-I%s", project && project[0] ? project : ".");
    /* GCC's own errors when kestrel-cc is installed (KST-173), else xcc's */
    int hk = k_open("/system/programs/cc1.kxe", K_O_READ);
    if (hk >= 0) k_close(hk);
    const char *argv[] = { hk >= 0 ? "cc" : "wcc", "-fsyntax-only", inc, g_check_c };
    int out = k_open(g_marks_path, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (out < 0) return;
    int io[3] = { -1, out, out };
    g_check = k_spawn(argv, 4, io);
    k_close(out);
}

void assist_tick(const char *path, const char *project, int is_c) {
    if (g_check >= 0) {
        int code = k_poll(g_check);
        if (code == -11) return; /* still checking */
        g_check = -1;
        read_check();
    }
    if (!is_c) return;
    int st = ui_text_state(g_win, g_code, -1);
    if (st < 0) return;
    int gen = UI_TS_GEN(st);
    int64_t now = k_now_ms();
    if (gen != g_gen) { g_gen = gen; g_changed = now; g_dirty = 1; }
    if (g_dirty && now - g_changed >= 450) {
        g_dirty = 0;
        start_check(path, project);
    }
}

void assist_quit(void) {
    if (g_check >= 0) k_kill(g_check);
}

/* for the status bar: the error on the caret's line, else how many there are */
const char *assist_status(int line) {
    static char s[260];
    for (int i = 0; i < g_nerr; i++)
        if (g_err[i].line == line) { snprintf(s, sizeof s, "%s", g_err[i].msg); return s; }
    if (!g_nerr) return "";
    snprintf(s, sizeof s, "%d problem%s - first on line %d", g_nerr, g_nerr > 1 ? "s" : "", g_err[0].line);
    return s;
}

/* ---- the Library Reference ---- */
enum { R_SEARCH = 900, R_LIST, R_TEXT, R_INSERT, R_CLOSE, R_LABEL };
static int g_ref = -1, g_rw = 760, g_rh = 520;
static int *g_shown, g_nshown;
static char g_query[100];

static void ref_fill(void) {
    if (!g_shown) g_shown = malloc((size_t)(g_lib.n ? g_lib.n : 1) * sizeof *g_shown);
    g_nshown = 0;
    size_t cap = 1 << 16, len = 0;
    char *s = malloc(cap);
    s[0] = 0;
    for (int i = 0; i < g_lib.n; i++) {
        const word *w = &g_lib.w[i];
        if (i && !strcmp(w->name, g_lib.w[i - 1].name)) continue;
        if (!g_query[0] && strchr(w->name, '.')) continue; /* struct members (ui_event2.x): when searched for */
        if (g_query[0]) { /* the name, the header or the documentation has every word typed */
            char q[100], *save = q, *tok;
            snprintf(q, sizeof q, "%s", g_query);
            int ok = 1;
            while (ok && (tok = save)) {
                while (*tok == ' ') tok++;
                if (!*tok) break;
                char *sp = strchr(tok, ' ');
                if (sp) *sp = 0;
                save = sp ? sp + 1 : NULL;
                int hit = 0;
                size_t tl = strlen(tok);
                const char *fields[] = { w->name, w->origin ? w->origin : "", w->doc };
                for (int f = 0; f < 3 && !hit; f++)
                    for (const char *p = fields[f]; *p && !hit; p++) hit = !strncasecmp(p, tok, tl);
                ok = hit;
            }
            if (!ok) continue;
        }
        g_shown[g_nshown++] = i;
    }
    qsort(g_shown, (size_t)g_nshown, sizeof *g_shown, by_header);
    for (int k = 0; k < g_nshown; k++) {
        const word *w = &g_lib.w[g_shown[k]];
        size_t need = strlen(w->name) + 40;
        if (len + need >= cap) s = realloc(s, cap *= 2);
        len += (size_t)sprintf(s + len, "%s\t%s\n", w->name, w->origin ? w->origin : "");
    }
    char head[] = "Name:240\tHeader\n";
    char *t = malloc(len + sizeof head);
    memcpy(t, head, sizeof head - 1);
    memcpy(t + sizeof head - 1, s, len + 1);
    ui_set_text(g_ref, R_LIST, t);
    free(t);
    free(s);
    char lab[80];
    snprintf(lab, sizeof lab, "%d names", g_nshown);
    ui_set_text(g_ref, R_LABEL, lab);
}

static void ref_show(int k) {
    if (k < 0 || k >= g_nshown) { ui_set_text(g_ref, R_TEXT, ""); return; }
    const word *w = &g_lib.w[g_shown[k]];
    char *t = malloc(strlen(w->sig) + strlen(w->doc) + 400);
    sprintf(t, "%s\n\n%s\n\n#include %s", w->sig[0] ? w->sig : w->name, w->doc[0] ? w->doc : "(no description)",
            w->origin ? w->origin : "");
    ui_set_text(g_ref, R_TEXT, t);
    free(t);
}

static void ref_layout(void) {
    int lw = 330, bh = 24;
    ui_place(g_ref, R_SEARCH, 8, 8, lw, 22);
    ui_place(g_ref, R_LIST, 8, 36, lw, g_rh - 36 - 8);
    ui_place(g_ref, R_TEXT, lw + 16, 8, g_rw - lw - 24, g_rh - 8 - bh - 16);
    ui_place(g_ref, R_LABEL, lw + 16, g_rh - bh - 6, 200, 18);
    ui_place(g_ref, R_INSERT, g_rw - 2 * 90 - 8, g_rh - bh - 8, 84, bh);
    ui_place(g_ref, R_CLOSE, g_rw - 90, g_rh - bh - 8, 82, bh);
}

void assist_reference(const char *word_at_caret) {
    if (g_ref < 0) {
        g_ref = ui_window("Library Reference - Kestrel IDE", g_rw, g_rh, UI_CLIENT_SIZE);
        ui_field(g_ref, R_SEARCH, 0, 0, 10, 22, "");
        ui_control(g_ref, UI_TABLE, 0, 0, 10, 10, "Name\tHeader\n", R_LIST);
        ui_control(g_ref, UI_TEXT, 0, 0, 10, 10, "", R_TEXT);
        ui_readonly(g_ref, R_TEXT, 1);
        ui_label(g_ref, R_LABEL, 0, 0, 10, 18, "");
        ui_button(g_ref, R_INSERT, 0, 0, 10, 24, "&Insert");
        ui_button(g_ref, R_CLOSE, 0, 0, 10, 24, "Close");
        ref_layout();
    }
    snprintf(g_query, sizeof g_query, "%s", word_at_caret ? word_at_caret : "");
    ui_set_text(g_ref, R_SEARCH, g_query);
    ref_fill();
    int sel = -1;
    for (int k = 0; k < g_nshown && word_at_caret && word_at_caret[0]; k++)
        if (!strcmp(g_lib.w[g_shown[k]].name, word_at_caret)) { sel = k; break; }
    if (sel < 0 && g_nshown) sel = 0;
    ui_set_value(g_ref, R_LIST, sel);
    ref_show(sel);
    ui_focus(g_ref, R_SEARCH);
}

/* a call with the parameters' names: ui_window(title, w, h, flags) */
static void insert_call(const word *w) {
    char out[400];
    const char *open = strchr(w->sig, '(');
    int funclike = open && !strncmp(open - strlen(w->name), w->name, strlen(w->name));
    if (!funclike) { ui_code(g_win, g_code, UI_CODE_INSERT, w->name); return; }
    int k = snprintf(out, sizeof out, "%s(", w->name);
    const char *p = open + 1;
    int first = 1;
    while (*p && *p != ')' && k < (int)sizeof out - 60) {
        const char *e = p;
        int depth = 0;
        while (*e && !((*e == ',' || *e == ')') && !depth)) { if (*e == '(') depth++; if (*e == ')') depth--; e++; }
        int nl;
        const char *nm = last_ident(p, (int)(e - p), &nl); /* "const char *title" -> title */
        int is_void = nl == 4 && !memcmp(nm, "void", 4) && e - p < 6;
        if (!strncmp(p, "...", 3) || (e - p > 2 && !memcmp(e - 3, "...", 3))) nm = "...", nl = 3;
        if (!is_void && nl) k += snprintf(out + k, sizeof out - (size_t)k, "%s%.*s", first ? "" : ", ", nl, nm), first = 0;
        p = *e == ',' ? e + 1 : e;
        while (*p == ' ') p++;
    }
    snprintf(out + k, sizeof out - (size_t)k, ")");
    ui_code(g_win, g_code, UI_CODE_INSERT, out);
}

int assist_event(const ui_event2 *ev) {
    if (g_ref < 0) return 0;
    if (ev && ev->win != g_ref) return 0;
    if (!ev) { /* polled: the search follows typing */
        char q[100];
        if (ui_get_text(g_ref, R_SEARCH, q, sizeof q) >= 0 && strcmp(q, g_query)) {
            snprintf(g_query, sizeof g_query, "%s", q);
            ref_fill();
            ui_set_value(g_ref, R_LIST, g_nshown ? 0 : -1);
            ref_show(g_nshown ? 0 : -1);
        }
        return 0;
    }
    if (ev->type == UI_EV_CLOSE || ui_clicked(ev, R_CLOSE)) {
        ui_close(g_ref);
        g_ref = -1;
        return 1;
    }
    if (ev->type == UI_EV_RESIZE) {
        if (ev->x > 300 && ev->y > 200) g_rw = ev->x, g_rh = ev->y, ref_layout();
        return 1;
    }
    if (ev->type == UI_EV_COMMAND && ev->id == R_LIST) {
        ref_show(ev->x);
        if (ev->y != 1) return 1; /* double click: insert */
    }
    if ((ev->type == UI_EV_COMMAND && (ev->id == R_INSERT || ev->id == R_LIST)) ||
        (ev->type == UI_EV_COMMAND && ev->id == R_SEARCH && g_nshown)) {
        int k = ui_get_value(g_ref, R_LIST);
        if (k < 0 && g_nshown) k = 0;
        if (k >= 0 && k < g_nshown) {
            insert_call(&g_lib.w[g_shown[k]]);
            ui_focus(g_win, g_code);
        }
    }
    return 1;
}
