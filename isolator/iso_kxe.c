/* Kestrel isolator: .kxe image writer (KST-23). See iso_kxe.h. */
#include "isolator/iso_kxe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

kxe_image *kxe_image_new(void)
{
    kxe_image *im = calloc(1, sizeof *im);
    if (im) im->entry_export = -1;
    return im;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* The image keeps private copies of every string. */
void kxe_image_free(kxe_image *im)
{
    if (!im) return;
    for (size_t i = 0; i < im->nimports; i++) free(im->imports[i].module), free(im->imports[i].name), free(im->imports[i].sig);
    for (size_t i = 0; i < im->nexports; i++) free(im->exports[i].name), free(im->exports[i].sig);
    for (size_t i = 0; i < im->nmanifest; i++) free(im->manifest[i].a), free(im->manifest[i].b);
    for (size_t i = 0; i < im->nsections; i++) free(im->sections[i].data);
    free(im->sections);
    free(im->imports);
    free(im->exports);
    free(im->manifest);
    free(im);
}

int kxe_add_section(kxe_image *im, uint32_t type, uint32_t flags, uint32_t win_off, uint32_t mem_size,
                    const uint8_t *data, size_t size)
{
    if (im->nsections == im->cap) {
        size_t ncap = im->cap * 2 + 8;
        kxe_section *s = realloc(im->sections, ncap * sizeof *s);
        if (!s) return -1;
        im->sections = s;
        im->cap = ncap;
    }
    uint8_t *copy = malloc(size ? size : 1);
    if (!copy) return -1;
    if (size) memcpy(copy, data, size);
    im->sections[im->nsections++] = (kxe_section){ type, flags, win_off, mem_size ? mem_size : (uint32_t)size, copy, size };
    return (int)im->nsections - 1;
}

int kxe_set_code(kxe_image *im, const uint8_t *code, size_t size)
{
    return kxe_add_section(im, KXE_CODE, KXE_FLAG_R, 0x10000, (uint32_t)size, code, size);
}

int kxe_add_import(kxe_image *im, const char *module, const char *name, const char *sig, uint32_t flags)
{
    if (im->nimports == im->imp_cap) {
        size_t ncap = im->imp_cap * 2 + 16;
        kxe_import *p = realloc(im->imports, ncap * sizeof *p);
        if (!p) return -1;
        im->imports = p;
        im->imp_cap = ncap;
    }
    im->imports[im->nimports] = (kxe_import){ xstrdup(module), xstrdup(name), xstrdup(sig), flags };
    if (!im->imports[im->nimports].module || !im->imports[im->nimports].name || !im->imports[im->nimports].sig) return -1;
    return (int)im->nimports++ ;
}

int kxe_add_export(kxe_image *im, const char *name, const char *sig, uint32_t code_off, uint32_t flags)
{
    if (im->nexports == im->exp_cap) {
        size_t ncap = im->exp_cap * 2 + 16;
        kxe_export *p = realloc(im->exports, ncap * sizeof *p);
        if (!p) return -1;
        im->exports = p;
        im->exp_cap = ncap;
    }
    im->exports[im->nexports] = (kxe_export){ xstrdup(name), xstrdup(sig), code_off, flags };
    if (!im->exports[im->nexports].name || !im->exports[im->nexports].sig) return -1;
    return (int)im->nexports++;
}

int kxe_add_manifest(kxe_image *im, uint16_t kind, uint16_t flags, const char *a, const char *b)
{
    if (im->nmanifest == im->man_cap) {
        size_t ncap = im->man_cap * 2 + 16;
        kxe_manifest *p = realloc(im->manifest, ncap * sizeof *p);
        if (!p) return -1;
        im->manifest = p;
        im->man_cap = ncap;
    }
    im->manifest[im->nmanifest] = (kxe_manifest){ kind, flags, xstrdup(a), xstrdup(b) };
    if (!im->manifest[im->nmanifest].a || !im->manifest[im->nmanifest].b) return -1;
    return (int)im->nmanifest++;
}

/* ---- byte buffer -------------------------------------------------------- */
typedef struct {
    uint8_t *b;
    size_t n, cap;
    int oom;
} wbuf;

static void wb(wbuf *w, const void *p, size_t n)
{
    if (w->oom) return;
    if (w->n + n > w->cap) {
        size_t ncap = (w->n + n + 1023) & ~(size_t)1023;
        uint8_t *b = realloc(w->b, ncap);
        if (!b) { w->oom = 1; return; }
        w->b = b;
        w->cap = ncap;
    }
    if (n) memcpy(w->b + w->n, p, n);
    w->n += n;
}
static void wb_u16(wbuf *w, uint16_t v) { wb(w, &v, 2); }
static void wb_u32(wbuf *w, uint32_t v) { wb(w, &v, 4); }
static void wb_u64(wbuf *w, uint64_t v) { wb(w, &v, 8); }
static void wb_align8(wbuf *w)
{
    static const uint8_t z[8];
    wb(w, z, (8 - (w->n & 7)) & 7);
}

/* ---- string table -------------------------------------------------------- */
typedef struct {
    char *buf;
    size_t n, cap;
} strtab;

static int st_init(strtab *s)
{
    s->buf = malloc(1024);
    s->cap = s->buf ? 1024 : 0;
    s->n = 1; /* the empty string at offset 0 */
    if (s->buf) s->buf[0] = 0;
    return s->buf ? 0 : -1;
}

/* Offset of `str` in the table (interned; 0 when out of memory). */
static uint32_t st_intern(strtab *s, const char *str)
{
    size_t len = strlen(str) + 1;
    for (size_t off = 0; off + len <= s->n; off++)
        if (s->buf[off] == str[0] && !memcmp(s->buf + off, str, len) && s->buf[off + len - 1] == 0)
            return (uint32_t)off;
    if (s->n + len > s->cap) {
        size_t ncap = s->cap * 2 + len;
        char *b = realloc(s->buf, ncap);
        if (!b) return 0;
        s->buf = b;
        s->cap = ncap;
    }
    memcpy(s->buf + s->n, str, len);
    uint32_t off = (uint32_t)s->n;
    s->n += len;
    return off;
}

static void random_id(uint8_t id[16])
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        size_t got = fread(id, 1, 16, f);
        fclose(f);
        if (got == 16) return;
    }
    uint64_t x = (uint64_t)time(NULL) ^ 0x9e3779b97f4a7c15ull; /* xorshift from the clock */
    for (int i = 0; i < 16; i++) {
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        id[i] = (uint8_t)(x * 0x2545f4914f6cdd1dull >> 56);
    }
}

