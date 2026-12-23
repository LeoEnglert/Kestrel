/* KST-42: strict .kxe container parser (verifier/kxe.c). A valid image is
 * built field by field, then every rule of kxe-format.md section 6 is
 * broken once (expected error), and finally the parser is fuzzed with
 * mutations of the valid image and random buffers on exact-size heap copies. */
#include "ktest.h"
#include "verifier/kxe.h"

#include <stdlib.h>

#include "kxe_fixture.h"

/* ---- helpers -------------------------------------------------------------- */
static kv_kxe g_k;
static uint8_t g_img[4096];
static size_t g_len;

static void rebuild(void) { g_len = build_valid(g_img, sizeof g_img); }

/* apply one patch to a fresh valid image and parse it */
static void expect_err(const char *what, size_t off, uint64_t v, int n, kv_kxe_err e) {
    uint8_t *copy = malloc(g_len);
    memcpy(copy, g_img, g_len);
    if (n) put(copy, off, v, n);
    kv_kxe k;
    kv_kxe_result r = kv_kxe_parse(copy, g_len, &k);
    if (r.err != e) fprintf(stderr, "  %s: expected %s, got %s at +%llu\n", what, kv_kxe_err_name(e),
                            kv_kxe_err_name(r.err), (unsigned long long)r.offset);
    KCHECK_EQ(r.err, e);
    if (e != KV_KXE_E_NOMEM && r.err) KCHECK(r.offset <= g_len);
    free(copy);
}

KTEST(valid_image_parses_and_verifies) {
    rebuild();
    uint8_t *copy = malloc(g_len);
    memcpy(copy, g_img, g_len);
    kv_kxe k;
    kv_kxe_result r = kv_kxe_parse(copy, g_len, &k);
    KCHECK_EQ(r.err, KV_KXE_OK);
    if (r.err) { free(copy); return; }
    KCHECK_EQ(k.section_count, NSEC);
    KCHECK_EQ(k.n_imports, 1);
    KCHECK_EQ(k.n_exports, 1);
    KCHECK_EQ(k.n_manifest, 2);
    KCHECK_EQ(k.mem.heap_off, 0x100000);
    KCHECK_EQ(k.code_end_win, 0x11000);
    kv_kxe_import imp;
    KCHECK_EQ(kv_kxe_get_import(&k, 0, &imp).err, KV_KXE_OK);
    KCHECK_EQ(imp.module, 1);
    const char *s = NULL;
    KCHECK_EQ(kv_kxe_string(&k, imp.module, &s).err, KV_KXE_OK);
    KCHECK_STR(s, "kestrel.fs");
    KCHECK_EQ(kv_kxe_string(&k, 12, &s).err, KV_KXE_OK);
    KCHECK_STR(s, "open");
    kv_kxe_export e;
    KCHECK_EQ(kv_kxe_get_export(&k, 0, &e).err, KV_KXE_OK);
    KCHECK_EQ(kv_kxe_string(&k, e.name, &s).err, KV_KXE_OK);
    KCHECK_STR(s, "main");
    KCHECK_EQ(e.code_off, 32);
    kv_kxe_manifest m;
    KCHECK_EQ(kv_kxe_get_manifest(&k, 0, &m).err, KV_KXE_OK);
    KCHECK(m.kind == KV_KXE_MAN_CAPABILITY && m.flags == KV_KXE_MAN_REQUIRED);
    KCHECK_EQ(kv_kxe_string(&k, m.a, &s).err, KV_KXE_OK);
    KCHECK_STR(s, "net:connect:*:443");
    kv_kxe_get_manifest(&k, 1, &m);
    KCHECK_EQ(kv_kxe_string(&k, m.b, &s).err, KV_KXE_OK);
    KCHECK_STR(s, "hello");
    KCHECK_EQ(kv_kxe_verify_code(&k).rule, KV_OK);
    /* out-of-range entry indexes are refused by the accessors */
    KCHECK_EQ(kv_kxe_get_import(&k, 1, &imp).err, KV_KXE_E_RANGE);
    KCHECK_EQ(kv_kxe_get_export(&k, 1, &e).err, KV_KXE_E_RANGE);
    KCHECK_EQ(kv_kxe_string(&k, 0xffffffff, &s).err, KV_KXE_E_STRING_REF);
    KCHECK_EQ(kv_kxe_string(&k, 0x7fffffff, &s).err, KV_KXE_E_STRING_REF);
    free(copy);
}

