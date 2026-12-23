/* libffi for wasm32 (Kestrel, KST-198): see ffi.h. The wasm32 C ABI:
 * integers up to 32 bits and pointers are i32, 64-bit integers i64, float
 * f32, double f64; a struct with one scalar is that scalar, any other
 * struct is passed by address (a copy) and returned through a hidden first
 * argument. */
#include "ffi.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ffi_wasm_call(uint64_t key, void (*fn)(void), void *rv, const uint64_t *a);

#define T(name, sz, kind) ffi_type ffi_type_##name = { sz, sz, kind, NULL };
T(uint8, 1, FFI_TYPE_UINT8) T(sint8, 1, FFI_TYPE_SINT8) T(uint16, 2, FFI_TYPE_UINT16) T(sint16, 2, FFI_TYPE_SINT16)
T(uint32, 4, FFI_TYPE_UINT32) T(sint32, 4, FFI_TYPE_SINT32) T(uint64, 8, FFI_TYPE_UINT64) T(sint64, 8, FFI_TYPE_SINT64)
T(float, 4, FFI_TYPE_FLOAT) T(double, 8, FFI_TYPE_DOUBLE) T(longdouble, 16, FFI_TYPE_LONGDOUBLE) T(pointer, 4, FFI_TYPE_POINTER)
ffi_type ffi_type_void = { 1, 1, FFI_TYPE_VOID, NULL };

static ffi_status layout(ffi_type *t)
{
    if (t->type != FFI_TYPE_STRUCT) return FFI_OK;
    if (!t->elements) return FFI_BAD_TYPEDEF;
    size_t size = 0;
    unsigned short align = 1;
    for (ffi_type **e = t->elements; *e; e++) {
        if (layout(*e) != FFI_OK) return FFI_BAD_TYPEDEF;
        size = (size + (*e)->alignment - 1) & ~(size_t)((*e)->alignment - 1);
        size += (*e)->size;
        if ((*e)->alignment > align) align = (*e)->alignment;
    }
    t->alignment = align;
    t->size = (size + align - 1) & ~(size_t)(align - 1);
    return t->size ? FFI_OK : FFI_BAD_TYPEDEF;
}

/* a struct of exactly one scalar (also nested) is passed as that scalar */
static ffi_type *single(ffi_type *t)
{
    while (t->type == FFI_TYPE_STRUCT) {
        if (!t->elements[0] || t->elements[1]) return NULL;
        t = t->elements[0];
    }
    return t;
}

static char kind(ffi_type *t)
{
    if (t->type == FFI_TYPE_STRUCT) {
        ffi_type *s = single(t);
        return s ? kind(s) : 'S';
    }
    switch (t->type) {
    case FFI_TYPE_VOID: return 'V';
    case FFI_TYPE_FLOAT: return 'F';
    case FFI_TYPE_DOUBLE: return 'D';
    case FFI_TYPE_UINT64: case FFI_TYPE_SINT64: return 'J';
    case FFI_TYPE_LONGDOUBLE: case FFI_TYPE_COMPLEX: return 0;
    default: return 'I';
    }
}

ffi_status ffi_prep_cif(ffi_cif *cif, ffi_abi abi, unsigned nargs, ffi_type *rtype, ffi_type **atypes)
{
    if (abi != FFI_WASM32) return FFI_BAD_ABI;
    if (layout(rtype) != FFI_OK) return FFI_BAD_TYPEDEF;
    for (unsigned i = 0; i < nargs; i++)
        if (layout(atypes[i]) != FFI_OK || !kind(atypes[i]) || kind(atypes[i]) == 'V') return FFI_BAD_ARGTYPE;
    if (!kind(rtype)) return FFI_BAD_TYPEDEF;
    *cif = (ffi_cif){ abi, nargs, atypes, rtype, 0, 0 };
    return FFI_OK;
}

ffi_status ffi_prep_cif_var(ffi_cif *cif, ffi_abi abi, unsigned nfixed, unsigned ntotal, ffi_type *rtype, ffi_type **atypes)
{
    (void)nfixed; /* wasm32 varargs: the variable part goes through memory; not supported */
    if (nfixed != ntotal) return FFI_BAD_ABI;
    return ffi_prep_cif(cif, abi, ntotal, rtype, atypes);
}