typedef struct {
    uint32_t type, flags, win_off, mem_size;
    const uint8_t *data;
    size_t size, foff;
} sec_entry;

uint8_t *kxe_write(const kxe_image *im, size_t *size, char *err, size_t errsize)
{
    strtab st;
    wbuf w = { 0 }, wi = { 0 }, we = { 0 }, wm = { 0 };
    sec_entry *ent = NULL;
    uint8_t memory[64];
    if (err && errsize) err[0] = 0;
    memset(memory, 0, sizeof memory);
    if (st_init(&st)) { snprintf(err, errsize, "out of memory"); return NULL; }
    if (im->nsections == 0 || im->sections[0].type != KXE_CODE) {
        snprintf(err, errsize, "no CODE section");
        free(st.buf);
        return NULL;
    }

    /* generated sections */
    wb_u32(&wi, (uint32_t)im->nimports);
    wb_u32(&wi, 16);
    for (size_t i = 0; i < im->nimports; i++) {
        wb_u32(&wi, st_intern(&st, im->imports[i].module));
        wb_u32(&wi, st_intern(&st, im->imports[i].name));
        wb_u32(&wi, st_intern(&st, im->imports[i].sig));
        wb_u32(&wi, im->imports[i].flags);
    }
    wb_u32(&we, (uint32_t)im->nexports);
    wb_u32(&we, 16);
    for (size_t i = 0; i < im->nexports; i++) {
        wb_u32(&we, st_intern(&st, im->exports[i].name));
        wb_u32(&we, im->exports[i].code_off);
        wb_u32(&we, st_intern(&st, im->exports[i].sig));
        wb_u32(&we, im->exports[i].flags);
    }
    wb_u32(&wm, (uint32_t)im->nmanifest);
    wb_u32(&wm, 16);
    for (size_t i = 0; i < im->nmanifest; i++) {
        wb_u16(&wm, im->manifest[i].kind);
        wb_u16(&wm, im->manifest[i].flags);
        wb_u32(&wm, st_intern(&st, im->manifest[i].a));
        wb_u32(&wm, st_intern(&st, im->manifest[i].b));
        wb_u32(&wm, 0);
    }
    {
        const uint32_t f[10] = { im->mem.heap_off, im->mem.heap_initial, im->mem.heap_max, im->mem.stack_area_off,
                                 im->mem.stack_area_size, im->mem.stack_size, im->mem.stack_guard, im->mem.max_tasks,
                                 im->mem.dyncode_off, im->mem.dyncode_size };
        for (int i = 0; i < 10; i++) memcpy(memory + 4 * i, &f[i], 4);
    }

    /* section list: user sections (CODE, RODATA, DATA, FUNCTABLE) then generated */
    size_t nsect = im->nsections + 5;
    ent = calloc(nsect, sizeof *ent);
    if (!ent) { snprintf(err, errsize, "out of memory"); goto fail; }
    size_t k = 0;
    for (size_t i = 0; i < im->nsections; i++)
        ent[k++] = (sec_entry){ im->sections[i].type, im->sections[i].flags, im->sections[i].win_off,
                                im->sections[i].mem_size, im->sections[i].data, im->sections[i].size, 0 };
    ent[k++] = (sec_entry){ KXE_STRINGS, 0, 0, 0, (const uint8_t *)st.buf, st.n, 0 };
    ent[k++] = (sec_entry){ KXE_IMPORTS, 0, 0, 0, wi.b, wi.n, 0 };
    ent[k++] = (sec_entry){ KXE_EXPORTS, 0, 0, 0, we.b, we.n, 0 };
    ent[k++] = (sec_entry){ KXE_MANIFEST, 0, 0, 0, wm.b, wm.n, 0 };
    ent[k++] = (sec_entry){ KXE_MEMORY, 0, 0, 0, memory, sizeof memory, 0 };

    size_t table_off = 128;
    size_t off = (table_off + nsect * 32 + 7) & ~(size_t)7;
    for (size_t i = 0; i < nsect; i++) {
        off = (off + 7) & ~(size_t)7;
        ent[i].foff = off;
        off += ent[i].size;
    }
    size_t file_size = (off + 7) & ~(size_t)7;

    /* header */
    static const uint8_t magic[8] = { 'K', 'X', 'E', 0, '\r', '\n', 0x1a, '\n' };
    wb(&w, magic, 8);
    wb_u16(&w, 1);
    wb_u16(&w, 0);
    wb_u16(&w, 1); /* abi_version */
    wb_u16(&w, 128);
    wb_u32(&w, 0); /* flags */
    wb_u32(&w, (uint32_t)nsect);
    wb_u64(&w, table_off);
    wb_u64(&w, file_size);
    wb_u32(&w, im->entry_export >= 0 ? (uint32_t)im->entry_export : 0xffffffffu);
    wb_u32(&w, 0);
    uint8_t id[16];
    random_id(id);
    wb(&w, id, 16);
    wb(&w, (uint8_t[64]) { 0 }, 64);
    /* section table */
    for (size_t i = 0; i < nsect; i++) {
        wb_u32(&w, ent[i].type);
        wb_u32(&w, ent[i].flags);
        wb_u64(&w, ent[i].foff);
        wb_u64(&w, ent[i].size);
        wb_u32(&w, ent[i].win_off);
        wb_u32(&w, ent[i].mem_size);
    }
    /* section data, each 8-aligned */
    for (size_t i = 0; i < nsect; i++) {
        wb_align8(&w);
        if (w.n != ent[i].foff) { snprintf(err, errsize, "internal: section %zu at %zu, expected %zu", i, w.n, ent[i].foff); goto fail; }
        wb(&w, ent[i].data, ent[i].size);
    }
    wb_align8(&w);
    if (w.oom) { snprintf(err, errsize, "out of memory"); goto fail; }
    if (w.n != file_size) { snprintf(err, errsize, "internal: file size %zu, expected %zu", w.n, file_size); goto fail; }

    free(ent);
    free(st.buf);
    free(wi.b);
    free(we.b);
    free(wm.b);
    *size = w.n;
    return w.b;
fail:
    free(ent);
    free(st.buf);
    free(wi.b);
    free(we.b);
    free(wm.b);
    free(w.b);
    return NULL;
}
