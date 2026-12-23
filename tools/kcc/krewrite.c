/* kestrel-cc rewriter in C (KST-173): tools/kcc/krewrite.py, line for line,
 * so kestrel-cc runs inside Kestrel (no Python there). Same input, same
 * output, byte for byte (tools/kcc/krewrite-check.sh compares them); the
 * Python file stays the description of what it does.
 *
 *   krewrite IN.s OUT.s        (-g or KCC_GNU set: output for GNU as)
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small tools ---- */
static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("krewrite: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

static char *fmt(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(NULL, 0, f, ap);
    va_end(ap);
    char *s = malloc((size_t)n + 1);
    if (!s) die("out of memory");
    va_start(ap, f);
    vsnprintf(s, (size_t)n + 1, f, ap);
    va_end(ap);
    return s;
}

static char *dupn(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) die("out of memory");
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}
static char *dup(const char *s) { return dupn(s, strlen(s)); }

static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }
static int ends(const char *s, const char *p) {
    size_t a = strlen(s), b = strlen(p);
    return a >= b && !strcmp(s + a - b, p);
}
static int isws(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
static int isw(int c) { return isalnum(c) || c == '_'; }           /* \w */
static int islab(int c) { return isw(c) || c == '.' || c == '$'; } /* [\w.$] */

/* python's str.strip() */
static char *strip(const char *s) {
    while (isws((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isws((unsigned char)s[n - 1])) n--;
    return dupn(s, n);
}

/* growable list of strings */
typedef struct { char **v; int n, cap; } list;
static void push(list *l, char *s) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
        if (!l->v) die("out of memory");
    }
    l->v[l->n++] = s;
}

/* string -> int map (open addressing) */
typedef struct { char **k; int *v; int cap, n; } map;
static unsigned hash(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
static int *map_slot(map *m, const char *k, int add) {
    if (add && (m->n + 1) * 2 > m->cap) {
        map o = *m;
        m->cap = o.cap ? o.cap * 2 : 64;
        m->k = calloc((size_t)m->cap, sizeof *m->k);
        m->v = calloc((size_t)m->cap, sizeof *m->v);
        m->n = 0;
        for (int i = 0; i < o.cap; i++)
            if (o.k[i]) *map_slot(m, o.k[i], 1) = o.v[i];
        free(o.k), free(o.v);
    }
    if (!m->cap) return NULL;
    for (unsigned i = hash(k) & (unsigned)(m->cap - 1);; i = (i + 1) & (unsigned)(m->cap - 1)) {
        if (!m->k[i]) {
            if (!add) return NULL;
            m->k[i] = dup(k);
            m->n++;
            return &m->v[i];
        }
        if (!strcmp(m->k[i], k)) return &m->v[i];
    }
}
static int has(map *m, const char *k) { return map_slot(m, k, 0) != NULL; }
static void put(map *m, const char *k, int v) { *map_slot(m, k, 1) = v; }
static int get(map *m, const char *k, int def) {
    int *p = map_slot(m, k, 0);
    return p ? *p : def;
}

/* ---- registers ---- */
static const char *R64K[] = { "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp",
                              "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
static const char *R64V[] = { "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp",
                              "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d" };
static const char *r64(const char *r) { /* R64.get */
    for (int i = 0; i < 16; i++) if (!strcmp(R64K[i], r)) return R64V[i];
    return NULL;
}
static const char *r32to64(const char *r) {
    for (int i = 0; i < 16; i++) if (!strcmp(R64V[i], r)) return R64K[i];
    return NULL;
}

/* ---- patterns ---- */
/* ^([\w.$]+):$  (len of the name, or 0) */
static size_t label_line(const char *s) {
    size_t i = 0;
    while (islab((unsigned char)s[i])) i++;
    return i && s[i] == ':' && !s[i + 1] ? i : 0;
}
/* ^([\w.$]+):   (prefix) */
static size_t label_prefix(const char *s) {
    size_t i = 0;
    while (islab((unsigned char)s[i])) i++;
    return i && s[i] == ':' ? i : 0;
}
/* BRANCH ^(j[a-z]+)\s+([\w.$]+)$ ; mn and target out */
static int branch(const char *s, char **mn, char **tgt) {
    if (s[0] != 'j') return 0;
    size_t i = 1;
    while (s[i] >= 'a' && s[i] <= 'z') i++;
    if (i < 2 || !isws((unsigned char)s[i])) return 0;
    size_t j = i;
    while (isws((unsigned char)s[j])) j++;
    size_t k = j;
    while (islab((unsigned char)s[k])) k++;
    if (k == j || s[k]) return 0;
    if (mn) *mn = dupn(s, i);
    if (tgt) *tgt = dupn(s + j, k - j);
    return 1;
}
/* ^j\w*\s+([\w.$]+)$ */
static char *jump_any(const char *s) {
    if (s[0] != 'j') return NULL;
    size_t i = 1;
    while (isw((unsigned char)s[i])) i++;
    if (!isws((unsigned char)s[i])) return NULL;
    while (isws((unsigned char)s[i])) i++;
    size_t k = i;
    while (islab((unsigned char)s[k])) k++;
    if (k == i || s[k]) return NULL;
    return dupn(s + i, k - i);
}

/* python's s.split(): words */
static list split_ws(const char *s) {
    list l = { 0 };
    while (*s) {
        while (isws((unsigned char)*s)) s++;
        if (!*s) break;
        const char *b = s;
        while (*s && !isws((unsigned char)*s)) s++;
        push(&l, dupn(b, (size_t)(s - b)));
    }
    return l;
}
/* s.split(None, 1): first word and the rest (leading space removed) */
static void split1(const char *s, char **a, char **b) {
    while (isws((unsigned char)*s)) s++;
    const char *e = s;
    while (*e && !isws((unsigned char)*e)) e++;
    *a = dupn(s, (size_t)(e - s));
    while (isws((unsigned char)*e)) e++;
    *b = dup(e);
}

static const char *mnemonic(const char *s) {
    list p = split_ws(s);
    static const char *pre[] = { "lock", "rep", "repz", "repe", "repnz", "repne", "notrack" };
    if (p.n > 1)
        for (int i = 0; i < 7; i++) if (!strcmp(p.v[0], pre[i])) return p.v[1];
    return p.n ? p.v[0] : "";
}

static int in_list(const char *s, const char *const *v) {
    for (; *v; v++) if (!strcmp(s, *v)) return 1;
    return 0;
}
/* name followed by an optional one of `suf` and the end */
static int word_suf(const char *mn, const char *const *names, const char *suf) {
    for (; *names; names++) {
        size_t n = strlen(*names);
        if (strncmp(mn, *names, n)) continue;
        if (!mn[n] || (strchr(suf, mn[n]) && !mn[n + 1])) return 1;
    }
    return 0;
}
static int lower_rest(const char *s) { /* [a-z]+ to the end */
    if (!*s) return 0;
    for (; *s; s++) if (*s < 'a' || *s > 'z') return 0;
    return 1;
}

static int flag_read(const char *mn) {
    if (mn[0] == 'j' && !(mn[1] == 'm' && mn[2] == 'p') && lower_rest(mn + 1)) return 1;
    if (starts(mn, "set") && lower_rest(mn + 3)) return 1;
    if (starts(mn, "cmov") && lower_rest(mn + 4)) return 1;
    static const char *bwlq[] = { "adc", "sbb", "rcl", "rcr", NULL };
    if (word_suf(mn, bwlq, "bwlq")) return 1;
    static const char *pf[] = { "pushf", NULL };
    if (word_suf(mn, pf, "qw")) return 1;
    static const char *one[] = { "lahf", "cmc", "salc", NULL };
    return in_list(mn, one);
}
static int flag_write(const char *mn) {
    static const char *w[] = { "add", "sub", "cmp", "test", "and", "or", "xor", "neg", "imul", "mul", "div", "idiv",
                               "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "bt", "bts", "btr", "btc", "xadd", "cmpxchg",
                               "sahf", "popf", NULL };
    if (word_suf(mn, w, "bwlq")) return 1;
    static const char *e[] = { "comiss", "comisd", "ucomiss", "ucomisd", "ptest", "call", "callq", NULL };
    return in_list(mn, e);
}
/* 'r', 'w' or 0 (krewrite.py _flags_of) */
static int flags_of(const char *s) {
    const char *mn = mnemonic(s);
    if (flag_read(mn)) return 'r';
    static const char *sh[] = { "sal", "shl", "sar", "shr", "rol", "ror", NULL };
    if (word_suf(mn, sh, "bwlq")) {
        /* ^\S+\s+\$(\d+) */
        const char *p = s;
        while (*p && !isws((unsigned char)*p)) p++;
        if (p == s || !isws((unsigned char)*p)) return 0;
        while (isws((unsigned char)*p)) p++;
        if (*p != '$' || !isdigit((unsigned char)p[1])) return 0;
        return (atol(p + 1) & 63) ? 'w' : 0;
    }
    return flag_write(mn) ? 'w' : 0;
}

static int is_transfer(const char *mn) {
    static const char *t[] = { "jmp", "jmpq", "ret", "retq", "ud2", NULL };
    return in_list(mn, t);
}

/* ---- labels where the flags are live (krewrite.py fix_flag_labels) ---- */
typedef struct { int known, live; list prefix; int end; } liveinfo;

static list *g_lines;
static map g_pos;
static map g_live_idx;
static liveinfo *g_live;
static int g_nlive, g_caplive;

static liveinfo *compute_prefix(const char *lab) {
    liveinfo li = { 1, 0, { 0 }, -1 };
    int reader = 0, i = get(&g_pos, lab, -1) + 1;
    while (i < g_lines->n) {
        char *s = strip(g_lines->v[i]);
        if (!*s || s[0] == '#' || s[0] == '.') {
            if (starts(s, ".size")) break;
            i++;
            continue;
        }
        if (label_line(s)) { i++; continue; }
        int f = flags_of(s);
        if (f == 'w') { li.end = i; break; }
        push(&li.prefix, s);
        reader |= f == 'r';
        if (is_transfer(mnemonic(s))) break;
        i++;
    }
    if (reader) {
        if (!is_transfer(mnemonic(li.prefix.v[li.prefix.n - 1])) && li.end < 0)
            die("flags live at %s up to the end of the function", lab);
        li.live = 1;
    }
    if (g_nlive == g_caplive) {
        g_caplive = g_caplive ? g_caplive * 2 : 64;
        g_live = realloc(g_live, sizeof *g_live * (size_t)g_caplive);
    }
    g_live[g_nlive] = li;
    put(&g_live_idx, lab, g_nlive);
    return &g_live[g_nlive++];
}
static liveinfo *live_at(const char *lab) {
    int i = get(&g_live_idx, lab, -1);
    if (i >= 0) return g_live[i].live ? &g_live[i] : NULL;
    if (!has(&g_pos, lab)) return NULL;
    liveinfo *li = compute_prefix(lab);
    return li->live ? li : NULL;
}

static int g_newlab;
static char *new_label(char kind) { return fmt(".Lk%c%d", kind, ++g_newlab); }

/* python str.replace(old, new) */
static char *replace_all(const char *s, const char *old, const char *new) {
    size_t ol = strlen(old), nl = strlen(new), n = 0;
    if (!ol) return dup(s);
    for (const char *p = s; (p = strstr(p, old)); p += ol) n++;
    char *r = malloc(strlen(s) + n * (nl > ol ? nl - ol : 0) + 1), *o = r;
    for (const char *p = s, *q; ; p = q + ol) {
        q = strstr(p, old);
        if (!q) { strcpy(o, p); break; }
        memcpy(o, p, (size_t)(q - p)), o += q - p;
        memcpy(o, new, nl), o += nl;
    }
    return r;
}

typedef struct { char *lab; list chain; char *name; } todo_item;

static int chain_has(list *c, const char *s) {
    for (int i = 0; i < c->n; i++) if (!strcmp(c->v[i], s)) return 1;
    return 0;
}

static list fix_flag_labels(list in) {
    list lines = { 0 };
    for (int i = 0; i < in.n; i++) push(&lines, in.v[i]);
    g_lines = &lines;
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]);
        size_t n = label_line(s);
        if (n) { s[n] = 0; put(&g_pos, s, i); }
    }
    int N = lines.n + 1;
    list *inserts = calloc((size_t)N, sizeof *inserts);
    list *stubs_at = calloc((size_t)N, sizeof *stubs_at);
    char **hang = calloc((size_t)N, sizeof *hang);
    int *has_e = calloc((size_t)N, sizeof *has_e);
    map after = { 0 }, roots = { 0 };
    list after_names = { 0 }, root_names = { 0 };
    long total = 0;
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]), *bmn, *lab;
        if (!branch(s, &bmn, &lab) || !has(&g_pos, lab) || get(&g_pos, lab, 0) > i) continue;
        if (!live_at(lab)) continue;
        int e = get(&g_pos, lab, 0);
        while (e < lines.n) {
            char *t = strip(lines.v[e]);
            if (starts(t, ".size")) break;
            e++;
        }
        if (!has(&roots, lab)) {
            put(&roots, lab, root_names.n);
            push(&root_names, new_label('f'));
            has_e[e] = 1;
            /* build */
            todo_item *todo = NULL;
            int nt = 0, ct = 0, head = 0;
            todo_item first = { lab, { 0 }, root_names.v[get(&roots, lab, 0)] };
            push(&first.chain, lab);
            todo = realloc(todo, sizeof *todo * (size_t)(ct = 16));
            todo[nt++] = first;
            while (head < nt) {
                todo_item it = todo[head++];
                if (++total > 20000) die("too many flag stubs");
                liveinfo *li = live_at(it.lab);
                list *out = &stubs_at[e];
                push(out, fmt("%s:", it.name));
                for (int k = 0; k < li->prefix.n; k++) {
                    char *p = li->prefix.v[k], *pm, *t;
                    if (branch(p, &pm, &t) && has(&g_pos, t) && live_at(t)) {
                        char *target;
                        if (chain_has(&it.chain, t)) {
                            if (!hang[e]) hang[e] = new_label('l');
                            target = hang[e];
                        } else {
                            target = new_label('f');
                            todo_item nx = { t, { 0 }, target };
                            for (int c = 0; c < it.chain.n; c++) push(&nx.chain, it.chain.v[c]);
                            push(&nx.chain, t);
                            if (nt == ct) todo = realloc(todo, sizeof *todo * (size_t)(ct *= 2));
                            todo[nt++] = nx;
                        }
                        p = fmt("%s %s", pm, target);
                    }
                    push(out, fmt("\t%s", p));
                    li = live_at(it.lab); /* the table may have moved */
                }
                if (li->end >= 0) {
                    if (!has(&after, it.lab)) {
                        put(&after, it.lab, after_names.n);
                        push(&after_names, new_label('g'));
                        push(&inserts[li->end], fmt("%s:", after_names.v[get(&after, it.lab, 0)]));
                    }
                    push(out, fmt("\tjmp %s", after_names.v[get(&after, it.lab, 0)]));
                }
            }
            free(todo);
        }
        lines.v[i] = replace_all(lines.v[i], s, fmt("%s %s", bmn, root_names.v[get(&roots, lab, 0)]));
    }
    for (int e = 0; e < N; e++) {
        if (!has_e[e]) continue;
        if (hang[e]) push(&stubs_at[e], fmt("%s:", hang[e])), push(&stubs_at[e], fmt("\tjmp %s", hang[e]));
        for (int k = 0; k < stubs_at[e].n; k++) push(&inserts[e], stubs_at[e].v[k]);
    }
    list res = { 0 };
    for (int i = 0; i <= lines.n; i++) {
        for (int k = 0; k < inserts[i].n; k++) push(&res, inserts[i].v[k]);
        if (i < lines.n) push(&res, lines.v[i]);
    }
    return res;
}

