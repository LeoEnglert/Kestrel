/* A valid .kxe image built field by field (shared by tests/verifier/test_kxe.c
 * and test_cache.c). Buffer layout: header, section table (8 entries), data. */
#ifndef KESTREL_TEST_KXE_FIXTURE_H
#define KESTREL_TEST_KXE_FIXTURE_H

#include <stdint.h>
#include <string.h>
#include "verifier/kxe.h"


/* ---- little-endian writer into a byte buffer ---------------------------- */
static void put(uint8_t *b, size_t off, uint64_t v, int n) {
    for (int i = 0; i < n; i++) b[off + i] = (uint8_t)(v >> (8 * i));
}
#define P16(b, o, v) put(b, o, v, 2)
#define P32(b, o, v) put(b, o, v, 4)
#define P64(b, o, v) put(b, o, v, 8)
static uint32_t g32(const uint8_t *b, size_t off) { return b[off] | b[off + 1] << 8 | b[off + 2] << 16 | (uint32_t)b[off + 3] << 24; }

/* ---- the valid image ---------------------------------------------------- */

static const char STRS[] = "\0kestrel.fs\0open\0i:pii\0main\0v\0net:connect:*:443\0reason text\0name\0hello\0"
                         "1.0\0";
/* bundle 0 (RETURN landing pad, cc padding) + bundle 1 (ud2, cc padding) */
static const uint8_t CODE[64] = {
    0x41, 0xff, 0x17, [3 ... 31] = 0xcc, [32] = 0x0f, 0x0b, [34 ... 63] = 0xcc,
};

/* section table order: CODE, STRINGS, IMPORTS, EXPORTS, MANIFEST, MEMORY, DATA, FUNCTABLE */
#define S_CODE 0
#define S_STR 1
#define S_IMP 2
#define S_EXP 3
#define S_MAN 4
#define S_MEM 5
#define S_DATA 6
#define S_FUN 7
#define NSEC 8
#define DATA_OFF2 (128 + NSEC * 32)

static size_t build_valid(uint8_t *b, size_t cap) {
    memset(b, 0, cap);
    static const uint8_t magic[8] = {0x4b, 0x58, 0x45, 0x00, 0x0d, 0x0a, 0x1a, 0x0a};
    memcpy(b, magic, 8);
    P16(b, 8, 1);          /* major */
    P16(b, 10, 0);         /* minor */
    P16(b, 12, 1);         /* abi */
    P16(b, 14, 128);       /* header size */
    P32(b, 16, 0);        /* flags */
    P32(b, 20, NSEC);      /* section count */
    P64(b, 24, 128);       /* table off */
    P64(b, 32, 0);        /* file size, fixed up below */
    P32(b, 40, 0);        /* entry_export = export 0 */
    size_t strs = sizeof STRS - 1;
    size_t imports = 8 + 16, exports = 8 + 16, manifest = 8 + 2 * 16, memory = 64, data = 16, fun = 16;
    size_t off = DATA_OFF2;
    size_t o_code = off; off += sizeof CODE;
    size_t o_str = off; off += strs;
    size_t o_imp = off = (off + 7) & ~7ull; off += imports;
    size_t o_exp = off; off += exports;
    size_t o_man = off; off += manifest;
    size_t o_mem = off; off += memory;
    size_t o_data = off; off += data;
    size_t o_fun = off; off += fun;
    size_t total = off;

    P64(b, 32, total);

#define SECT(i, type, flags, o, sz, woff, memsz) do { \
        size_t e = 128 + (i) * 32; P32(b, e, type); P32(b, e + 4, flags); P64(b, e + 8, o); \
        P64(b, e + 16, sz); P32(b, e + 24, woff); P32(b, e + 28, memsz); } while (0)
    SECT(S_CODE, KV_KXE_CODE, 1, o_code, sizeof CODE, 0x10000, sizeof CODE);
    SECT(S_STR, KV_KXE_STRINGS, 0, o_str, strs, 0, 0);
    SECT(S_IMP, KV_KXE_IMPORTS, 0, o_imp, imports, 0, 0);
    SECT(S_EXP, KV_KXE_EXPORTS, 0, o_exp, exports, 0, 0);
    SECT(S_MAN, KV_KXE_MANIFEST, 0, o_man, manifest, 0, 0);
    SECT(S_MEM, KV_KXE_MEMORY, 0, o_mem, memory, 0, 0);
    SECT(S_DATA, KV_KXE_DATA, 3, o_data, data, 0x400000, data);
    SECT(S_FUN, KV_KXE_FUNCTABLE, 1, o_fun, fun, 0x410000, fun);
    memcpy(b + o_code, CODE, sizeof CODE);
    memcpy(b + o_str, STRS, strs);
    P32(b, o_imp, 1); P32(b, o_imp + 4, 16);
    P32(b, o_imp + 8, 1);      /* module "kestrel.fs" */
    P32(b, o_imp + 12, 12);    /* name "open" */
    P32(b, o_imp + 16, 17);    /* sig "i:pii" */
    P32(b, o_imp + 20, 0);
    P32(b, o_exp, 1); P32(b, o_exp + 4, 16);
    P32(b, o_exp + 8, 23);     /* name "main" */
    P32(b, o_exp + 12, 32);    /* code_off */
    P32(b, o_exp + 16, 28);    /* sig "v" */
    P32(b, o_exp + 20, 1);     /* ENTRY */
    P32(b, o_man, 2); P32(b, o_man + 4, 16);
    P16(b, o_man + 8, 1); P16(b, o_man + 10, 1); P32(b, o_man + 12, 30); P32(b, o_man + 16, 48); /* capability */
    P16(b, o_man + 24, 2); P16(b, o_man + 26, 0); P32(b, o_man + 28, 60); P32(b, o_man + 32, 65); /* metadata */
    P32(b, o_mem, 0x100000); P32(b, o_mem + 4, 0x100000); P32(b, o_mem + 8, 0x200000);
    P32(b, o_mem + 12, 0x1000000); P32(b, o_mem + 16, 0x1000000); P32(b, o_mem + 20, 0x40000);
    P32(b, o_mem + 24, 0x10000); P32(b, o_mem + 28, 0);
    P32(b, o_fun, 32); P32(b, o_fun + 4, 7); P32(b, o_fun + 8, 0xffffffff); P32(b, o_fun + 12, 0);
    return total;
}


#endif
