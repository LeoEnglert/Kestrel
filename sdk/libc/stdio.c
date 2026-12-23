/* Kestrel libc: <stdio.h> over the runtime's file handles. */
#include <errno.h>
#include <kestrel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void __kestrel_flush_all(void);

struct FILE {
    int h;
    int flags;          /* 1 read, 2 write */
    int eof, err;
    int rpos, rlen, wlen;
    unsigned char buf[BUFSIZ];
    FILE *next;
};

static FILE g_std[3] = {{.h = 0, .flags = 1}, {.h = 1, .flags = 2}, {.h = 2, .flags = 2}};
FILE *stdin = &g_std[0], *stdout = &g_std[1], *stderr = &g_std[2];
static FILE *g_open;

int fflush(FILE *f) {
    if (!f) { __kestrel_flush_all(); return 0; }
    int off = 0;
    while (off < f->wlen) {
        int n = k_write(f->h, f->buf + off, f->wlen - off);
        if (n <= 0) { f->err = 1; f->wlen = 0; errno = n < 0 ? -n : EIO; return EOF; }
        off += n;
    }
    f->wlen = 0;
    return 0;
}

void __kestrel_flush_all(void) {
    fflush(stdout);
    fflush(stderr);
    for (FILE *f = g_open; f; f = f->next) fflush(f);
}

FILE *fdopen(int h, const char *mode) {
    FILE *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->h = h;
    f->flags = mode[0] == 'r' ? (strchr(mode, '+') ? 3 : 1) : (strchr(mode, '+') ? 3 : 2);
    f->next = g_open;
    g_open = f;
    return f;
}

FILE *fopen(const char *path, const char *mode) {
    int fl;
    switch (mode[0]) {
    case 'r': fl = strchr(mode, '+') ? K_O_RDWR : K_O_READ; break;
    case 'w': fl = (strchr(mode, '+') ? K_O_RDWR : K_O_WRITE) | K_O_CREATE | K_O_TRUNC; break;
    case 'a': fl = (strchr(mode, '+') ? K_O_RDWR : K_O_WRITE) | K_O_CREATE | K_O_APPEND; break;
    default: errno = EINVAL; return NULL;
    }
    int h = k_open(path, fl);
    if (h < 0) { errno = -h; return NULL; }
    FILE *f = fdopen(h, mode);
    if (!f) k_close(h);
    return f;
}

int fclose(FILE *f) {
    int rc = fflush(f);
    if (f >= g_std && f < g_std + 3) return rc;
    for (FILE **pp = &g_open; *pp; pp = &(*pp)->next)
        if (*pp == f) { *pp = f->next; break; }
    k_close(f->h);
    free(f);
    return rc;
}

static int fill(FILE *f) {
    if (f == stdin) fflush(stdout); /* show the prompt before reading */
    int n = k_read(f->h, f->buf, BUFSIZ);
    if (n <= 0) { if (n < 0) f->err = 1; else f->eof = 1; return EOF; }
    f->rpos = 0;
    f->rlen = n;
    return 0;
}

int fgetc(FILE *f) {
    if (f->rpos == f->rlen && fill(f)) return EOF;
    return f->buf[f->rpos++];
}
int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

size_t fread(void *buf, size_t size, size_t n, FILE *f) {
    size_t want = size * n, got = 0;
    unsigned char *p = buf;
    while (got < want) {
        if (f->rpos == f->rlen) {
            if (want - got >= BUFSIZ) { /* large reads skip the buffer */
                int r = k_read(f->h, p + got, (int)(want - got > (1u << 30) ? (1u << 30) : want - got));
                if (r <= 0) { if (r < 0) f->err = 1; else f->eof = 1; break; }
                got += (size_t)r;
                continue;
            }
            if (fill(f)) break;
        }
        size_t k = (size_t)(f->rlen - f->rpos);
        if (k > want - got) k = want - got;
        memcpy(p + got, f->buf + f->rpos, k);
        f->rpos += (int)k;
        got += k;
    }
    return size ? got / size : 0;
}

char *fgets(char *s, int n, FILE *f) {
    int i = 0;
    while (i < n - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (!i) return NULL;
    s[i] = 0;
    return s;
}

size_t fwrite(const void *buf, size_t size, size_t n, FILE *f) {
    size_t len = size * n;
    const unsigned char *p = buf;
    for (size_t i = 0; i < len;) {
        if (f->wlen == BUFSIZ && fflush(f)) return size ? i / size : 0;
        size_t k = BUFSIZ - (size_t)f->wlen;
        if (k > len - i) k = len - i;
        memcpy(f->buf + f->wlen, p + i, k);
        f->wlen += (int)k;
        i += k;
    }
    if (f == stderr || f == stdout) fflush(f); /* no exit hook: console output is written at once */
    return n;
}

int fputc(int c, FILE *f) { unsigned char ch = (unsigned char)c; return fwrite(&ch, 1, 1, f) == 1 ? ch : EOF; }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { size_t n = strlen(s); return fwrite(s, 1, n, f) == n ? 0 : EOF; }
int puts(const char *s) { return fputs(s, stdout) || fputc('\n', stdout) == EOF ? EOF : 0; }
int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->err; }
int fileno(FILE *f) { return f->h; }
int remove(const char *path) { int r = k_remove(path); if (r < 0) { errno = -r; return -1; } return 0; }
int rename(const char *a, const char *b) { int r = k_rename(a, b); if (r < 0) { errno = -r; return -1; } return 0; }
void perror(const char *s) { fprintf(stderr, "%s%s%s\n", s && *s ? s : "", s && *s ? ": " : "", strerror(errno)); }