/* ---- runtime imports ---- */
static char *import_slot(const char *sym) {
    if (starts(sym, "__kimp_")) return fmt("__kslot_%s", sym + 7);
    const char *p = "__imported_wasi_snapshot_preview1_";
    if (starts(sym, p)) return fmt("__kslot_wasi_snapshot_preview1__%s", sym + strlen(p));
    if (!strcmp(sym, "__imported_wasi_thread_spawn")) return dup("__kslot_wasi__thread_spawn");
    return NULL;
}

static list split_ops(const char *s) {
    list ops = { 0 };
    int depth = 0;
    size_t cap = strlen(s) + 1, n = 0;
    char *cur = malloc(cap);
    for (; *s; s++) {
        if (*s == ',' && depth == 0) {
            cur[n] = 0;
            push(&ops, strip(cur));
            n = 0;
            continue;
        }
        depth += *s == '(';
        depth -= *s == ')';
        cur[n++] = *s;
    }
    cur[n] = 0;
    char *t = strip(cur);
    if (*t) push(&ops, t);
    return ops;
}

static char *join_ops(list *ops) {
    size_t n = 1;
    for (int i = 0; i < ops->n; i++) n += strlen(ops->v[i]) + 2;
    char *r = malloc(n);
    r[0] = 0;
    for (int i = 0; i < ops->n; i++) {
        if (i) strcat(r, ", ");
        strcat(r, ops->v[i]);
    }
    return r;
}