KTEST(header_rules) {
    expect_err("magic", 4, 0x58, 1, KV_KXE_E_MAGIC);
    expect_err("major", 8, 2, 2, KV_KXE_E_HEADER);
    expect_err("abi", 12, 2, 2, KV_KXE_E_HEADER);
    expect_err("header_size", 14, 64, 2, KV_KXE_E_HEADER);
    expect_err("file_size", 32, 1, 8, KV_KXE_E_HEADER);
    expect_err("flags reserved", 16, 2, 4, KV_KXE_E_HEADER);
    expect_err("reserved", 100, 1, 1, KV_KXE_E_HEADER);
    expect_err("table off", 24, 129, 8, KV_KXE_E_TABLE);
    expect_err("table count", 20, 0, 4, KV_KXE_E_TABLE);
    expect_err("table count max", 20, 1025, 4, KV_KXE_E_TABLE);
    expect_err("table beyond file", 24, 1ull << 40, 8, KV_KXE_E_TABLE);
    /* short files */
    kv_kxe k;
    KCHECK_EQ(kv_kxe_parse(g_img, 127, &k).err, KV_KXE_E_SIZE);
    KCHECK_EQ(kv_kxe_parse(g_img, 0, &k).err, KV_KXE_E_SIZE);
    /* higher minor versions are accepted */
    rebuild(); P16(g_img, 10, 7);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_OK);
}

KTEST(section_rules) {
    size_t e = 128; /* CODE entry */
    expect_err("type unknown", e, 12, 4, KV_KXE_E_TYPE);
    expect_err("type zero", e, 0, 4, KV_KXE_E_TYPE);
    expect_err("flags W on code", e + 4, 3, 4, KV_KXE_E_FLAGS);
    expect_err("flags X bit", e + 4, 4, 4, KV_KXE_E_FLAGS);
    expect_err("flags on strings", 128 + S_STR * 32 + 4, 1, 4, KV_KXE_E_FLAGS);
    expect_err("data misaligned", e + 8, DATA_OFF2 + 1, 8, KV_KXE_E_RANGE);
    expect_err("data beyond file", e + 8, 1ull << 33, 8, KV_KXE_E_RANGE);
    expect_err("size beyond file", e + 16, 1ull << 40, 8, KV_KXE_E_RANGE);
    expect_err("data over table", e + 8, 200, 8, KV_KXE_E_OVERLAP);
    expect_err("data over header", e + 8, 128, 8, KV_KXE_E_OVERLAP);
    /* two sections sharing a range */
    rebuild(); P64(g_img, 128 + S_STR * 32 + 8, DATA_OFF2); /* STRINGS at CODE's offset */
    kv_kxe k;
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_OVERLAP);
    /* counts: second CODE section (replace STRINGS by CODE) */
    rebuild(); P32(g_img, 128 + S_STR * 32, KV_KXE_CODE);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_COUNT);
    /* no MEMORY */
    rebuild(); P32(g_img, 128 + S_MEM * 32, KV_KXE_DEBUG);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_COUNT);
    /* win_off unaligned / mem_size < size / win_off on a non-loadable section */
    expect_err("win_off unaligned", 128 + S_DATA * 32 + 24, 0x200001, 4, KV_KXE_E_RANGE);
    expect_err("mem_size < size", 128 + S_DATA * 32 + 28, 8, 4, KV_KXE_E_RANGE);
    expect_err("win_off non-loadable", 128 + S_STR * 32 + 24, 4096, 4, KV_KXE_E_RANGE);
    /* vendor sections are ignored but must be well-formed (non-loadable: flags 0, no window) */
    rebuild(); P32(g_img, 128 + S_DATA * 32, 0x40000000); P32(g_img, 128 + S_DATA * 32 + 4, 0);
    P32(g_img, 128 + S_DATA * 32 + 24, 0); P32(g_img, 128 + S_DATA * 32 + 28, 0);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_OK);
    P64(g_img, 128 + S_DATA * 32 + 16, 1ull << 40);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_RANGE);
}

