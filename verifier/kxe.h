/* Kestrel .kxe container parser (KST-42). TRUSTED CODE: it runs in the
 * runtime on attacker-controlled bytes (docs/spec/kxe-format.md, format 1.0).
 *
 * Strict and defensive: every field of the file is bounds-checked against the
 * actual size before it is used, integers are read byte-wise (no alignment
 * assumptions, no overflow), reserved fields must be zero, and the checks run
 * in the normative order of kxe-format.md section 6 (1-6 here; step 7, the
 * verifier on CODE, is kv_kxe_verify_code()). Nothing is copied: the parsed
 * structure points into the caller's buffer, which must stay alive.
 *
 * Errors are precise: a rule (kv_kxe_err), the file offset of the offending
 * field and, where it applies, the index of the section / entry. */
#ifndef KESTREL_KXE_H
#define KESTREL_KXE_H

#include "verifier/verifier.h"

/* Section types (kxe-format.md section 5). */
enum {
    KV_KXE_CODE = 1, KV_KXE_RODATA = 2, KV_KXE_DATA = 3, KV_KXE_STRINGS = 4,
    KV_KXE_IMPORTS = 5, KV_KXE_EXPORTS = 6, KV_KXE_MANIFEST = 7, KV_KXE_MEMORY = 8,
    KV_KXE_FUNCTABLE = 9, KV_KXE_DEBUG = 10, KV_KXE_SIGNATURE = 11,
    KV_KXE_VENDOR_MIN = 0x40000000u,
};
#define KV_KXE_SECT_R       1u
#define KV_KXE_SECT_W       2u
#define KV_KXE_HDR_SIZE     128u
#define KV_KXE_SECT_SIZE    32u
#define KV_KXE_MAX_SECTIONS 1024u
#define KV_KXE_MAX_IMPORTS  8176u
#define KV_KXE_MAX_EXPORTS  65536u
#define KV_KXE_STRINGS_MAX  (16u * 1024u * 1024u)
#define KV_KXE_PAGE         4096u
/* SIGNATURE (kxe-format.md 5.10): algorithm 2 = RSA-3072 PKCS#1 v1.5 SHA-256 */
#define KV_KXE_SIG_RSA3072  2u
#define KV_KXE_SIG_SIZE     784u /* u32 alg, u32 0, n[384] (big-endian), u32 e, u32 0, sig[384] */
#define KV_KXE_SIG_N        8u
#define KV_KXE_SIG_E        392u
#define KV_KXE_SIG_S        400u
#define KV_KXE_HDR_SIGNED   1u
#define KV_KXE_IMP_OPTIONAL 1u
#define KV_KXE_EXP_ENTRY    1u
#define KV_KXE_EXP_CALLBACK 2u
#define KV_KXE_EXP_THREAD   4u
#define KV_KXE_MAN_CAPABILITY 1u
#define KV_KXE_MAN_METADATA   2u
#define KV_KXE_MAN_REQUIRED   1u

typedef enum {
    KV_KXE_OK = 0,
    KV_KXE_E_SIZE,        /* smaller than a header */
    KV_KXE_E_MAGIC,
    KV_KXE_E_HEADER,      /* version, header size, file size, flags, reserved, abi */
    KV_KXE_E_TABLE,       /* section table offset / count / size */
    KV_KXE_E_TYPE,        /* unknown section type */
    KV_KXE_E_FLAGS,       /* section flags */
    KV_KXE_E_RANGE,       /* section data offset / size / alignment */
    KV_KXE_E_OVERLAP,     /* section data overlaps another, the header or the table */
    KV_KXE_E_COUNT,       /* sections per type */
    KV_KXE_E_STRINGS,      /* STRINGS section shape */
    KV_KXE_E_WINDOW,      /* window placement (5.1) */
    KV_KXE_E_MEMORY,       /* MEMORY section */
    KV_KXE_E_TABLE_FORMAT, /* IMPORTS / EXPORTS / MANIFEST header */
    KV_KXE_E_STRING_REF,  /* str offset outside STRINGS or not NUL-terminated */
    KV_KXE_E_UTF8,
    KV_KXE_E_IMPORT,      /* import entry */
    KV_KXE_E_EXPORT,      /* export entry (name, offset, flags, uniqueness) */
    KV_KXE_E_ENTRY_EXPORT,
    KV_KXE_E_MANIFEST,    /* manifest entry */
    KV_KXE_E_FUNCTABLE,
    KV_KXE_E_DEBUG,
    KV_KXE_E_SIGNATURE,
    KV_KXE_E_NOMEM,
} kv_kxe_err;