/* MEM: (?:(%\w+):)?([^,()\s]*)\((%\w+)?(?:,(%\w+)(?:,(\d))?)?\)  fullmatch */
typedef struct { char *seg, *disp, *base, *index, *scale; } memop;

static int mem_tail(const char *p, memop *m) { /* from '(' to the end */
    if (*p != '(') return 0;
    p++;
    if (*p == '%') {
        const char *b = p++;
        while (isw((unsigned char)*p)) p++;
        if (p == b + 1) return 0;
        m->base = dupn(b, (size_t)(p - b));
    }
    if (*p == ',') {
        const char *q = p + 1;
        if (*q == '%') {
            const char *b = q++;
            while (isw((unsigned char)*q)) q++;
            if (q > b + 1) {
                m->index = dupn(b, (size_t)(q - b));
                p = q;
                if (*p == ',' && isdigit((unsigned char)p[1])) {
                    m->scale = dupn(p + 1, 1);
                    p += 2;
                }
            }
        }
    }
    return p[0] == ')' && !p[1];
}
static int mem_disp(const char *p, memop *m) {
    const char *b = p;
    while (*p && *p != ',' && *p != '(' && *p != ')' && !isws((unsigned char)*p)) p++;
    /* the disp is greedy but must leave the '(' ... ')' */
    m->disp = dupn(b, (size_t)(p - b));
    return mem_tail(p, m);
}
static int mem_match(const char *s, memop *m) {
    memset(m, 0, sizeof *m);
    if (s[0] == '%') {
        const char *p = s + 1;
        while (isw((unsigned char)*p)) p++;
        if (p > s + 1 && *p == ':') {
            memop t = { 0 };
            if (mem_disp(p + 1, &t)) {
                *m = t;
                m->seg = dupn(s, (size_t)(p - s));
                return 1;
            }
        }
    }
    memset(m, 0, sizeof *m);
    return mem_disp(s, m);
}