KTEST(strings_rules) {
    rebuild();
    size_t s_off = (size_t)g32(g_img, 128 + S_STR * 32 + 8);
    expect_err("strings byte 0", s_off, 'x', 1, KV_KXE_E_STRINGS);
    /* last byte not NUL */
    uint8_t *copy = malloc(g_len);
    memcpy(copy, g_img, g_len);
    copy[s_off + sizeof STRS - 2] = 'x';
    kv_kxe k;
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_STRINGS);
    /* unterminated reference inside: name "open" without NUL is caught by the
     * section rule above; a reference past the section is a string error */
    rebuild();
    size_t io2 = (size_t)g32(g_img, 128 + S_IMP * 32 + 8); /* sig reference past STRINGS */
    P32(g_img, io2 + 16, 0x7ffffff0);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_STRING_REF);
    /* invalid UTF-8 in a referenced string */
    rebuild();
    size_t so = (size_t)g32(g_img, 128 + S_STR * 32 + 8) | (size_t)g32(g_img, 128 + S_STR * 32 + 12) << 32;
    g_img[so + 12] = 0xff; /* "open" -> invalid lead byte */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_UTF8);
    free(copy);
}

KTEST(placement_and_memory_rules) {
    size_t ce = 128 + S_CODE * 32, me = 128 + S_MEM * 32;
    expect_err("code win_off", ce + 24, 0x10020, 4, KV_KXE_E_RANGE); /* unaligned win_off */
    expect_err("code mem_size", ce + 28, 32, 4, KV_KXE_E_RANGE); /* mem_size < size */
    expect_err("code size not bundle", ce + 16, 33, 8, KV_KXE_E_WINDOW);
    /* MEMORY: size 63 */
    expect_err("memory size", me + 16, 63, 8, KV_KXE_E_MEMORY);
    /* heap overlapping the code: heap_off 0x10000 */
    rebuild();
    size_t mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo, 0x10000); /* heap over the code: the code section is blamed */
    kv_kxe k;
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_WINDOW);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 4, 0x400000); /* heap_initial > heap_max */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_MEMORY);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 20, 0x1000); /* stack_size < 64 KiB */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_MEMORY);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 24, 0x1000); /* stack_guard < 64 KiB */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_MEMORY);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 16, 0x1000); /* stack area too small */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_MEMORY);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 32, 0x1000); /* unaligned dyncode_off (size 0: ignored) */
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_OK);
    rebuild(); mo = (size_t)g32(g_img, 128 + S_MEM * 32 + 8);
    P32(g_img, mo + 36, 0x1000); P32(g_img, mo + 32, 0x3000); /* dyncode overlapping the heap */
    P32(g_img, mo + 36, 0x1000); P32(g_img, mo + 32, 0x100000);
    KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k).err, KV_KXE_E_MEMORY);
    /* loadable section overlapping the code */
    expect_err("data over code", 128 + S_DATA * 32 + 24, 0x10000, 4, KV_KXE_E_WINDOW);
    expect_err("data over heap", 128 + S_DATA * 32 + 24, 0x100000, 4, KV_KXE_E_WINDOW);
    /* loadable section crossing 2^32 */
    rebuild(); P32(g_img, 128 + S_DATA * 32 + 24, 0xfffff000); P32(g_img, 128 + S_DATA * 32 + 28, 0x2000);
    kv_kxe k9; KCHECK_EQ(kv_kxe_parse(g_img, g_len, &k9).err, KV_KXE_E_RANGE);
}

