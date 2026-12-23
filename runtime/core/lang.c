/* String tables (KST-56); see lang.h. */
#include "core/lang.h"
#include "core/core.h"
#include "core/paths.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *blob;          /* all strings */
    const char **key, **val;
    unsigned cap;        /* power of two */
    unsigned n;
} table;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(table *) g_table; /* NULL: English */
static char g_code[16] = "en";

static unsigned hash(const char *s) {
    unsigned h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

/* "\n" written in the file: a line break */
static void unescape(char *s) {
    char *w = s;
    for (char *r = s; *r; r++) {
        if (r[0] == '\\' && r[1] == 'n') { *w++ = '\n'; r++; }
        else if (r[0] == '\\' && r[1] == 't') { *w++ = '\t'; r++; }
        else *w++ = *r;
    }
    *w = 0;
}

static table *load(const char *code) {
    char path[600];
    snprintf(path, sizeof path, "%s/lang/%s.txt", k_path(KP_SYSTEM), code);
    FILE *f = fopen(path, "r");
    if (!f) { K_WARN("lang", "no string table %s", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size <= 0 || size > (32 << 20)) { fclose(f); return NULL; }
    table *t = calloc(1, sizeof *t);
    t->blob = k_xmalloc((size_t)size + 1);
    size_t got = fread(t->blob, 1, (size_t)size, f);
    fclose(f);
    t->blob[got] = 0;
    unsigned lines = 1;
    for (char *p = t->blob; *p; p++) lines += *p == '\n';
    t->cap = 64;
    while (t->cap < lines * 2) t->cap <<= 1;
    t->key = calloc(t->cap, sizeof *t->key);
    t->val = calloc(t->cap, sizeof *t->val);
    for (char *l = t->blob; l && *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        char *tab = strchr(l, '\t');
        if (*l != '#' && tab && tab[1]) {
            *tab = 0;
            char *v = tab + 1;
            size_t vl = strlen(v);
            if (vl && v[vl - 1] == '\r') v[vl - 1] = 0;
            unescape(l), unescape(v);
            unsigned i = hash(l) & (t->cap - 1);
            while (t->key[i] && strcmp(t->key[i], l)) i = (i + 1) & (t->cap - 1);
            if (!t->key[i]) t->n++;
            t->key[i] = l, t->val[i] = v;
        }
        l = nl ? nl + 1 : NULL;
    }
    K_INFO("lang", "%s: %u strings", code, t->n);
    return t;
}

void k_lang_set(const char *code) {
    if (!code || !*code) code = "en";
    pthread_mutex_lock(&g_mu);
    if (strcmp(code, g_code)) {
        snprintf(g_code, sizeof g_code, "%s", code);
        /* the old table stays: strings handed out from it must stay valid */
        atomic_store(&g_table, strcmp(code, "en") ? load(code) : NULL);
    }
    pthread_mutex_unlock(&g_mu);
}

const char *k_lang(void) { return g_code; }

const char *k_tr(const char *s) {
    table *t = atomic_load(&g_table);
    if (!t || !s || !*s) return s;
    unsigned i = hash(s) & (t->cap - 1);
    while (t->key[i]) {
        if (!strcmp(t->key[i], s)) return t->val[i];
        i = (i + 1) & (t->cap - 1);
    }
    return s;
}

char *k_tr_lines(const char *s, char *buf, size_t cap) {
    if (!cap) return buf;
    const char *whole = k_tr(s);
    if (whole != s || !strchr(s, '\n')) { snprintf(buf, cap, "%s", whole); return buf; }
    size_t k = 0;
    buf[0] = 0;
    for (const char *p = s; ; ) {
        size_t len = strcspn(p, "\n");
        char line[1024];
        snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), p);
        if (k < cap) k += (size_t)snprintf(buf + k, cap - k, "%s", k_tr(line));
        p += len;
        if (!*p) break;
        if (k < cap - 1) buf[k++] = '\n', buf[k] = 0;
        p++;
    }
    return buf;
}

char *k_tr_menu(const char *s, char *buf, size_t cap) {
    if (!cap) return buf;
    size_t k = 0;
    buf[0] = 0;
    for (const char *p = s; *p && k < cap - 1;) {
        size_t len = strcspn(p, "\n");
        char line[1024];
        snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), p);
        /* leading blanks (the item's level), the label, then "\tSHORTCUT\tID" */
        size_t ind = strspn(line, " ");
        char *tab = strchr(line + ind, '\t');
        char label[512];
        snprintf(label, sizeof label, "%.*s", (int)(tab ? (size_t)(tab - line) - ind : strlen(line + ind)), line + ind);
        k += (size_t)snprintf(buf + k, cap - k, "%.*s%s%s%s", (int)ind, line, k_tr(label), tab ? tab : "",
                              p[len] == '\n' ? "\n" : "");
        p += len + (p[len] == '\n');
    }
    return buf;
}