static uint64_t scalar(ffi_type *t, const void *p)
{
    switch (t->type) {
    case FFI_TYPE_UINT8: return *(const uint8_t *)p;
    case FFI_TYPE_SINT8: return (uint32_t)(int32_t)*(const int8_t *)p;
    case FFI_TYPE_UINT16: return *(const uint16_t *)p;
    case FFI_TYPE_SINT16: return (uint32_t)(int32_t)*(const int16_t *)p;
    case FFI_TYPE_FLOAT: { uint32_t b; memcpy(&b, p, 4); return b; }
    case FFI_TYPE_DOUBLE: case FFI_TYPE_UINT64: case FFI_TYPE_SINT64: { uint64_t v; memcpy(&v, p, 8); return v; }
    default: return *(const uint32_t *)p;
    }
}

void ffi_call(ffi_cif *cif, void (*fn)(void), void *rvalue, void **avalue)
{
    uint64_t a[17];
    void *copies[16];
    unsigned n = 0, ncopies = 0;
    char rk = kind(cif->rtype);
    uint64_t key = 0;
    if (rk == 'S') { /* returned through a hidden first argument */
        a[n] = (uint32_t)(uintptr_t)rvalue;
        key |= (uint64_t)0 << (8 + 2 * n++);
        rk = 'V';
    }
    for (unsigned i = 0; i < cif->nargs; i++) {
        ffi_type *t = cif->arg_types[i];
        char k = kind(t);
        if (n >= 16) goto unsupported;
        if (k == 'S') { /* by address of a copy the callee may change */
            void *c = malloc(t->size);
            memcpy(c, avalue[i], t->size);
            copies[ncopies++] = c;
            a[n] = (uint32_t)(uintptr_t)c;
            k = 'I';
        } else {
            ffi_type *s = single(t);
            a[n] = scalar(s ? s : t, avalue[i]);
        }
        key |= (uint64_t)("IJFD"[0] == k ? 0 : k == 'J' ? 1 : k == 'F' ? 2 : 3) << (8 + 2 * n);
        n++;
    }
    key |= (uint64_t)n << 3 | (uint64_t)(rk == 'V' ? 0 : rk == 'I' ? 1 : rk == 'J' ? 2 : rk == 'F' ? 3 : 4);
    union { uint32_t i; uint64_t j; float f; double d; } r;
    if (!ffi_wasm_call(key, fn, &r, a)) goto unsupported;
    for (unsigned i = 0; i < ncopies; i++) free(copies[i]);
    if (!rvalue) return;
    ffi_type *rt = single(cif->rtype) ? single(cif->rtype) : cif->rtype;
    switch (rk) {
    case 'I': /* narrow integers widen to ffi_arg, as libffi does */
        switch (rt->type) {
        case FFI_TYPE_SINT8: *(ffi_sarg *)rvalue = (int8_t)r.i; break;
        case FFI_TYPE_SINT16: *(ffi_sarg *)rvalue = (int16_t)r.i; break;
        case FFI_TYPE_UINT8: *(ffi_arg *)rvalue = (uint8_t)r.i; break;
        case FFI_TYPE_UINT16: *(ffi_arg *)rvalue = (uint16_t)r.i; break;
        default: *(ffi_arg *)rvalue = r.i;
        }
        break;
    case 'J': memcpy(rvalue, &r.j, 8); break;
    case 'F': memcpy(rvalue, &r.f, 4); break;
    case 'D': memcpy(rvalue, &r.d, 8); break;
    }
    return;
unsupported:
    fprintf(stderr, "libffi (wasm32): no caller for a call with %u arguments of these kinds\n", cif->nargs);
    abort();
}

ffi_status ffi_get_struct_offsets(ffi_abi abi, ffi_type *t, size_t *offsets)
{
    if (abi != FFI_WASM32) return FFI_BAD_ABI;
    if (t->type != FFI_TYPE_STRUCT || layout(t) != FFI_OK) return FFI_BAD_TYPEDEF;
    size_t off = 0;
    for (unsigned i = 0; t->elements[i]; i++) {
        off = (off + t->elements[i]->alignment - 1) & ~(size_t)(t->elements[i]->alignment - 1);
        if (offsets) offsets[i] = off;
        off += t->elements[i]->size;
    }
    return FFI_OK;
}

void *ffi_closure_alloc(size_t size, void **code) { (void)size; if (code) *code = NULL; return NULL; }
void ffi_closure_free(void *closure) { (void)closure; }

ffi_status ffi_prep_closure_loc(ffi_closure *c, ffi_cif *cif, void (*fun)(ffi_cif *, void *, void **, void *), void *user_data, void *codeloc)
{
    (void)c, (void)cif, (void)fun, (void)user_data, (void)codeloc;
    return FFI_BAD_ABI;
}
