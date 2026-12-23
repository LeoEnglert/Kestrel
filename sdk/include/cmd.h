/* kestrel_cmd.h: helpers for command-line programs (ls, grep, find, ...):
 * options, folder listings, paths, sizes, local times, patterns.
 * Header-only; include it in one program. */
#ifndef KESTREL_CMD_H
#define KESTREL_CMD_H
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* Options: "-la", "-l -a", "--" ends them. Each letter in `known` sets
 * flags[letter] = 1; letters in `with_value` take the next word (or the
 * rest of this one) into values[letter]. An unknown option prints usage
 * and returns -1; otherwise the index of the first operand. Operands and
 * options may be mixed: operands are moved to the end of argv. */
static inline int kc_opts(int argc, char **argv, const char *known, const char *with_value,
                          char flags[128], const char *values[128], const char *usage) {
    memset(flags, 0, 128);
    if (values) memset(values, 0, sizeof(char *) * 128);
    char **ops = (char **)malloc(sizeof(char *) * (size_t)(argc + 1));
    int nops = 0, nopt = 1, done = 0;
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        if (done || a[0] != '-' || !a[1]) { ops[nops++] = a; continue; }
        if (!strcmp(a, "--")) { done = 1; continue; }
        argv[nopt++] = a;
        for (int j = 1; a[j]; j++) {
            int c = (unsigned char)a[j];
            if (c < 128 && with_value && strchr(with_value, c)) {
                const char *v = a[j + 1] ? a + j + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!v) { fprintf(stderr, "%s: -%c needs a value\nusage: %s\n", argv[0], c, usage); free(ops); return -1; }
                if (!a[j + 1]) argv[nopt++] = (char *)v;
                if (values) values[c] = v;
                flags[c] = 1;
                break;
            }
            if (c >= 128 || !strchr(known, c)) {
                fprintf(stderr, "%s: unknown option -%c\nusage: %s\n", argv[0], c < 128 ? c : '?', usage);
                free(ops);
                return -1;
            }
            flags[c] = 1;
        }
    }
    for (int i = 0; i < nops; i++) argv[nopt + i] = ops[i];
    free(ops);
    return nopt;
}

/* A folder's entries: "t name\n" lines (t: d folder, f file, o other),
 * sorted by name; malloc'd, NULL with *err set. */
static inline char *kc_list(const char *path, int *err) {
    int cap = 8192, n;
    char *buf = NULL;
    for (;;) {
        char *nb = (char *)realloc(buf, (size_t)cap + 1);
        if (!nb) { free(buf); *err = -12; return NULL; }
        buf = nb;
        n = k_list(path, buf, cap);
        if (n < 0 || n <= cap) break;
        cap = n;
    }
    if (n < 0) { free(buf); *err = n; return NULL; }
    buf[n] = 0;
    return buf;
}

/* next entry of a kc_list buffer: *type, returns the name or NULL; *pos
 * advances (start with 0) */
static inline char *kc_next(char *list, int *pos, char *type) {
    char *l = list + *pos;
    if (!*l) return NULL;
    char *nl = strchr(l, '\n');
    if (nl) { *nl = 0; *pos = (int)(nl - list) + 1; }
    else *pos += (int)strlen(l);
    *type = l[0];
    return l[1] ? l + 2 : l + 1;
}

/* Joins a folder and a name with one "/" between them into out (at most cap bytes): kc_join("/a/", "b", ...) gives "/a/b". */
static inline void kc_join(const char *dir, const char *name, char *out, int cap) {
    size_t n = strlen(dir);
    snprintf(out, (size_t)cap, "%s%s%s", dir, n && dir[n - 1] == '/' ? "" : "/", name);
}

/* The last part of a path, a pointer into p: "/a/b.txt" gives "b.txt", "/a/b/" gives "b/" (trailing slashes kept). */
static inline const char *kc_base(const char *p) {
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    const char *b = p + n;
    while (b > p && b[-1] != '/') b--;
    return b;
}

/* 1 if path is a folder (k_stat says K_FT_DIR), 0 if it is a file, something else or missing. */
static inline int kc_is_dir(const char *p) {
    k_stat_t st;
    return k_stat(p, &st) == 0 && st.type == K_FT_DIR;
}

