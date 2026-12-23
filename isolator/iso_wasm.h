/* Kestrel isolator: Wasm -> .kxe code generator (KST-23, first version).
 *
 * Translates a validated wasm core MVP module ahead of time into native
 * x86-64 code that follows the Isolation ABI (docs/spec/isolation-abi.md) and
 * wraps it in a .kxe container (docs/spec/kxe-format.md). The result is meant
 * to pass the verifier; nothing here is trusted.
 *
 * Code model (see iso_wasm.c for details):
 *  - every Wasm value lives in an 8-byte frame slot addressed [rsp + disp]
 *    (M3); locals first, then the operand stack; no register allocation yet;
 *  - linear memory at window offset ISO_W_HEAP, accessed as
 *    [r15 + zext(p) + disp] (M2) with guard pages trapping;
 *  - globals in a DATA section at fixed window offsets (M1);
 *  - function table as a FUNCTABLE section (bounds + type check emitted);
 *  - fuel check at every function entry and loop head, yield stubs per site,
 *    P-IB returns, runtime calls through the slot table;
 *  - a synthetic entry "$entry" initialises linear memory from the data
 *    segments, runs the start function and then `main`/`_start` if present.
 *
 * Supported: core MVP (i32/i64/f32/f64, all operators, tables of funcref,
 * one memory, mutable/immutable globals, exports, start, element and data
 * segments). Not supported yet: imported memories/tables/globals, more than
 * 6 integer or 8 float parameters, reference types, multi-value, SIMD,
 * bulk memory, sign-extension operators. */
#ifndef KESTREL_ISOLATOR_ISO_WASM_H
#define KESTREL_ISOLATOR_ISO_WASM_H

#include <stddef.h>
#include <stdint.h>

/* Window layout of a Wasm image (isolation-abi.md §3.2/§3.4). */
#define ISO_W_CODE_OFF    0x00010000u  /* code (R+X): up to 704 MiB (WebKit's programs need ~250) */
#define ISO_W_RODATA_OFF  0x2c000000u  /* constants and data segment bytes (R), 32 MiB */
#define ISO_W_DATA_OFF    0x2e000000u  /* globals, memory size (RW) */
#define ISO_W_TABLE_OFF   0x2f000000u  /* function table (R) */
#define ISO_W_STACK_OFF   0x30000000u  /* task stacks (64 MiB, below the linear memory) */
#define ISO_W_STACK_SIZE  0x04000000u
#define ISO_W_HEAP_OFF    0x40000000u  /* linear memory (W = 1 GiB; 3 GiB max) */
#define ISO_W_HEAP_MAX    0xc0000000u
#define ISO_W_STACK_DEFAULT 0x00100000u /* 1 MiB per task */
#define ISO_W_STACK_GUARD 0x00010000u   /* 64 KiB */

typedef struct iso_wasm_options {
    int verbose;      /* print the layout to stderr */
    const char *name; /* manifest name (NULL: derive from the file name) */
    int native_casts; /* call_indirect checks only that the entry exists, not
                       * its signature: C that calls through cast function
                       * pointers works as on native systems (GLib). Isolation
                       * never depends on the signature check (isolation-abi §7.7). */
    const char *map; /* write "code offset, size, name" per function here (NULL: none) */
} iso_wasm_options;

/* Compile `wasm` (size bytes) into a .kxe image. Returns 0 and a malloc'ed
 * buffer; on failure returns non-zero with a message in err. */
int iso_wasm_compile(const uint8_t *wasm, size_t size, const iso_wasm_options *opt, uint8_t **kxe, size_t *kxe_size,
                     char *err, size_t errsize);

#endif
