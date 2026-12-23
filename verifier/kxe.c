/* Kestrel .kxe container parser (KST-42). TRUSTED CODE. Read kxe.h first.
 *
 * Every field read goes through rd_*() on bytes that were bounds-checked
 * before (the file is little-endian and unaligned); all arithmetic on
 * attacker-controlled 32-bit values is done in uint64_t or compared without
 * overflow. Checks run in the normative order of kxe-format.md section 6. */
#include "verifier/kxe.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t MAGIC[8] = {0x4b, 0x58, 0x45, 0x00, 0x0d, 0x0a, 0x1a, 0x0a};

static kv_kxe_result R(kv_kxe_err e, uint64_t off) { kv_kxe_result r = {e, off, 0}; return r; }
static kv_kxe_result RI(kv_kxe_err e, uint64_t off, uint32_t i) { kv_kxe_result r = {e, off, i}; return r; }
#define OK R(KV_KXE_OK, 0)

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static bool is_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) if (p[i]) return false;
    return true;
}
static uint64_t page_up(uint64_t x) { return (x + KV_KXE_PAGE - 1) & ~(uint64_t)(KV_KXE_PAGE - 1); }
static bool page_aligned(uint64_t x) { return (x & (KV_KXE_PAGE - 1)) == 0; }

/* ---- strings -------------------------------------------------------------- */
/* Well-formed UTF-8 (RFC 3629: no overlongs, no surrogates, <= U+10FFFF). */
static bool utf8_ok(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        uint32_t cp;
        unsigned need;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xe0) == 0xc0) { need = 1; cp = c & 0x1f; }
        else if ((c & 0xf0) == 0xe0) { need = 2; cp = c & 0x0f; }
        else if ((c & 0xf8) == 0xf0) { need = 3; cp = c & 0x07; }
        else return false;
        if (i + need >= n) return false; /* continuation bytes must precede the NUL */
        for (unsigned j = 1; j <= need; j++) {
            if ((s[i + j] & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (s[i + j] & 0x3f);
        }
        if ((need == 1 && cp < 0x80) || (need == 2 && cp < 0x800) || (need == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            return false;
        i += need + 1;
    }
    return true;
}

kv_kxe_result kv_kxe_string(const kv_kxe *k, uint32_t str, const char **out) {
    if (str == 0xffffffffu || k->idx_strings < 0) return R(KV_KXE_E_STRING_REF, str);
    kv_kxe_section s;
    kv_kxe_get_section(k, (uint32_t)k->idx_strings, &s);
    if (str >= s.size) return R(KV_KXE_E_STRING_REF, s.offset + str);
    const uint8_t *p = k->file + s.offset + str;
    const uint8_t *nul = memchr(p, 0, s.size - str);
    if (!nul) return R(KV_KXE_E_STRING_REF, s.offset + str); /* unterminated (caught per section too) */
    if (!utf8_ok(p, (size_t)(nul - p))) return R(KV_KXE_E_UTF8, s.offset + str);
    *out = (const char *)p;
    return OK;
}

/* ---- sections ------------------------------------------------------------- */
void kv_kxe_get_section(const kv_kxe *k, uint32_t i, kv_kxe_section *out) {
    const uint8_t *e = k->file + k->table_off + (uint64_t)i * KV_KXE_SECT_SIZE;
    out->type = rd32(e);
    out->flags = rd32(e + 4);
    out->offset = rd64(e + 8);
    out->size = rd64(e + 16);
    out->win_off = rd32(e + 24);
    out->mem_size = rd32(e + 28);
}

static bool loadable(uint32_t type) {
    return type == KV_KXE_CODE || type == KV_KXE_RODATA || type == KV_KXE_DATA || type == KV_KXE_FUNCTABLE;
}
/* the only flags a loadable section may carry: CODE/RODATA R (X implied),
 * DATA R|W (bss), FUNCTABLE R or R|W (tables may grow) */
static bool flags_ok(uint32_t type, uint32_t flags) {
    switch (type) {
    case KV_KXE_CODE: case KV_KXE_RODATA: return flags == KV_KXE_SECT_R;
    case KV_KXE_DATA: return flags == (KV_KXE_SECT_R | KV_KXE_SECT_W);
    case KV_KXE_FUNCTABLE: return flags == KV_KXE_SECT_R || flags == (KV_KXE_SECT_R | KV_KXE_SECT_W);
    default: return flags == 0;
    }
}

typedef struct range { uint64_t lo, hi; uint32_t who; } range;
static int range_cmp(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const range *x = a, *y = b;
    if (x->lo != y->lo) return x->lo < y->lo ? -1 : 1;
    if (x->hi != y->hi) return x->hi < y->hi ? -1 : 1;
    return 0;
}
/* sort and check a set of half-open ranges; returns the index of the first
 * overlapping pair's second range or -1 */
static int ranges_overlap(range *r, uint32_t n) {
    if (n < 2) return -1;
    qsort_r(r, n, sizeof *r, range_cmp, NULL);
    for (uint32_t i = 1; i < n; i++)
        if (r[i].lo < r[i - 1].hi) return (int)i;
    return -1;
}
/* the error to report for an overlapping window range */
static kv_kxe_result window_error(const kv_kxe *k, const range *r) {
    uint32_t i = r->who;
    if (i == (uint32_t)k->idx_memory) return RI(KV_KXE_E_MEMORY, 0, i);
    if (i == (uint32_t)k->idx_code) return RI(KV_KXE_E_WINDOW, k->table_off + (uint64_t)i * 32 + 16, i);
    return RI(KV_KXE_E_WINDOW, k->table_off + (uint64_t)i * 32 + 24, i);
}

/* order[] comparison by export name content (strings validated before sorting) */
static int export_name_cmp(const void *a, const void *b, void *c) {
    const struct { const kv_kxe *k; const kv_kxe_export *ex; } *ctx = c;
    const char *sa = "", *sb = "";
    kv_kxe_string(ctx->k, ctx->ex[*(const uint32_t *)a].name, &sa);
    kv_kxe_string(ctx->k, ctx->ex[*(const uint32_t *)b].name, &sb);
    return strcmp(sa, sb);
}

/* ---- the parser ------------------------------------------------------------ */
static kv_kxe_result parse_body(const uint8_t *file, size_t size, kv_kxe *out, range *dr, range *wr) {
    kv_kxe k = {0};
    k.file = file;
    k.size = size;
    k.idx_code = k.idx_strings = k.idx_imports = k.idx_exports = k.idx_manifest = k.idx_memory =
        k.idx_signature = -1;
    memset(out, 0, sizeof *out);
    out->file = file;
    out->size = size;

    /* 1. header */
    if (size < KV_KXE_HDR_SIZE) return R(KV_KXE_E_SIZE, 0);
    if (memcmp(file, MAGIC, 8)) return R(KV_KXE_E_MAGIC, 0);
    if (rd16(file + 8) != 1) return R(KV_KXE_E_HEADER, 8);           /* format_major */
    if (rd16(file + 14) != KV_KXE_HDR_SIZE) return R(KV_KXE_E_HEADER, 14);
    if (rd64(file + 32) != size) return R(KV_KXE_E_HEADER, 32);     /* file_size */
    if (rd16(file + 12) != KV_ABI_VERSION) return R(KV_KXE_E_HEADER, 12);
    k.format_minor = rd16(file + 10);                                 /* higher minors: accepted */
    k.abi_version = rd16(file + 12);
    k.flags = rd32(file + 16);
    if (k.flags & ~KV_KXE_HDR_SIGNED) return R(KV_KXE_E_HEADER, 16);
    k.section_count = rd32(file + 20);
    k.table_off = rd64(file + 24);
    k.entry_export = rd32(file + 40);
    if (!is_zero(file + 44, 4) || !is_zero(file + 64, 64)) return R(KV_KXE_E_HEADER, 44);

    /* 2. section table and entries */
    if (k.table_off < KV_KXE_HDR_SIZE || (k.table_off & 7)) return R(KV_KXE_E_TABLE, 24);
    if (k.section_count < 1 || k.section_count > KV_KXE_MAX_SECTIONS) return R(KV_KXE_E_TABLE, 20);
    uint64_t table_end = k.table_off + (uint64_t)k.section_count * KV_KXE_SECT_SIZE;
    if (table_end > size) return R(KV_KXE_E_TABLE, 24);
    uint32_t count[KV_KXE_SIGNATURE + 1] = {0}; (void)count;
    uint32_t ndr = 0, nwr = 0;
    wr[nwr++] = (range){0, KV_SLOT_TABLE_SIZE, UINT32_MAX}; /* slot table [0, 64 KiB) */
    for (uint32_t i = 0; i < k.section_count; i++) {
        uint64_t eo = k.table_off + (uint64_t)i * KV_KXE_SECT_SIZE;
        kv_kxe_section s;
        kv_kxe_get_section(&k, i, &s);
        if (s.type == 0 || (s.type > KV_KXE_SIGNATURE && s.type < KV_KXE_VENDOR_MIN))
            return RI(KV_KXE_E_TYPE, eo, i);
        if (s.type >= KV_KXE_VENDOR_MIN) { /* optional/vendor: ignored, but well-formed */
            if (s.flags || (s.offset & 7) || s.offset > size || s.size > size - s.offset ||
                (s.size && (s.offset < table_end || s.offset < KV_KXE_HDR_SIZE)) || s.win_off || s.mem_size)
                return RI(KV_KXE_E_RANGE, eo + 8, i);
            if (s.size) dr[ndr++] = (range){s.offset, s.offset + s.size, i};
            continue;
        }
        uint32_t c = ++count[s.type];
        uint32_t max = s.type == KV_KXE_RODATA || s.type == KV_KXE_DATA || s.type == KV_KXE_DEBUG ? 64
                     : s.type == KV_KXE_FUNCTABLE ? 256 : 1;
        if (c > max) return RI(KV_KXE_E_COUNT, eo, i); /* CODE, MEMORY, STRINGS, ...: exactly/at most one */
        if (s.type == KV_KXE_CODE) k.idx_code = (int)i;
        else if (s.type == KV_KXE_STRINGS) k.idx_strings = (int)i;
        else if (s.type == KV_KXE_IMPORTS) k.idx_imports = (int)i;
        else if (s.type == KV_KXE_EXPORTS) k.idx_exports = (int)i;
        else if (s.type == KV_KXE_MANIFEST) k.idx_manifest = (int)i;
        else if (s.type == KV_KXE_MEMORY) k.idx_memory = (int)i;
        else if (s.type == KV_KXE_SIGNATURE) k.idx_signature = (int)i;
        /* flags: loadable sections exactly R (X implied) or R|W for DATA/FUNCTABLE */
        if (!flags_ok(s.type, s.flags)) return RI(KV_KXE_E_FLAGS, eo + 4, i);
        /* data range: 8-aligned, inside the file, clear of header and table */
        if (s.offset & 7) return RI(KV_KXE_E_RANGE, eo + 8, i);
        if (s.offset > size || s.size > size - s.offset) return RI(KV_KXE_E_RANGE, eo + 8, i); /* no overflow */
        if (s.size && s.offset < KV_KXE_HDR_SIZE) return RI(KV_KXE_E_RANGE, eo + 8, i);
        if (s.size) {
            if (s.offset < table_end) return RI(KV_KXE_E_OVERLAP, eo + 8, i);
            dr[ndr++] = (range){s.offset, s.offset + s.size, i};
        }
        if (loadable(s.type)) {
            if (!page_aligned(s.win_off)) return RI(KV_KXE_E_RANGE, eo + 24, i);
            if (s.mem_size < s.size || (uint64_t)s.win_off + s.mem_size > KV_WINDOW_SIZE)
                return RI(KV_KXE_E_RANGE, eo + 28, i);
            if (s.type != KV_KXE_CODE) wr[nwr++] = (range){s.win_off, s.win_off + page_up(s.mem_size), i};
        } else if (s.win_off || s.mem_size) {
            return RI(KV_KXE_E_RANGE, eo + 24, i);
        }
    }
    int ov = ranges_overlap(dr, ndr);
    if (ov >= 0) { kv_kxe_result bad = RI(KV_KXE_E_OVERLAP, k.table_off + (uint64_t)dr[ov].who * 32 + 8, dr[ov].who); return bad; }
        if (k.idx_code < 0 || k.idx_memory < 0) { return R(KV_KXE_E_COUNT, k.table_off); }

    /* 3. STRINGS: byte 0 and the last byte NUL, at most 16 MiB */
    if (k.idx_strings >= 0) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, (uint32_t)k.idx_strings, &s);
        if (s.size < 1 || s.size > KV_KXE_STRINGS_MAX || file[s.offset] != 0 || file[s.offset + s.size - 1] != 0) {
                        return RI(KV_KXE_E_STRINGS, s.offset, (uint32_t)k.idx_strings);
        }
    }

    /* 4. window placement (5.1): CODE at 0x10000, bundle multiple; MEMORY (5.8) */
    kv_kxe_section code;
    kv_kxe_get_section(&k, (uint32_t)k.idx_code, &code);
    uint64_t ceo = k.table_off + (uint64_t)k.idx_code * 32;
    if (code.win_off != KV_CODE_OFF || code.size != code.mem_size || code.size == 0 ||
        code.size % KV_BUNDLE_SIZE || code.size > KV_CODE_MAX) {
                return RI(KV_KXE_E_WINDOW, ceo + 16, (uint32_t)k.idx_code);
    }
    k.code_end_win = page_up(KV_CODE_OFF + code.size);
    wr[nwr++] = (range){KV_CODE_OFF, k.code_end_win, (uint32_t)k.idx_code};
    kv_kxe_section ms;
    kv_kxe_get_section(&k, (uint32_t)k.idx_memory, &ms);
    uint32_t mi = (uint32_t)k.idx_memory;
    if (ms.size != 64) { return RI(KV_KXE_E_MEMORY, k.table_off + (uint64_t)mi * 32 + 16, mi); }
    {
        const uint8_t *m = file + ms.offset;
        kv_kxe_memory *mm = &k.mem;
        mm->heap_off = rd32(m);         mm->heap_initial = rd32(m + 4);  mm->heap_max = rd32(m + 8);
        mm->stack_area_off = rd32(m + 12); mm->stack_area_size = rd32(m + 16); mm->stack_size = rd32(m + 20);
        mm->stack_guard = rd32(m + 24); mm->max_tasks = rd32(m + 28);    mm->dyncode_off = rd32(m + 32);
        mm->dyncode_size = rd32(m + 36);
        static const uint8_t foff[9] = {0, 4, 8, 12, 16, 20, 24, 32, 36}; /* field offsets in MEMORY */
        uint32_t off[9] = {mm->heap_off, mm->heap_initial, mm->heap_max, mm->stack_area_off,
                           mm->stack_area_size, mm->stack_size, mm->stack_guard, mm->dyncode_off, mm->dyncode_size};
        for (int i = 0; i < 9; i++)
            if (!page_aligned(off[i])) { return RI(KV_KXE_E_MEMORY, ms.offset + foff[i], mi); }
        if (mm->heap_initial > mm->heap_max || (uint64_t)mm->heap_off + mm->heap_max > KV_WINDOW_SIZE) { return RI(KV_KXE_E_MEMORY, ms.offset + 4, mi); }
        if (mm->stack_area_size == 0 || (uint64_t)mm->stack_area_off + mm->stack_area_size > KV_WINDOW_SIZE) { return RI(KV_KXE_E_MEMORY, ms.offset + 12, mi); }
        if (mm->stack_size < 65536 || mm->stack_guard < 65536 || mm->stack_size > mm->stack_area_size ||
            mm->stack_guard > mm->stack_area_size - mm->stack_size) { return RI(KV_KXE_E_MEMORY, ms.offset + 16, mi); }
        if (mm->dyncode_size && ((uint64_t)mm->dyncode_off + mm->dyncode_size > KV_CODE_MAX)) { return RI(KV_KXE_E_MEMORY, ms.offset + 32, mi); }
        if (!is_zero(m + 40, 24)) { return RI(KV_KXE_E_MEMORY, ms.offset + 40, mi); }
        wr[nwr++] = (range){mm->heap_off, mm->heap_off + (uint64_t)mm->heap_max, mi};
        wr[nwr++] = (range){mm->stack_area_off, mm->stack_area_off + (uint64_t)mm->stack_area_size, mi};
        if (mm->dyncode_size) wr[nwr++] = (range){mm->dyncode_off, mm->dyncode_off + (uint64_t)mm->dyncode_size, mi};
    }
    ov = ranges_overlap(wr, nwr);
    if (ov >= 0) { /* blame the section when a section overlaps a memory region */
        const range *bad = wr[ov].who != (uint32_t)k.idx_memory ? &wr[ov] : &wr[ov - 1];
        kv_kxe_result r = window_error(&k, bad);
                return r;
    }
    
    /* 5. IMPORTS / EXPORTS / MANIFEST: exact entry size, count consistent,
     *    every entry valid (strings on use), export names unique, entry_export */
    if (k.idx_imports >= 0) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, (uint32_t)k.idx_imports, &s);
        if (s.size < 8 || rd32(file + s.offset + 4) != 16 || (s.size - 8) % 16 || rd32(file + s.offset) != (s.size - 8) / 16)
            return RI(KV_KXE_E_TABLE_FORMAT, s.offset, (uint32_t)k.idx_imports);
        k.n_imports = (uint32_t)((s.size - 8) / 16);
        if (k.n_imports > KV_KXE_MAX_IMPORTS) return RI(KV_KXE_E_TABLE_FORMAT, s.offset, (uint32_t)k.idx_imports);
    }
    if (k.idx_exports >= 0) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, (uint32_t)k.idx_exports, &s);
        if (s.size < 8 || rd32(file + s.offset + 4) != 16 || (s.size - 8) % 16 || rd32(file + s.offset) != (s.size - 8) / 16)
            return RI(KV_KXE_E_TABLE_FORMAT, s.offset, (uint32_t)k.idx_exports);
        k.n_exports = (uint32_t)((s.size - 8) / 16);
    }
    if (k.idx_manifest >= 0) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, (uint32_t)k.idx_manifest, &s);
        if (s.size < 8 || rd32(file + s.offset + 4) != 16 || (s.size - 8) % 16 || rd32(file + s.offset) != (s.size - 8) / 16)
            return RI(KV_KXE_E_TABLE_FORMAT, s.offset, (uint32_t)k.idx_manifest);
        k.n_manifest = (uint32_t)((s.size - 8) / 16);
    }
    if (k.entry_export != 0xffffffffu && (k.idx_exports < 0 || k.entry_export >= k.n_exports))
        return R(KV_KXE_E_ENTRY_EXPORT, 40);
    if (k.entry_export != 0xffffffffu) {
        kv_kxe_export e;
        kv_kxe_get_export(&k, k.entry_export, &e);
        if (!(e.flags & KV_KXE_EXP_ENTRY)) return RI(KV_KXE_E_ENTRY_EXPORT, 40, k.entry_export);
    }
    kv_kxe_result r;
    for (uint32_t i = 0; i < k.n_imports; i++) {
        kv_kxe_import imp;
        if ((r = kv_kxe_get_import(&k, i, &imp)).err) return r;
    }
    for (uint32_t i = 0; i < k.n_manifest; i++) {
        kv_kxe_manifest man;
        if ((r = kv_kxe_get_manifest(&k, i, &man)).err) return r;
    }
    /* exports: validate every entry, then sort by name content to find duplicates */
    kv_kxe_export *ex = malloc((k.n_exports ? k.n_exports : 1) * sizeof *ex);
    uint32_t *order = malloc((k.n_exports ? k.n_exports : 1) * sizeof *order);
    if (!ex || !order) { free(ex); free(order); return R(KV_KXE_E_NOMEM, 0); }
    for (uint32_t i = 0; i < k.n_exports; i++) {
        if ((r = kv_kxe_get_export(&k, i, &ex[i])).err) goto fail;
        order[i] = i;
    }
    struct { const kv_kxe *k; const kv_kxe_export *ex; } ctx = {&k, ex};
    qsort_r(order, k.n_exports, sizeof *order, export_name_cmp, &ctx);
    for (uint32_t i = 1; i < k.n_exports; i++) {
        if (export_name_cmp(&order[i - 1], &order[i], &ctx) == 0) {
            r = RI(KV_KXE_E_EXPORT, 0, order[i]);
            goto fail;
        }
    }
    free(ex);
    free(order);

    /* 6. SIGNATURE: 104 bytes, last in the file, flag consistent */
    if (k.idx_signature >= 0) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, (uint32_t)k.idx_signature, &s);
        if (s.size != KV_KXE_SIG_SIZE || s.offset + s.size != size || rd32(file + s.offset) != KV_KXE_SIG_RSA3072 ||
            rd32(file + s.offset + 4) != 0 || rd32(file + s.offset + KV_KXE_SIG_E) != 65537u ||
            rd32(file + s.offset + KV_KXE_SIG_E + 4) != 0 || !(k.flags & KV_KXE_HDR_SIGNED))
            return RI(KV_KXE_E_SIGNATURE, s.offset, (uint32_t)k.idx_signature);
    } else if (k.flags & KV_KXE_HDR_SIGNED) {
        return R(KV_KXE_E_SIGNATURE, 16);
    }
    /* DEBUG: header only (payload opaque, ignored); FUNCTABLE: 8-byte entries
     * with bundle-aligned code offsets inside CODE or null */
    for (uint32_t i = 0; i < k.section_count; i++) {
        kv_kxe_section s;
        kv_kxe_get_section(&k, i, &s);
        if (s.type == KV_KXE_DEBUG && (s.size < 8 || rd32(file + s.offset) < 1 || rd32(file + s.offset) > 4 ||
                                       rd32(file + s.offset + 4) != 0))
            return RI(KV_KXE_E_DEBUG, s.offset, i);
        if (s.type == KV_KXE_FUNCTABLE) {
            if (s.size % 8) return RI(KV_KXE_E_FUNCTABLE, s.offset, i);
            for (uint64_t e = 0; e < s.size; e += 8) {
                uint32_t foff = rd32(file + s.offset + e);
                if (foff != 0xffffffffu && (foff % KV_BUNDLE_SIZE || foff >= code.size))
                    return RI(KV_KXE_E_FUNCTABLE, s.offset + e, i);
            }
        }
    }
    *out = k;
    return OK;