/* ---- the rewriter ---- */
static list g_out;
static int *g_stubs, g_nstubs, g_capstubs;
static int g_n;
static map g_weak, g_backward;
static int g_gnu;

static int new_n(void) { return ++g_n; }
static void out(char *l) { push(&g_out, l); }
static void emit1(const char *l) { push(&g_out, ends(l, ":") ? dup(l) : fmt("\t%s", l)); }
static void locked(list *l, int end) {
    out(dup(end ? "\t.bundle_lock align_to_end" : "\t.bundle_lock"));
    for (int i = 0; i < l->n; i++) emit1(l->v[i]);
    out(dup("\t.bundle_unlock"));
}
static void add_stub(int n) {
    if (g_nstubs == g_capstubs) {
        g_capstubs = g_capstubs ? g_capstubs * 2 : 16;
        g_stubs = realloc(g_stubs, sizeof *g_stubs * (size_t)g_capstubs);
    }
    g_stubs[g_nstubs++] = n;
}
static int fuel(list *prefix, list *body, int end) {
    int n = new_n();
    list l = { 0 };
    if (prefix) for (int i = 0; i < prefix->n; i++) push(&l, prefix->v[i]);
    push(&l, fmt(".Lkh%d:", n));
    push(&l, dup("subq $1, (%r14)"));
    push(&l, fmt("js .Lky%d", n));
    if (body) for (int i = 0; i < body->n; i++) push(&l, body->v[i]);
    locked(&l, end);
    add_stub(n);
    return n;
}
static void flush_stubs(void) {
    for (int i = 0; i < g_nstubs; i++) {
        int n = g_stubs[i];
        list l = { 0 };
        if (g_gnu) {
            push(&l, fmt(".Lky%d:", n));
            push(&l, dup("call *8(%r14)"));
            locked(&l, 1);
        } else {
            out(fmt(".Lky%d:", n));
            push(&l, dup("call *8(%r14)"));
            locked(&l, 1);
        }
        emit1(fmt("jmp .Lkh%d", n));
    }
    g_nstubs = 0;
}
static void pib(const char *reg, const char *kind) {
    list b = { 0 };
    push(&b, fmt("andl $-32, %%%s", r64(reg)));
    push(&b, fmt("addq %%r15, %%%s", reg));
    push(&b, fmt("%s *%%%s", kind, reg));
    fuel(NULL, &b, !strcmp(kind, "call"));
}

static const char *lstrip_star(const char *s) {
    while (*s == '*') s++;
    return s;
}
static char *reg64(const char *r) { /* '%' + R32TO64.get(r[1:], r[1:]) */
    const char *x = r32to64(r + 1);
    return fmt("%%%s", x ? x : r + 1);
}

