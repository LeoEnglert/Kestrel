/* Kestrel isolator: .kxe image writer (KST-23), docs/spec/kxe-format.md v1.0.
 *
 * Collects sections and writes a well-formed container: header, 8-aligned
 * section table, 8-aligned section data, STRINGS with the empty string at
 * offset 0, IMPORTS / EXPORTS / MANIFEST entries of 16 bytes, the MEMORY
 * section. The loader (verifier/kxe.c) re-checks everything; the writer
 * only has to produce what the format demands. */
#ifndef KESTREL_ISOLATOR_ISO_KXE_H
#define KESTREL_ISOLATOR_ISO_KXE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    KXE_CODE = 1, KXE_RODATA = 2, KXE_DATA = 3, KXE_STRINGS = 4, KXE_IMPORTS = 5, KXE_EXPORTS = 6,
    KXE_MANIFEST = 7, KXE_MEMORY = 8, KXE_FUNCTABLE = 9, KXE_DEBUG = 10,
};
#define KXE_FLAG_R 1u
#define KXE_FLAG_W 2u
#define KXE_EXP_ENTRY 1u
#define KXE_EXP_CALLBACK 2u
#define KXE_EXP_THREAD_START 4u

typedef struct kxe_section {
    uint32_t type;
    uint32_t flags;      /* loadable: R | W */
    uint32_t win_off;    /* loadable: window offset (page-aligned); else 0 */
    uint32_t mem_size;   /* loadable: bytes in the window (>= size) */
    uint8_t *data;
    size_t size;
} kxe_section;

typedef struct kxe_import {
    char *module, *name, *sig; /* private copies */
    uint32_t flags;
} kxe_import;

typedef struct kxe_export {
    char *name, *sig; /* private copies */
    uint32_t code_off;
    uint32_t flags;
} kxe_export;

typedef struct kxe_manifest {
    uint16_t kind;       /* 1 CAPABILITY, 2 METADATA */
    uint16_t flags;
    char *a, *b; /* private copies */
} kxe_manifest;

typedef struct kxe_image {
    kxe_section *sections;
    size_t nsections;
    size_t cap;
    kxe_import *imports;
    size_t nimports, imp_cap;
    kxe_export *exports;
    size_t nexports, exp_cap;
    int entry_export;    /* index into exports or -1 */
    kxe_manifest *manifest;
    size_t nmanifest, man_cap;
    struct {
        uint32_t heap_off, heap_initial, heap_max;
        uint32_t stack_area_off, stack_area_size, stack_size, stack_guard, max_tasks;
        uint32_t dyncode_off, dyncode_size;
    } mem;
} kxe_image;

kxe_image *kxe_image_new(void);
void kxe_image_free(kxe_image *im);

/* Strings passed to the add functions are copied (the caller may free them).
 * All add functions return the index of the new entry or -1. */
/* Add a section (data is copied). Returns its index or -1. */
int kxe_add_section(kxe_image *im, uint32_t type, uint32_t flags, uint32_t win_off, uint32_t mem_size,
                    const uint8_t *data, size_t size);
/* The CODE section must be added first with win_off 0x10000; the writer
 * derives mem_size = size. Convenience for the fixed layout of a Wasm image. */
int kxe_set_code(kxe_image *im, const uint8_t *code, size_t size);
int kxe_add_import(kxe_image *im, const char *module, const char *name, const char *sig, uint32_t flags);
int kxe_add_export(kxe_image *im, const char *name, const char *sig, uint32_t code_off, uint32_t flags);
int kxe_add_manifest(kxe_image *im, uint16_t kind, uint16_t flags, const char *a, const char *b);

/* Serialise the image. Returns a malloc'ed buffer and its size, or NULL on
 * error (err gets a message). */
uint8_t *kxe_write(const kxe_image *im, size_t *size, char *err, size_t errsize);

#endif