fail:
    free(ex);
    free(order);
    return r;
}

kv_kxe_result kv_kxe_parse(const uint8_t *file, size_t size, kv_kxe *out) {
    /* The body reports KV_KXE_E_TABLE for a count outside 1..1024 before it
     * touches the range arrays, so they are only allocated for a plausible
     * count; this wrapper owns them and frees them on every path. */
    range *dr = NULL, *wr = NULL;
    uint32_t n = size >= KV_KXE_HDR_SIZE ? rd32(file + 20) : 0;
    if (n >= 1 && n <= KV_KXE_MAX_SECTIONS) {
        dr = malloc(n * sizeof *dr);
        wr = malloc((n + 5) * sizeof *wr);
        if (!dr || !wr) { free(dr); free(wr); return R(KV_KXE_E_NOMEM, 0); }
    }
    kv_kxe_result r = parse_body(file, size, out, dr, wr);
    free(dr);
    free(wr);
    return r;
}

/* ---- entry accessors (bounds re-checked on every call) -------------------- */
static kv_kxe_result entry(const kv_kxe *k, int idx, uint32_t n, uint32_t i, const uint8_t **p) {
    if (idx < 0 || i >= n) return R(KV_KXE_E_RANGE, 0);
    kv_kxe_section s;
    kv_kxe_get_section(k, (uint32_t)idx, &s);
    uint64_t off = s.offset + 8 + (uint64_t)i * 16;
    if (off + 16 > s.offset + s.size) return R(KV_KXE_E_RANGE, off);
    *p = k->file + off;
    return OK;
}

