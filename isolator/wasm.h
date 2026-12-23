/* Kestrel isolator: WebAssembly binary parser + validator (KST-22).
 *
 * Parses a wasm core MVP (1.0) module: value types i32/i64/f32/f64, function
 * types, imports, functions, tables, memory, globals, exports, start, element
 * segments, code and data segments. Produces a `wasm_module` whose sections
 * are decoded and structurally checked; `wasm_validate()` then type-checks
 * every function body (the validation algorithm of the spec: operand stack,
 * control frames, unreachable-code polymorphism).
 *
 * Everything here is UNTRUSTED (ADR-0002): it only has to be correct for
 * correct modules and must never crash on malformed input. Errors carry the
 * byte offset of the offending item. */
#ifndef KESTREL_ISOLATOR_WASM_H
#define KESTREL_ISOLATOR_WASM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- types -------------------------------------------------------------- */
typedef enum {
    WT_NONE = 0,
    WT_I32 = 0x7f,     /* 127 */
    WT_I64 = 0x7e,     /* 126 */
    WT_F32 = 0x7d,     /* 125 */
    WT_F64 = 0x7c,     /* 124 */
    WT_FUNCREF = 0x70, /* 112: table element type (MVP has no ref instructions) */
    WT_VOID = 0x40,    /* empty block type / absent result */
} wasm_type;

/* External kind bytes (import/export). */
enum { WASM_EXT_FUNC = 0, WASM_EXT_TABLE = 1, WASM_EXT_MEM = 2, WASM_EXT_GLOBAL = 3 };

typedef struct wasm_functype {
    uint32_t nparams;
    uint8_t *params; /* WT_I32..WT_F64, nparams entries */
    uint8_t result;  /* WT_I32..WT_F64 or WT_VOID */
} wasm_functype;

typedef struct wasm_import {
    char *module;
    char *name;
    uint8_t kind;    /* WASM_EXT_* */
    uint32_t type;   /* func: type index; table/memory: unused */
    uint32_t index;  /* index in the func / table / memory / global space */
    wasm_type gtype; /* global: value type */
    bool mutable_;
} wasm_import;

typedef struct wasm_global {
    wasm_type type;
    bool mutable_;
    uint8_t init[8]; /* init expression value, little-endian, padded with zeros */
} wasm_global;

typedef struct wasm_table {
    wasm_type elem;  /* WT_FUNCREF */
    uint32_t initial, max;
    bool has_max;
    bool shared;     /* memory only: shared (threads proposal; needs a max) */
} wasm_table;

typedef struct wasm_export {
    char *name;
    uint8_t kind;   /* WASM_EXT_* */
    uint32_t index; /* function index for WASM_EXT_FUNC */
} wasm_export;

typedef struct wasm_elem {
    uint32_t table; /* always 0 in the MVP */
    uint32_t offset; /* i32 const */
    uint32_t *funcs;
    uint32_t nfuncs;
} wasm_elem;

typedef struct wasm_data {
    uint32_t offset;
    uint8_t *bytes;
    uint32_t size;
    bool passive;    /* copied only by memory.init (bulk memory) */
} wasm_data;

typedef struct wasm_func {
    uint32_t type;        /* type index */
    uint32_t nlocals;     /* declared locals (excluding params) */
    uint8_t *locals;      /* local types, nlocals entries (NULL if none) */
    const uint8_t *body;  /* expression bytes (points into the module buffer) */
    uint32_t body_size;
    const uint8_t *local_types; /* same as locals but valid even if NULL */
    uint32_t body_off;    /* file offset of the expression */
    uint32_t max_stack;   /* operand-stack height reached in the body (validator) */
    uint32_t frame_locals; /* params + locals (validator) */
    uint32_t *local_uses;  /* per local: uses, weighted 8x per enclosing loop (validator; for register choice) */
    bool validated;
} wasm_func;

typedef struct wasm_module {
    const uint8_t *buf;
    size_t size;

    wasm_functype *types;
    uint32_t ntypes;

    wasm_import *imports;
    uint32_t nimports;
    uint32_t nimported_funcs;

    uint32_t *funcs_types;    /* defined function i -> type index */
    uint32_t nfuncs;         /* defined functions */

    wasm_table *tables;
    uint32_t ntables;

    bool has_memory;
    wasm_table memory;       /* limits; elem unused */

    wasm_global *globals;
    uint32_t nglobals;

    wasm_export *exports;
    uint32_t nexports;

    bool has_start;
    uint32_t start;

    wasm_elem *elems;
    uint32_t nelems;

    wasm_func *bodies;        /* defined functions, same order as funcs_types */
    uint32_t nbodies;

    wasm_data *datas;
    uint32_t ndatas;

    /* "name" custom section (optional): module name and function names, all
     * functions including imports. func_names[i] is NULL when unnamed. */
    char *module_name;
    char **func_names;   /* NULL, or nfunc_names entries */
    uint32_t nfunc_names;
    /* Index of the first defined (non-imported) function in the function
     * index space = nimported_funcs. */
} wasm_module;

/* Parse `size` bytes of a wasm module. Returns 0 on success. On failure
 * returns an errno-like non-zero value (see WASM_E_* below) and fills `err`
 * with a message and `err_off` with the byte offset of the error. */
int wasm_parse(const uint8_t *buf, size_t size, wasm_module *m, char *err, size_t errsize, size_t *err_off);
void wasm_module_free(wasm_module *m);

/* Type-check every function body. Also fills wasm_func.max_stack and
 * frame_locals. Same error convention as wasm_parse(). */
int wasm_validate(wasm_module *m, char *err, size_t errsize, size_t *err_off);

/* Human-readable name of a value type (static string; never NULL). */
const char *wasm_type_name(wasm_type t);

/* Structural equality of two function types. */
bool wasm_functype_equal(const wasm_functype *a, const wasm_functype *b);

#endif