KTEST(table_rules) {
    size_t io = (size_t)g32(g_img, 128 + S_IMP * 32 + 8), eo = (size_t)g32(g_img, 128 + S_EXP * 32 + 8);
    size_t mo = (size_t)g32(g_img, 128 + S_MAN * 32 + 8);
    rebuild();
    io = (size_t)g32(g_img, 128 + S_IMP * 32 + 8);
    eo = (size_t)g32(g_img, 128 + S_EXP * 32 + 8);
    mo = (size_t)g32(g_img, 128 + S_MAN * 32 + 8);
    uint8_t *copy = malloc(g_len);
    memcpy(copy, g_img, g_len);
    kv_kxe k;
    P32(copy, io + 4, 12); /* entry_size */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_TABLE_FORMAT);
    memcpy(copy, g_img, g_len);
    P32(copy, io, 2); /* count */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_TABLE_FORMAT);
    memcpy(copy, g_img, g_len);
    P32(copy, io + 8 + 12, 2); /* import flags reserved bit */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_IMPORT);
    memcpy(copy, g_img, g_len);
    P32(copy, io + 8 + 12, 0x100); /* capability index 1 */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_OK);
    memcpy(copy, g_img, g_len);
    P32(copy, eo + 8 + 4, 33); /* export code_off unaligned */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_EXPORT);
    memcpy(copy, g_img, g_len);
    P32(copy, eo + 8 + 12, 8); /* export flags: entry loses the ENTRY flag */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_ENTRY_EXPORT);
    memcpy(copy, g_img, g_len);
    P32(copy, mo + 8, 3); /* manifest kind */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_MANIFEST);
    memcpy(copy, g_img, g_len);
    P16(copy, mo + 8 + 16 + 2, 1); /* metadata with REQUIRED flag */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_MANIFEST);
    memcpy(copy, g_img, g_len);
    P32(copy, 40, 5); /* entry_export out of range */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_ENTRY_EXPORT);
    memcpy(copy, g_img, g_len);
    P32(copy, eo + 8 + 12, 0); /* entry export without ENTRY flag */
    KCHECK_EQ(kv_kxe_parse(copy, g_len, &k).err, KV_KXE_E_ENTRY_EXPORT);
    free(copy);
}

/* Duplicate export names: a two-entry EXPORTS section appended to the file. */
KTEST(export_names_unique) {
    rebuild();
    size_t so = (size_t)g32(g_img, 128 + S_STR * 32 + 8);
    memcpy(g_img + so + 50, "main", 5); /* second copy of the name "main" at STRINGS+50 */
    uint8_t *big = malloc(g_len + 64);
    memcpy(big, g_img, g_len);
    size_t nx = (g_len + 7) & ~7ull; /* new EXPORTS section, 8-aligned at the end */
    P32(big, nx, 2);          /* count */
    P32(big, nx + 4, 16);     /* entry_size */
    P32(big, nx + 8, 23);     /* name "main" */
    P32(big, nx + 12, 32);    /* code_off */
    P32(big, nx + 16, 28);    /* sig */
    P32(big, nx + 20, 1);     /* ENTRY */
    P32(big, nx + 24, 50);    /* second entry: name "main" again */
    P32(big, nx + 28, 32);
    P32(big, nx + 32, 28);
    P32(big, nx + 36, 0);
    P64(big, 128 + S_EXP * 32 + 8, nx);
    P64(big, 128 + S_EXP * 32 + 16, 8 + 32);
    size_t n = nx + 8 + 32;
    P64(big, 32, n);
    kv_kxe_result r = kv_kxe_parse(big, n, &g_k);
    if (r.err != KV_KXE_E_EXPORT) fprintf(stderr, "  duplicate export names: got %s at +%llu\n", kv_kxe_err_name(r.err), (unsigned long long)r.offset);
    KCHECK_EQ(r.err, KV_KXE_E_EXPORT);
    KCHECK_EQ(r.index, 1);
    P32(big, nx + 24, 12); /* "open": distinct names pass */
    KCHECK_EQ(kv_kxe_parse(big, n, &g_k).err, KV_KXE_OK);
    free(big);
}