kv_kxe_result kv_kxe_get_import(const kv_kxe *k, uint32_t i, kv_kxe_import *out) {
    const uint8_t *p;
    kv_kxe_result r = entry(k, k->idx_imports, k->n_imports, i, &p);
    if (r.err) return r;
    out->module = rd32(p);
    out->name = rd32(p + 4);
    out->sig = rd32(p + 8);
    out->flags = rd32(p + 12);
    uint64_t eo = (uint64_t)(p - k->file);
    if (out->flags & ~(KV_KXE_IMP_OPTIONAL | 0xff00u)) return RI(KV_KXE_E_IMPORT, eo + 12, i);
    const char *s;
    if ((r = kv_kxe_string(k, out->module, &s)).err) return r;
    if ((r = kv_kxe_string(k, out->name, &s)).err) return r;
    return kv_kxe_string(k, out->sig, &s);
}

kv_kxe_result kv_kxe_get_export(const kv_kxe *k, uint32_t i, kv_kxe_export *out) {
    const uint8_t *p;
    kv_kxe_result r = entry(k, k->idx_exports, k->n_exports, i, &p);
    if (r.err) return r;
    out->name = rd32(p);
    out->code_off = rd32(p + 4);
    out->sig = rd32(p + 8);
    out->flags = rd32(p + 12);
    uint64_t eo = (uint64_t)(p - k->file);
    kv_kxe_section code;
    kv_kxe_get_section(k, (uint32_t)k->idx_code, &code);
    if (out->flags & ~(KV_KXE_EXP_ENTRY | KV_KXE_EXP_CALLBACK | KV_KXE_EXP_THREAD)) return RI(KV_KXE_E_EXPORT, eo + 12, i);
    if (out->code_off % KV_BUNDLE_SIZE || out->code_off >= code.size) return RI(KV_KXE_E_EXPORT, eo + 4, i);
    const char *s;
    if ((r = kv_kxe_string(k, out->name, &s)).err) return r;
    return kv_kxe_string(k, out->sig, &s);
}