/* ---- formatting ---- */
typedef struct { char *s; size_t n, len; FILE *f; } out;

static void put(out *o, const char *p, size_t n) {
    if (o->f) fwrite(p, 1, n, o->f);
    else for (size_t i = 0; i < n; i++) { if (o->len + 1 < o->n) o->s[o->len] = p[i]; o->len++; }
    if (o->f) o->len += n;
}

static void pad(out *o, char c, int n) { while (n-- > 0) put(o, &c, 1); }

static int vfmt(out *o, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { const char *q = p; while (q[1] && q[1] != '%') q++; put(o, p, (size_t)(q - p + 1)); p = q; continue; }
        p++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0;
        for (;; p++) {
            if (*p == '-') left = 1; else if (*p == '0') zero = 1; else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1; else if (*p == '#') alt = 1; else break;
        }
        if (*p == '*') { width = va_arg(ap, int); if (width < 0) left = 1, width = -width; p++; }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') {
            p++; prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }
        while (*p == 'l' || *p == 'z' || *p == 'h' || *p == 'j' || *p == 't') { if (*p == 'l' || *p == 'z' || *p == 'j' || *p == 't') lng++; p++; }
        char tmp[64], *s = tmp;
        size_t n = 0;
        const char *prefix = "";
        switch (*p) {
        case 'd': case 'i': {
            long long v = lng >= 2 ? va_arg(ap, long long) : lng ? va_arg(ap, long) : va_arg(ap, int);
            unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
            char *e = tmp + sizeof tmp; s = e;
            do *--s = (char)('0' + u % 10); while (u /= 10);
            if (prec == 0 && v == 0) s = e;
            n = (size_t)(e - s);
            prefix = v < 0 ? "-" : plus ? "+" : space ? " " : "";
            break;
        }
        case 'u': case 'x': case 'X': case 'o': case 'p': {
            unsigned long long u = *p == 'p' ? (unsigned long long)(uintptr_t)va_arg(ap, void *)
                                 : lng >= 2 ? va_arg(ap, unsigned long long) : lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            unsigned b = *p == 'o' ? 8 : *p == 'u' ? 10 : 16;
            const char *dig = *p == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char *e = tmp + sizeof tmp; s = e;
            do *--s = dig[u % b]; while (u /= b);
            n = (size_t)(e - s);
            if (*p == 'p' || (alt && b == 16)) prefix = *p == 'X' ? "0X" : "0x";
            break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); n = 1; break;
        case 's': s = va_arg(ap, char *); if (!s) s = "(null)"; n = prec >= 0 ? strnlen(s, (size_t)prec) : strlen(s); prec = -1; break;
        case 'f': case 'g': case 'e': {
            double v = va_arg(ap, double);
            if (prec < 0) prec = 6;
            if (*p == 'g' && prec > 3) prec = 3;
            int neg = v < 0; if (neg) v = -v;
            unsigned long long ip = (unsigned long long)v;
            double fr = v - (double)ip;
            char *e = tmp + sizeof tmp; s = e;
            char fb[24]; int fl = 0;
            for (int i = 0; i < prec && i < 18; i++) { fr *= 10; int d = (int)fr; fb[fl++] = (char)('0' + d); fr -= d; }
            if (fr >= 0.5) { /* round up */
                int i = fl - 1;
                for (; i >= 0 && fb[i] == '9'; i--) fb[i] = '0';
                if (i >= 0) fb[i]++; else ip++;
            }
            for (int i = fl - 1; i >= 0; i--) *--s = fb[i];
            if (fl) *--s = '.';
            do *--s = (char)('0' + ip % 10); while (ip /= 10);
            n = (size_t)(e - s);
            prefix = neg ? "-" : plus ? "+" : "";
            prec = -1;
            break;
        }
        case '%': tmp[0] = '%'; n = 1; break;
        default: tmp[0] = '%'; tmp[1] = *p; n = 2; if (!*p) { n = 1; p--; } break;
        }
        int zeros = prec > (int)n ? prec - (int)n : 0;
        int total = (int)(strlen(prefix) + n) + zeros;
        if (!left && !(zero && prec < 0)) pad(o, ' ', width - total);
        put(o, prefix, strlen(prefix));
        if (!left && zero && prec < 0) pad(o, '0', width - total);
        pad(o, '0', zeros);
        put(o, s, n);
        if (left) pad(o, ' ', width - total);
    }
    return (int)o->len;
}

int vsnprintf(char *s, size_t n, const char *fmt, va_list ap) {
    out o = {s, n, 0, NULL};
    vfmt(&o, fmt, ap);
    if (n) s[o.len < n ? o.len : n - 1] = 0;
    return (int)o.len;
}
int snprintf(char *s, size_t n, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(s, n, fmt, ap); va_end(ap); return r; }
int sprintf(char *s, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(s, (size_t)1 << 30, fmt, ap); va_end(ap); return r; }
int vfprintf(FILE *f, const char *fmt, va_list ap) { out o = {NULL, 0, 0, f}; return vfmt(&o, fmt, ap); }
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int fprintf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(f, fmt, ap); va_end(ap); return r; }
int printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(stdout, fmt, ap); va_end(ap); return r; }