/* \*?-?[\w.]+(?:[+-][\w.]+)*  fullmatch */
static int absolute(const char *s) {
    if (*s == '*') s++;
    if (*s == '-') s++;
    const char *b = s;
    while (isw((unsigned char)*s) || *s == '.') s++;
    if (s == b) return 0;
    while (*s == '+' || *s == '-') {
        s++;
        b = s;
        while (isw((unsigned char)*s) || *s == '.') s++;
        if (s == b) return 0;
    }
    return !*s;
}

/* returns pre lines; *ops replaced (krewrite.py mem_rewrite) */
static list mem_rewrite(list *ops) {
    list pre = { 0 };
    for (int i = 0; i < ops->n; i++) {
        char *op = ops->v[i];
        /* (\*?)%fs:([^()]+) */
        const char *q = op;
        int star0 = *q == '*';
        if (star0) q++;
        if (starts(q, "%fs:") && q[4] && !strpbrk(q + 4, "()")) op = fmt("%s%%fs:%s()", star0 ? "*" : "", q + 4);
        else if (absolute(op) && lstrip_star(op)[0] != '%') op = fmt("%s()", op);
        memop m;
        if (!mem_match(lstrip_star(op), &m)) continue;
        if (m.seg && strcmp(m.seg, "%fs")) die("segment override not supported: %s", op);
        char *base = m.base ? reg64(m.base) : NULL, *index = m.index ? reg64(m.index) : NULL;
        const char *star = op[0] == '*' ? "*" : "";
        char *disp = m.disp;
        if (m.seg) {
            ops->v[i] = fmt("%s(%%r15,%%r11)", star);
            push(&pre, dup("movq 32(%r14), %r11"));
            if (base) push(&pre, fmt("addq %s, %%r11", base));
            push(&pre, fmt("leal %s(%%r11%s%s%s%s), %%r11d", *disp ? disp : "0", index ? "," : "", index ? index : "",
                           m.scale ? "," : "", m.scale ? m.scale : ""));
            return pre;
        }
        if (base && !strcmp(base, "%r14") && !index && !strcmp(disp, "32")) return pre;
        if (base && (!strcmp(base, "%rip") || (!strcmp(base, "%rsp") && !index))) {
            ops->v[i] = replace_all(op, "%esp", "%rsp");
            return pre;
        }
        char *addr;
        if (!base && !index) addr = dup(disp);
        else addr = fmt("%s(%s%s%s%s%s)", disp, base ? base : "", index ? "," : "", index ? index : "",
                        m.scale ? "," : "", m.scale ? m.scale : "");
        ops->v[i] = fmt("%s(%%r15,%%r11)", star);
        push(&pre, fmt("leal %s, %%r11d", addr));
        return pre;
    }
    return pre;
}

static int bt_name(const char *mn) { /* bt[src]?[wlq]? fullmatch */
    if (!starts(mn, "bt")) return 0;
    const char *p = mn + 2;
    if (*p && strchr("src", *p)) p++;
    if (*p && strchr("wlq", *p)) p++;
    return !*p;
}

static void bit_mem(const char *lock, const char *mn, list *ops) {
    const char *reg = ops->v[0] + 1;
    const char *r = r32to64(reg);
    if (!r && r64(reg)) r = reg;
    static const char *w16k[] = { "ax", "bx", "cx", "dx", "si", "di", "bp" };
    static const char *w16v[] = { "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp" };
    char *rr = r ? dup(r) : NULL;
    if (!rr) {
        for (int i = 0; i < 7; i++) if (!strcmp(reg, w16k[i])) rr = dup(w16v[i]);
        if (!rr && reg[0] == 'r' && isdigit((unsigned char)reg[1])) {
            const char *p = reg + 1;
            while (isdigit((unsigned char)*p)) p++;
            if (p[0] == 'w' && !p[1]) rr = dupn(reg, strlen(reg) - 1);
        }
    }
    list all = *ops;
    if (!rr || !strcmp(rr, "rsp") || !strcmp(rr, "r11") || !strcmp(rr, "r14") || !strcmp(rr, "r15"))
        die("cannot rewrite %s %s", mn, join_ops(&all));
    const char *sz, *ext = NULL;
    int shift, scale, mask;
    if (!strcmp(reg, rr)) sz = "q", shift = 6, scale = 8, mask = 63;
    else if (r64(rr) && !strcmp(reg, r64(rr))) sz = "l", shift = 5, scale = 4, mask = 31, ext = fmt("movslq %%%s, %%%s", reg, rr);
    else sz = "w", shift = 4, scale = 2, mask = 15, ext = fmt("movswq %%%s, %%%s", reg, rr);
    list one = { 0 };
    push(&one, ops->v[1]);
    list pre = mem_rewrite(&one);
    if (pre.n) locked(&pre, 0);
    else emit1(fmt("leal %s, %%r11d", replace_all(ops->v[1], "%esp", "%rsp")));
    emit1(fmt("pushq %%%s", rr));
    if (ext) emit1(ext);
    emit1(fmt("sarq $%d, %%%s", shift, rr));
    emit1(fmt("leal (%%r11,%%%s,%d), %%r11d", rr, scale));
    emit1(fmt("movq (%%rsp), %%%s", rr));
    char last = mn[strlen(mn) - 1];
    char *base = strchr("wlq", last) ? dup(mn) : fmt("%s%s", mn, sz);
    list l = { 0 };
    push(&l, fmt("and%s $%d, %%%s", sz, mask, reg));
    push(&l, dup("movl %r11d, %r11d"));
    push(&l, fmt("%s%s %%%s, (%%r15,%%r11)", lock, base, reg));
    locked(&l, 0);
    emit1(fmt("popq %%%s", rr));
}