kv_kxe_result kv_kxe_get_manifest(const kv_kxe *k, uint32_t i, kv_kxe_manifest *out) {
    const uint8_t *p;
    kv_kxe_result r = entry(k, k->idx_manifest, k->n_manifest, i, &p);
    if (r.err) return r;
    out->kind = rd16(p);
    out->flags = rd16(p + 2);
    out->a = rd32(p + 4);
    out->b = rd32(p + 8);
    uint32_t reserved = rd32(p + 12);
    uint64_t eo = (uint64_t)(p - k->file);
    bool cap = out->kind == KV_KXE_MAN_CAPABILITY, meta = out->kind == KV_KXE_MAN_METADATA;
    if (!cap && !meta) return RI(KV_KXE_E_MANIFEST, eo, i);
    if (reserved || (cap ? (out->flags & ~KV_KXE_MAN_REQUIRED) : out->flags != 0))
        return RI(KV_KXE_E_MANIFEST, eo, i);
    const char *s;
    if ((r = kv_kxe_string(k, out->a, &s)).err) return r;
    return kv_kxe_string(k, out->b, &s);
}

void kv_kxe_code(const kv_kxe *k, const uint8_t **code, size_t *size) {
    kv_kxe_section s;
    kv_kxe_get_section(k, (uint32_t)k->idx_code, &s);
    *code = k->file + s.offset;
    *size = (size_t)s.size;
}