KTEST(signature_rules) {
    /* no SIGNATURE section but the SIGNED flag */
    expect_err("signed flag without section", 16, 1, 4, KV_KXE_E_SIGNATURE);
    /* SIGNATURE section not last / wrong size: replace DEBUG-free layout by
     * adding a SIGNATURE section in the DATA slot at the end */
    rebuild();
    /* turn the FUNCTABLE section into SIGNATURE (784 bytes: grow the file) */
    uint8_t *big = malloc(g_len + KV_KXE_SIG_SIZE + 8);
    memset(big, 0xff, g_len + KV_KXE_SIG_SIZE + 8);
    memcpy(big, g_img, g_len);
    size_t sig = (g_len + 7) & ~7ull;
    P32(big, 128 + S_FUN * 32, KV_KXE_SIGNATURE);
    P64(big, 128 + S_FUN * 32 + 8, sig);
    P64(big, 128 + S_FUN * 32 + 16, KV_KXE_SIG_SIZE);
    P32(big, 128 + S_FUN * 32 + 4, 0); P32(big, 128 + S_FUN * 32 + 24, 0); P32(big, 128 + S_FUN * 32 + 28, 0);
    P32(big, sig, KV_KXE_SIG_RSA3072);
    P32(big, sig + 4, 0); /* reserved */
    P32(big, sig + KV_KXE_SIG_E, 65537);
    P32(big, sig + KV_KXE_SIG_E + 4, 0);
    P32(big, 16, 1);  /* SIGNED */
    size_t n = sig + KV_KXE_SIG_SIZE;
    P64(big, 32, n);
    KCHECK_EQ(kv_kxe_parse(big, n, &g_k).err, KV_KXE_OK);
    char id[17];
    KCHECK_EQ(kv_kxe_publisher(&g_k, id), -1); /* well-formed, but no valid signature */
    /* wrong algorithm (1: the old Ed25519 draft) and exponent */
    P32(big, sig, 1);
    KCHECK_EQ(kv_kxe_parse(big, n, &g_k).err, KV_KXE_E_SIGNATURE);
    P32(big, sig, KV_KXE_SIG_RSA3072);
    P32(big, sig + KV_KXE_SIG_E, 3);
    KCHECK_EQ(kv_kxe_parse(big, n, &g_k).err, KV_KXE_E_SIGNATURE);
    P32(big, sig + KV_KXE_SIG_E, 65537);
    /* not last: file size grows by one page of junk */
    P64(big, 32, n + 8);
    KCHECK_EQ(kv_kxe_parse(big, n + 8, &g_k).err, KV_KXE_E_SIGNATURE);
    free(big);
}

KTEST(functable_and_debug_rules) {
    size_t fo = (size_t)g32(g_img, 128 + S_FUN * 32 + 8);
    rebuild();
    fo = (size_t)g32(g_img, 128 + S_FUN * 32 + 8);
    expect_err("functable offset", fo, 33, 4, KV_KXE_E_FUNCTABLE);
    expect_err("functable size", 128 + S_FUN * 32 + 16, 15, 8, KV_KXE_E_FUNCTABLE);
    /* DEBUG kind 0 */
    rebuild();
    uint8_t *big = malloc(g_len + 16);
    memset(big, 0xff, g_len + 16);
    memcpy(big, g_img, g_len);
    size_t dbg = (g_len + 7) & ~7ull;
    P32(big, 128 + S_DATA * 32, KV_KXE_DEBUG); /* reuse the DATA slot */
    P64(big, 128 + S_DATA * 32 + 8, dbg);
    P64(big, 128 + S_DATA * 32 + 16, 16);
    P32(big, 128 + S_DATA * 32 + 4, 0); P32(big, 128 + S_DATA * 32 + 24, 0); P32(big, 128 + S_DATA * 32 + 28, 0);
    P64(big, 32, dbg + 16);
    P32(big, dbg, 0); /* kind 0 */
    P32(big, dbg + 4, 0);
    KCHECK_EQ(kv_kxe_parse(big, dbg + 16, &g_k).err, KV_KXE_E_DEBUG);
    P32(big, dbg, 3);
    KCHECK_EQ(kv_kxe_parse(big, dbg + 16, &g_k).err, KV_KXE_OK);
    free(big);
}

/* ---- fuzz ----------------------------------------------------------------- */
static uint64_t rng_state = 0x6b7865ull;
static uint32_t rnd(void) {
    uint64_t x = rng_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    rng_state = x;
    return (uint32_t)(x * 0x2545f4914f6cdd1dull >> 32);
}

static long violations;
#define INV(c) do { if (!(c)) { violations++; if (violations < 10) fprintf(stderr, "  invariant failed: %s\n", #c); } } while (0)