static int list_eq(list *a, list *b) {
    if (a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++) if (strcmp(a->v[i], b->v[i])) return 0;
    return 1;
}

static void insn(const char *line) {
    char *s = strip(line), *mn, *rest;
    split1(s, &mn, &rest);
    if ((!strcmp(mn, "rep") || !strcmp(mn, "repz")) && !strcmp(strip(rest), "ret")) mn = dup("ret"), rest = dup("");
    if (!strcmp(mn, "rep") || !strcmp(mn, "repz")) {
        list w = split_ws(rest);
        if (w.n && (starts(w.v[0], "bsf") || starts(w.v[0], "bsr"))) {
            s = strip(rest);
            split1(rest, &mn, &rest);
        }
    }
    static const char *reps[] = { "rep", "repz", "repnz", "repe", "repne", NULL };
    if (in_list(mn, reps) || ((starts(mn, "movs") || starts(mn, "stos") || starts(mn, "cmps") || starts(mn, "scas") ||
                               starts(mn, "lods")) && !*rest))
        die("string instruction not supported: %s", s);
    list ops = split_ops(rest);

    if (!strcmp(mn, "ret") || !strcmp(mn, "retq")) {
        emit1("popq %r11");
        pib("r11", "jmp");
        return;
    }
    if (!strcmp(mn, "leave") || !strcmp(mn, "leaveq")) {
        list l = { 0 };
        push(&l, dup("movl %ebp, %esp"));
        push(&l, dup("addq %r15, %rsp"));
        locked(&l, 0);
        emit1("popq %rbp");
        return;
    }
    if (!strcmp(mn, "call") || !strcmp(mn, "callq") || !strcmp(mn, "jmp") || !strcmp(mn, "jmpq")) {
        const char *kind = starts(mn, "call") ? "call" : "jmp";
        char *tgt = ops.v[0];
        /* \*([\w.$]+)@GOTPCREL\(%rip\) */
        if (tgt[0] == '*' && ends(tgt, "@GOTPCREL(%rip)")) {
            size_t n = strlen(tgt) - 1 - strlen("@GOTPCREL(%rip)");
            int ok = n > 0;
            for (size_t k = 0; k < n; k++) ok &= islab((unsigned char)tgt[1 + k]);
            if (ok) tgt = dupn(tgt + 1, n);
        }
        if (tgt[0] == '*') {
            if (tgt[1] == '%') emit1(fmt("movq %s, %%r11", tgt + 1));
            else {
                list one = { 0 };
                push(&one, fmt("*%s", tgt + 1));
                list pre = mem_rewrite(&one);
                char *src = one.v[0] + 1;
                if (pre.n) {
                    push(&pre, fmt("movq %s, %%r11", src));
                    locked(&pre, 0);
                } else emit1(fmt("movq %s, %%r11", src));
            }
            pib("r11", kind);
            return;
        }
        tgt = replace_all(tgt, "@PLT", "");
        char *slot = import_slot(tgt);
        if (slot) {
            list l = { 0 };
            push(&l, fmt("call *%s(%%r15)", slot));
            locked(&l, 1);
            if (!strcmp(kind, "jmp")) {
                emit1("popq %r11");
                pib("r11", "jmp");
            }
            return;
        }
        if (has(&g_weak, tgt)) {
            emit1(fmt("movl $%s, %%r11d", tgt));
            pib("r11", kind);
            return;
        }
        if (!strcmp(kind, "call")) {
            list l = { 0 };
            push(&l, fmt("call %s", tgt));
            locked(&l, 1);
        } else emit1(fmt("jmp %s", tgt));
        return;
    }
    if (mn[0] == 'j') {
        emit1(s);
        return;
    }
    static const char *spk[] = { "push", "pushq", "pop", "popq", "cmpq", "cmp", "testq", NULL };
    if (ops.n && (!strcmp(ops.v[ops.n - 1], "%rsp") || !strcmp(ops.v[ops.n - 1], "%esp")) && !in_list(mn, spk)) {
        char *base = ends(mn, "q") ? dupn(mn, strlen(mn) - 1) : dup(mn);
        static const char *okb[] = { "sub", "add", "and", "mov", "lea", "or", NULL };
        if (!in_list(base, okb)) die("unsupported write of rsp: %s", s);
        char *src = ops.v[0];
        if (src[0] == '%') {
            const char *x = r64(src + 1);
            src = fmt("%%%s", x ? x : src + 1);
            if (!strcmp(src, "%rsp")) die("%s", s);
        }
        list sops = { 0 }, pre = { 0 };
        push(&sops, src);
        if (strcmp(base, "lea")) pre = mem_rewrite(&sops);
        push(&pre, fmt("%sl %s, %%esp", base, sops.v[0]));
        push(&pre, dup("addq %r15, %rsp"));
        locked(&pre, 0);
        return;
    }
    if (ops.n == 2 && ops.v[1][0] == '%' && r64(ops.v[1] + 1) && strcmp(ops.v[1], "%rsp") && strcmp(ops.v[1], "%r11")) {
        memop m;
        int ok = !strcmp(mn, "leaq") && mem_match(ops.v[0], &m);
        if (ok && ((m.base && (!strcmp(m.base, "%rsp") || !strcmp(m.base, "%esp")) && !m.seg) ||
                   (m.base && !strcmp(m.base, "%rip")))) {
            emit1(fmt("leal %s, %%%s", replace_all(ops.v[0], "%esp", "%rsp"), r64(ops.v[1] + 1)));
            return;
        }
        if (!strcmp(mn, "movq") && !strcmp(ops.v[0], "%rsp")) {
            emit1(fmt("movl %%esp, %%%s", r64(ops.v[1] + 1)));
            return;
        }
    }
    if (starts(mn, "lea") || starts(mn, "nop")) {
        emit1(s);
        return;
    }
    const char *lock = "";
    if (!strcmp(mn, "lock") && ops.n) {
        lock = "lock ";
        char *mn2, *rest2;
        split1(rest, &mn2, &rest2);
        if (bt_name(mn2)) mn = mn2, ops = split_ops(rest2);
    }
    if (bt_name(mn) && ops.n == 2 && ops.v[0][0] == '%' && ops.v[1][0] != '%') {
        bit_mem(lock, mn, &ops);
        return;
    }
    list nops = { 0 };
    for (int i = 0; i < ops.n; i++) push(&nops, ops.v[i]);
    list pre = mem_rewrite(&nops);
    if (pre.n) {
        static const char *hi[] = { "%ah", "%bh", "%ch", "%dh" };
        int nh = 0;
        const char *h = NULL;
        for (int k = 0; k < 4; k++) {
            int any = 0;
            for (int o = 0; o < nops.n; o++) any |= strstr(nops.v[o], hi[k]) != NULL;
            if (any) { if (!h) h = hi[k]; nh++; }
        }
        if (h) {
            char lo[4] = { '%', h[1], 'l', 0 };
            int lo_used = 0;
            for (int o = 0; o < nops.n; o++) lo_used |= strstr(nops.v[o], lo) != NULL;
            if (nh > 1 || lo_used) die("cannot rewrite %s", s);
            for (int o = 0; o < nops.n; o++) nops.v[o] = replace_all(nops.v[o], h, lo);
            emit1(fmt("xchgb %s, %s", h, lo));
            push(&pre, fmt("%s %s", mn, join_ops(&nops)));
            locked(&pre, 0);
            emit1(fmt("xchgb %s, %s", h, lo));
            return;
        }
        push(&pre, fmt("%s %s", mn, join_ops(&nops)));
        locked(&pre, 0);
    } else if (!list_eq(&nops, &ops)) emit1(fmt("%s %s", mn, join_ops(&nops)));
    else emit1(s);
}