kv_result kv_kxe_verify_code(const kv_kxe *k) {
    const uint8_t *code;
    size_t size;
    kv_kxe_code(k, &code, &size);
    uint32_t *exports = malloc((k->n_exports ? k->n_exports : 1) * sizeof *exports);
    if (!exports) return (kv_result){KV_R_NOMEM, 0, 0};
    for (uint32_t i = 0; i < k->n_exports; i++) {
        kv_kxe_export e;
        kv_kxe_get_export(k, i, &e); /* validated by the parser */
        exports[i] = e.code_off;
    }
    kv_result r = kv_verify_code(code, size, exports, k->n_exports);
    free(exports);
    return r;
}

/* ---- names ---------------------------------------------------------------- */
static const char *const en[] = {
    "KV_KXE_OK", "KV_KXE_E_SIZE", "KV_KXE_E_MAGIC", "KV_KXE_E_HEADER", "KV_KXE_E_TABLE", "KV_KXE_E_TYPE",
    "KV_KXE_E_FLAGS", "KV_KXE_E_RANGE", "KV_KXE_E_OVERLAP", "KV_KXE_E_COUNT", "KV_KXE_E_STRINGS",
    "KV_KXE_E_WINDOW", "KV_KXE_E_MEMORY", "KV_KXE_E_TABLE_FORMAT", "KV_KXE_E_STRING_REF", "KV_KXE_E_UTF8",
    "KV_KXE_E_IMPORT", "KV_KXE_E_EXPORT", "KV_KXE_E_ENTRY_EXPORT", "KV_KXE_E_MANIFEST",
    "KV_KXE_E_FUNCTABLE", "KV_KXE_E_DEBUG", "KV_KXE_E_SIGNATURE", "KV_KXE_E_NOMEM",
};
static const char *const et[] = {
    "ok", "smaller than the 128-byte header", "bad magic",
    "header field invalid (version, size, flags, reserved, ABI)", "section table offset/count/size",
    "unknown section type", "section flags invalid", "section data offset/size/alignment",
    "section data overlaps another, the header or the table", "sections per type", "STRINGS section shape",
    "window placement", "MEMORY section", "IMPORTS/EXPORTS/MANIFEST header",
    "string reference outside STRINGS or not NUL-terminated", "string not UTF-8", "import entry",
    "export entry", "entry_export invalid", "manifest entry", "FUNCTABLE entry", "DEBUG header",
    "SIGNATURE section", "out of memory",
};
const char *kv_kxe_err_name(kv_kxe_err e) { return (unsigned)e < sizeof en / sizeof *en ? en[e] : "?"; }
const char *kv_kxe_err_text(kv_kxe_err e) { return (unsigned)e < sizeof et / sizeof *et ? et[e] : "?"; }

/* ---- publisher signatures (KST-46) ------------------------------------------ */
#include "verifier/cache.h"
#include "verifier/rsa.h"

void kv_key_id(const uint8_t *modulus, char key_id[17])
{
    uint8_t d[32];
    kv_sha256_digest(modulus, KV_RSA_BYTES, d);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) key_id[2 * i] = hex[d[i] >> 4], key_id[2 * i + 1] = hex[d[i] & 15];
    key_id[16] = 0;
}

int kv_kxe_publisher(const kv_kxe *k, char key_id[17])
{
    key_id[0] = 0;
    if (k->idx_signature < 0) return 0;
    kv_kxe_section s;
    kv_kxe_get_section(k, (uint32_t)k->idx_signature, &s);
    const uint8_t *sec = k->file + s.offset; /* layout checked by kv_kxe_parse */
    uint8_t d[32];
    kv_sha256_digest(k->file, (size_t)s.offset, d);
    if (!kv_rsa_verify_sha256(sec + KV_KXE_SIG_N, d, sec + KV_KXE_SIG_S)) return -1;
    kv_key_id(sec + KV_KXE_SIG_N, key_id);
    return 1;
}