typedef struct kv_kxe_result {
    kv_kxe_err err;    /* KV_KXE_OK when parsed */
    uint64_t offset;  /* file offset of the offending field */
    uint32_t index;   /* section, entry or export index */
} kv_kxe_result;

typedef struct kv_kxe_section {
    uint32_t type, flags;
    uint64_t offset, size;
    uint32_t win_off, mem_size;
} kv_kxe_section;

typedef struct kv_kxe_memory {
    uint32_t heap_off, heap_initial, heap_max, stack_area_off, stack_area_size, stack_size,
             stack_guard, max_tasks, dyncode_off, dyncode_size;
} kv_kxe_memory;

typedef struct kv_kxe_import { uint32_t module, name, sig, flags; } kv_kxe_import;
typedef struct kv_kxe_export { uint32_t name, code_off, sig, flags; } kv_kxe_export;
typedef struct kv_kxe_manifest { uint16_t kind, flags; uint32_t a, b; } kv_kxe_manifest;

typedef struct kv_kxe {
    const uint8_t *file;
    size_t size;
    uint32_t section_count;
    uint64_t table_off;
    uint16_t format_minor, abi_version;
    uint32_t flags, entry_export;
    int idx_code, idx_strings, idx_imports, idx_exports, idx_manifest, idx_memory, idx_signature;
    uint32_t n_imports, n_exports, n_manifest;
    kv_kxe_memory mem;
    uint64_t code_end_win; /* window offset one past the code (page-rounded) */
} kv_kxe;

/* Parse and validate the container (kxe-format.md section 6, steps 1-6). */
kv_kxe_result kv_kxe_parse(const uint8_t *file, size_t size, kv_kxe *out);
/* Section i (0 <= i < section_count). */
void kv_kxe_get_section(const kv_kxe *k, uint32_t i, kv_kxe_section *out);
/* STRINGS offset -> NUL-terminated string inside STRINGS (or an error). */
kv_kxe_result kv_kxe_string(const kv_kxe *k, uint32_t str, const char **out);
kv_kxe_result kv_kxe_get_import(const kv_kxe *k, uint32_t i, kv_kxe_import *out);
kv_kxe_result kv_kxe_get_export(const kv_kxe *k, uint32_t i, kv_kxe_export *out);
kv_kxe_result kv_kxe_get_manifest(const kv_kxe *k, uint32_t i, kv_kxe_manifest *out);
/* CODE section pointer and size (the verifier's input). */
void kv_kxe_code(const kv_kxe *k, const uint8_t **code, size_t *size);
/* Step 7: run the verifier on CODE with the export offsets. */
kv_result kv_kxe_verify_code(const kv_kxe *k);
/* Rule names / one-line texts. */
const char *kv_kxe_err_name(kv_kxe_err e);
const char *kv_kxe_err_text(kv_kxe_err e);

/* The publisher of a parsed image (KST-46): 0 unsigned; 1 signed and the
 * signature over [0, signature section) is valid, key_id = the first 8 bytes
 * of SHA-256(modulus) as 16 hex digits (NUL-terminated); -1 signed but the
 * signature does not match (a changed program). */
int kv_kxe_publisher(const kv_kxe *k, char key_id[17]);
/* The key id of a modulus (KV_RSA_BYTES, big-endian). */
void kv_key_id(const uint8_t *modulus, char key_id[17]);

#endif