/* ---- .base64 (gcc 15) ---- */
static int b64v(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static void base64_bytes(const char *s) {
    const char *q = strchr(s, '"');
    if (!q) return;
    q++;
    unsigned char *data = malloc(strlen(q) + 1);
    size_t n = 0;
    unsigned acc = 0;
    int bits = 0;
    for (; *q && *q != '"'; q++) {
        int v = b64v((unsigned char)*q);
        if (v < 0) continue;
        acc = acc << 6 | (unsigned)v, bits += 6;
        if (bits >= 8) bits -= 8, data[n++] = (unsigned char)(acc >> bits);
    }
    for (size_t i = 0; i < n; i += 32) {
        size_t cap = 16 + 4 * 32, o = 0;
        char *l = malloc(cap);
        o += (size_t)sprintf(l, "\t.byte ");
        for (size_t k = i; k < n && k < i + 32; k++) o += (size_t)sprintf(l + o, k > i ? ",%u" : "%u", data[k]);
        out(l);
    }
}

/* ---- the whole file (krewrite.py Rewriter.run) ---- */
/* a section directive's new section (.text, .data, .bss, .section NAME), or NULL */
static char *section_switch(const char *s) {
    if (starts(s, ".text")) return dup(".text");
    if (starts(s, ".data")) return dup(".data");
    if (starts(s, ".bss")) return dup(".bss");
    if (starts(s, ".section") && isws((unsigned char)s[8])) {
        const char *p = s + 8;
        while (isws((unsigned char)*p)) p++;
        const char *b = p;
        while (isw((unsigned char)*p) || *p == '.') p++;
        if (p > b) return dupn(b, (size_t)(p - b));
    }
    return NULL;
}

static void run(list in) {
    list lines = fix_flag_labels(in);
    /* backward branch targets: defined before the branch, or in another
     * section (a function's cold part, .text.unlikely, is placed after it) */
    map secid = { 0 }, label_sec = { 0 };
    int cur = 0;
    put(&secid, ".text", 0);
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]);
        char *sec = section_switch(s);
        if (sec) {
            if (!has(&secid, sec)) put(&secid, sec, secid.n);
            cur = get(&secid, sec, 0);
            continue;
        }
        size_t n = label_prefix(s);
        if (n) { s[n] = 0; put(&label_sec, s, cur); }
    }
    map seen = { 0 };
    cur = 0;
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]);
        char *sec = section_switch(s);
        if (sec) { cur = get(&secid, sec, 0); continue; }
        size_t n = label_prefix(s);
        if (n) { s[n] = 0; put(&seen, s, 1); continue; }
        char *t = jump_any(s);
        if (t && (has(&seen, t) || get(&label_sec, t, cur) != cur)) put(&g_backward, t, 1);
    }
    map defined = { 0 };
    for (int i = 0; i < lines.n; i++) {
        const char *l = lines.v[i];
        const char *p = l;
        while (isws((unsigned char)*p)) p++;
        if (starts(p, ".weak") && isws((unsigned char)p[5])) {
            p += 5;
            while (isws((unsigned char)*p)) p++;
            const char *b = p;
            while (islab((unsigned char)*p)) p++;
            if (p > b) put(&g_weak, dupn(b, (size_t)(p - b)), 1);
        }
        char *s = strip(l);
        size_t n = label_prefix(s);
        if (n) { s[n] = 0; put(&defined, s, 1); }
    }
    map weak2 = { 0 };
    for (int i = 0; i < g_weak.cap; i++)
        if (g_weak.k && g_weak.k[i] && !has(&defined, g_weak.k[i])) put(&weak2, g_weak.k[i], 1);
    g_weak = weak2;
    map functions = { 0 };
    for (int i = 0; i < lines.n; i++) {
        const char *p = lines.v[i];
        while (isws((unsigned char)*p)) p++;
        if (!starts(p, ".type") || !isws((unsigned char)p[5])) continue;
        p += 5;
        while (isws((unsigned char)*p)) p++;
        const char *b = p;
        while (islab((unsigned char)*p)) p++;
        if (p == b || *p != ',') continue;
        const char *q = p + 1;
        while (isws((unsigned char)*q)) q++;
        if (starts(q, "@function")) put(&functions, dupn(b, (size_t)(p - b)), 1);
    }
    map text_labels = { 0 };
    char *section = dup(".text");
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]);
        if (starts(s, ".text")) { section = dup(".text"); continue; }
        if (starts(s, ".data")) { section = dup(".data"); continue; }
        if (starts(s, ".bss")) { section = dup(".bss"); continue; }
        if (starts(s, ".section") && isws((unsigned char)s[8])) {
            const char *p = s + 8;
            while (isws((unsigned char)*p)) p++;
            const char *b = p;
            while (isw((unsigned char)*p) || *p == '.') p++;
            if (p > b) { section = dupn(b, (size_t)(p - b)); continue; }
        }
        size_t n = label_line(s);
        if (n && starts(section, ".text")) { s[n] = 0; put(&text_labels, s, 1); }
    }
    map taken = { 0 };
    for (int i = 0; i < lines.n; i++) {
        char *s = strip(lines.v[i]);
        if (!*s || s[0] == '#' || label_line(s) || branch(s, NULL, NULL)) continue;
        for (const char *p = s; (p = strstr(p, ".L"));) {
            if (p > s && islab((unsigned char)p[-1])) { p++; continue; }
            const char *e = p + 2;
            while (isw((unsigned char)*e)) e++;
            if (e > p + 2) {
                char *ref = dupn(p, (size_t)(e - p));
                if (has(&text_labels, ref)) put(&taken, ref, 1);
            }
            p = e > p + 2 ? e : p + 2;
        }
    }
    out(dup("\t.bundle_align_mode 5"));
    for (int i = 0; i < lines.n; i++) {
        const char *l = lines.v[i];
        char *s = strip(l);
        if (!*s || s[0] == '#') continue;
        size_t n = label_line(s);
        if (n) {
            char *name = dupn(s, n);
            if (has(&taken, name) && !has(&functions, name)) out(dup("\t.p2align 5"));
            if (has(&functions, name)) {
                out(dup("\t.p2align 5"));
                list pre = { 0 };
                push(&pre, fmt("%s:", name));
                fuel(&pre, NULL, 0);
            } else if (has(&g_backward, name)) {
                int k = new_n();
                list g = { 0 };
                push(&g, fmt("%s:", name));
                push(&g, dup("subq $1, (%r14)"));
                push(&g, fmt("js .Lky%d", k));
                locked(&g, 0);
                out(fmt(".Lkh%d = %s", k, name));
                add_stub(k);
            } else out(dup(l));
            continue;
        }
        if (s[0] == '.') {
            if (starts(s, ".cfi") || starts(s, ".ident")) continue;
            if (starts(s, ".base64")) { base64_bytes(s); continue; }
            if (starts(s, ".size") && g_nstubs) flush_stubs();
            if (starts(s, ".p2align") && isws((unsigned char)s[8])) {
                const char *p = s + 8;
                while (isws((unsigned char)*p)) p++;
                if (isdigit((unsigned char)*p) && atol(p) > 5) continue;
            }
            out(dup(l));
            continue;
        }
        insn(s);
    }
    flush_stubs();
}