static void exercise(const uint8_t *img, size_t n) {
    uint8_t *copy = malloc(n ? n : 1);
    memcpy(copy, img, n);
    kv_kxe k;
    kv_kxe_result r = kv_kxe_parse(copy, n, &k);
    kv_kxe k2;
    kv_kxe_result r2 = kv_kxe_parse(copy, n, &k2);
    INV(r.err == r2.err && r.offset == r2.offset && r.index == r2.index);
    INV(r.err >= KV_KXE_OK && r.err <= KV_KXE_E_NOMEM);
    if (r.err == KV_KXE_OK) {
        /* a parsed image must satisfy its own invariants and verify */
        INV(k.size == n && k.file == copy);
        for (uint32_t i = 0; i < k.section_count; i++) {
            kv_kxe_section s;
            kv_kxe_get_section(&k, i, &s);
            INV(s.offset + s.size <= n);
            if (i != (uint32_t)k.idx_strings && (s.type == KV_KXE_IMPORTS || s.type == KV_KXE_EXPORTS || s.type == KV_KXE_MANIFEST)) {
                for (uint32_t j = 0; j < (s.type == KV_KXE_IMPORTS ? k.n_imports : s.type == KV_KXE_EXPORTS ? k.n_exports : k.n_manifest); j++) {
                    kv_kxe_import imp; kv_kxe_export e; kv_kxe_manifest m;
                    if (s.type == KV_KXE_IMPORTS) INV(!kv_kxe_get_import(&k, j, &imp).err);
                    if (s.type == KV_KXE_EXPORTS) INV(!kv_kxe_get_export(&k, j, &e).err);
                    if (s.type == KV_KXE_MANIFEST) INV(!kv_kxe_get_manifest(&k, j, &m).err);
                }
            }
        }
        kv_result v = kv_kxe_verify_code(&k);
        INV(v.rule >= KV_OK && v.rule <= KV_R_NOMEM);
    }
    free(copy);
}

KTEST(fuzz_mutants_and_random) {
    rebuild();
    long iters = 20000;
    const char *e = getenv("KV_FUZZ_ITERS");
    if (e) iters = atol(e);
    long ok = 0, bad = 0;
    static const uint8_t dict[] = {0x00, 0x01, 0x7f, 0x80, 0xff, 0x10, 0x40, 0x41, 0x4b, 0x58, 0x45, 0x0d, 0x0a, 0x1a};
    uint8_t buf[8192];
    for (long it = 0; it < iters; it++) {
        size_t n = g_len;
        memcpy(buf, g_img, n);
        unsigned nm = 1 + rnd() % 4;
        for (unsigned m = 0; m < nm; m++) {
            switch (rnd() % 5) {
            case 0: buf[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8)); break;
            case 1: buf[rnd() % n] = dict[rnd() % sizeof dict]; break;
            case 2: buf[rnd() % n] = (uint8_t)rnd(); break;
            case 3: put(buf, rnd() % (n - 8), rnd(), 4); break;
            default: { /* copy 16 bytes from elsewhere */
                size_t a = rnd() % (n - 16), b = rnd() % (n - 16);
                memmove(buf + a, buf + b, 16);
                break;
            }
            }
        }
        /* sometimes truncate or extend with junk (the parser must cope) */
        if (rnd() % 8 == 0) n = 1 + rnd() % g_len;
        else if (rnd() % 16 == 0 && n + 64 < sizeof buf) { n += 64; }
        exercise(buf, n);
        kv_kxe k;
        ok += kv_kxe_parse(buf, n, &k).err == KV_KXE_OK;
        bad += kv_kxe_parse(buf, n, &k).err != KV_KXE_OK;
    }
    /* pure random buffers, including sizes around the header boundary */
    for (long it = 0; it < iters / 4; it++) {
        size_t n = rnd() % 300;
        for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)rnd();
        exercise(buf, n);
    }
    fprintf(stderr, "  kxe fuzz: %ld mutants accepted, %ld rejected, %ld violations\n", ok, bad, violations);
    KCHECK_EQ(violations, 0);
    KCHECK(bad > ok);
}

KTEST_MAIN()