/* 1536 -> "1.5K", like ls -h */
static inline void kc_human(int64_t n, char *out, int cap) {
    static const char units[] = "BKMGTP";
    int u = 0;
    int64_t whole = n, tenth = 0;
    while (whole >= 1024 && u < 5) { tenth = (whole % 1024) * 10 / 1024; whole /= 1024; u++; }
    if (!u) snprintf(out, (size_t)cap, "%d", (int)n);
    else if (whole < 10) snprintf(out, (size_t)cap, "%d.%d%c", (int)whole, (int)tenth, units[u]);
    else snprintf(out, (size_t)cap, "%d%c", (int)(whole + (tenth >= 5)), units[u]);
}

/* broken-down local time (the system's time zone) */
typedef struct { int year, month, day, hour, min, sec, wday; } kc_tm;

/* Splits a time (milliseconds since 1970, UTC, as k_time_ms gives) into year, month 1-12, day 1-31, hour, min, sec and wday (0 = Sunday) in the system's time zone. */
static inline kc_tm kc_localtime(int64_t ms) {
    int64_t s = ms / 1000 + (int64_t)k_utc_offset(ms) * 60;
    int64_t days = s / 86400, rem = s % 86400;
    if (rem < 0) rem += 86400, days--;
    kc_tm t;
    t.wday = (int)((days + 4) % 7 + 7) % 7; /* 1970-01-01 was a Thursday */
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    t.day = (int)(doy - (153 * mp + 2) / 5 + 1);
    t.month = (int)(mp < 10 ? mp + 3 : mp - 9);
    t.year = (int)(y + (t.month <= 2));
    t.hour = (int)(rem / 3600), t.min = (int)(rem / 60 % 60), t.sec = (int)(rem % 60);
    return t;
}

/* "2026-12-16 13:05" */
static inline void kc_fmt_time(int64_t ms, char *out, int cap) {
    kc_tm t = kc_localtime(ms);
    snprintf(out, (size_t)cap, "%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.min);
}

/* Shell patterns: * ? [abc] [a-z] [!x] */
static inline int kc_match(const char *p, const char *s) {
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            if (!p[1]) return 1;
            for (; *s; s++) if (kc_match(p + 1, s)) return 1;
            return 0;
        }
        if (!*s) return 0;
        if (*p == '?') continue;
        if (*p == '[') {
            const char *q = p + 1;
            int neg = *q == '!' || *q == '^', ok = 0;
            if (neg) q++;
            for (int first = 1; *q && (first || *q != ']'); q++, first = 0) {
                if (q[1] == '-' && q[2] && q[2] != ']') { if (*s >= q[0] && *s <= q[2]) ok = 1; q += 2; }
                else if (*q == *s) ok = 1;
            }
            if (*q != ']') { if (*s != '[') return 0; continue; } /* no closing ']': a plain '[' */
            if (ok == neg) return 0;
            p = q;
            continue;
        }
        if (*p != *s) return 0;
    }
    return !*s;
}

/* Reads a whole stream (FILE) into memory; *len its size. NULL on error. */
static inline char *kc_slurp(FILE *f, int *len) {
    int cap = 65536, n = 0;
    char *buf = (char *)malloc((size_t)cap + 1);
    for (;;) {
        if (n == cap) { cap *= 2; char *nb = (char *)realloc(buf, (size_t)cap + 1); if (!nb) { free(buf); return NULL; } buf = nb; }
        size_t r = fread(buf + n, 1, (size_t)(cap - n), f);
        if (!r) break;
        n += (int)r;
    }
    buf[n] = 0;
    *len = n;
    return buf;
}

/* Opens FILE ("-" = standard input); prints "PROG: NAME: error" if it cannot. */
static inline FILE *kc_open(const char *prog, const char *name) {
    if (!strcmp(name, "-")) return stdin;
    FILE *f = fopen(name, "r");
    if (!f) fprintf(stderr, "%s: %s: %s\n", prog, name, strerror(errno));
    return f;
}

#endif