int main(int argc, char **argv) {
    int a = 1;
    if (a < argc && !strcmp(argv[a], "-g")) g_gnu = 1, a++;
    if (getenv("KCC_GNU") && *getenv("KCC_GNU")) g_gnu = 1;
    if (argc - a != 2) {
        fputs("usage: krewrite [-g] IN.s OUT.s\n", stderr);
        return 2;
    }
    FILE *f = fopen(argv[a], "rb");
    if (!f) die("cannot read %s", argv[a]);
    size_t cap = 1 << 16, n = 0;
    char *buf = malloc(cap);
    for (size_t r; (r = fread(buf + n, 1, cap - n, f)) > 0;) {
        n += r;
        if (n == cap) buf = realloc(buf, cap *= 2);
    }
    fclose(f);
    buf[n] = 0;
    list lines = { 0 };
    for (char *p = buf;;) { /* python's split('\n') */
        char *e = strchr(p, '\n');
        if (!e) { push(&lines, p); break; }
        *e = 0;
        push(&lines, p);
        p = e + 1;
    }
    run(lines);
    FILE *o = fopen(argv[a + 1], "wb");
    if (!o) die("cannot write %s", argv[a + 1]);
    for (int i = 0; i < g_out.n; i++) fputs(g_out.v[i], o), fputc('\n', o);
    return fclose(o) ? 1 : 0;
}
