/* Kestrel isolator: WebAssembly validator (KST-22).
 *
 * Implements the validation algorithm of the WebAssembly spec (core MVP, no
 * reference types): an operand stack of value types, a control stack of frames
 * and polymorphic handling of unreachable code. On success every function
 * body is well typed; wasm_func.max_stack records the maximal operand stack
 * height (the code generator sizes its frame with it) and frame_locals the
 * number of locals. Module-level checks (index ranges, duplicate export names,
 * start signature, memory/table presence) run before the bodies. */
#include "isolator/wasm.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small helpers ------------------------------------------------------- */
static int msg(char *err, size_t es, size_t *eo, size_t off, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (err && es) vsnprintf(err, es, fmt, ap);
    va_end(ap);
    if (eo) *eo = off;
    return 1;
}

typedef struct v {
    wasm_module *m;
    char *err;
    size_t es, *eo;
    const wasm_func *f; /* current function */
    size_t body_off;    /* file offset of the body */

    uint8_t *stack; /* operand types; WT_NONE = bottom (unreachable) */
    size_t sp, cap, max_sp;

    struct ctrl {
        uint8_t opcode;  /* 0 = function, 2 = block, 3 = loop, 4 = if, 5 = else */
        uint8_t result;  /* block result type or WT_VOID */
        size_t height;  /* operand height when the frame was pushed */
        bool unreachable;
    } *ctrl;
    size_t csp, ccap;
    uint32_t *uses;     /* local uses, weighted by loop depth */
} v;

static int err_at(v *vp, size_t rel, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(vp->err, vp->es, fmt, ap);
    va_end(ap);
    *vp->eo = vp->body_off + rel;
    return 1;
}

static bool ensure(v *vp)
{
    if (vp->sp + 1 > vp->cap) {
        vp->cap = (vp->sp + 1) * 2 + 16;
        uint8_t *s = realloc(vp->stack, vp->cap);
        if (!s) { err_at(vp, 0, "out of memory"); return false; }
        vp->stack = s;
    }
    if (vp->csp + 1 > vp->ccap) {
        vp->ccap = vp->ccap * 2 + 16;
        struct ctrl *c = realloc(vp->ctrl, vp->ccap * sizeof(*vp->ctrl));
        if (!c) { err_at(vp, 0, "out of memory"); return false; }
        vp->ctrl = c;
    }
    return true;
}

static bool push(v *vp, uint8_t t)
{
    if (!ensure(vp)) return false;
    vp->stack[vp->sp++] = t;
    if (vp->sp > vp->max_sp) vp->max_sp = vp->sp;
    return true;
}

/* Pop one operand; WT_NONE accepts any type. Reports an error on mismatch. */
static bool pop(v *vp, uint8_t t, size_t rel)
{
    struct ctrl *c = &vp->ctrl[vp->csp - 1];
    if (vp->sp == c->height) {
        if (c->unreachable) return true;
        if (t == WT_NONE) err_at(vp, rel, "type mismatch: operand stack empty");
        else err_at(vp, rel, "type mismatch: expected %s, operand stack empty", wasm_type_name((wasm_type)t));
        return false;
    }
    uint8_t actual = vp->stack[--vp->sp];
    if (actual == WT_NONE || t == WT_NONE || actual == t) return true;
    err_at(vp, rel, "type mismatch: expected %s, found %s", wasm_type_name((wasm_type)t),
           wasm_type_name((wasm_type)actual));
    return false;
}

static bool push_ctrl(v *vp, uint8_t opcode, uint8_t result)
{
    if (!ensure(vp)) return false;
    vp->ctrl[vp->csp++] = (struct ctrl){ opcode, result, vp->sp, false };
    return true;
}

static void set_unreachable(v *vp)
{
    vp->sp = vp->ctrl[vp->csp - 1].height;
    vp->ctrl[vp->csp - 1].unreachable = true;
}

/* ---- reader over the body --------------------------------------------- */
typedef struct {
    const uint8_t *p;
    size_t n, pos;
} brd;

static int bu8(brd *r, uint8_t *val) { if (r->pos >= r->n) return -1; *val = r->p[r->pos++]; return 0; }
static int buleb(brd *r, uint32_t *val)
{
    uint32_t res = 0;
    for (int i = 0; i < 5; i++) {
        uint8_t b;
        if (bu8(r, &b)) return -1;
        res |= (uint32_t)(b & 0x7f) << (7 * i);
        if (!(b & 0x80)) { *val = res; return 0; }
    }
    return -2;
}
static int bsleb(brd *r, int64_t *val, int bits)
{
    int64_t res = 0;
    for (int i = 0; i < (bits + 6) / 7; i++) {
        uint8_t b;
        if (bu8(r, &b)) return -1;
        res |= (int64_t)((uint64_t)(b & 0x7f) << (7 * i));
        if (!(b & 0x80)) {
            int shift = 7 * (i + 1);
            if (shift < 64 && (b & 0x40)) res |= (int64_t)(~(uint64_t)0 << shift);
            *val = res;
            return 0;
        }
    }
    return -2;
}
static int bskip(brd *r, size_t len) { if (len > r->n - r->pos) return -1; r->pos += len; return 0; }

/* ---- module helpers ---------------------------------------------------- */
static uint32_t imported_count(wasm_module *m, uint8_t kind)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->nimports; i++) if (m->imports[i].kind == kind) n++;
    return n;
}

static uint32_t total_funcs(wasm_module *m) { return m->nimported_funcs + m->nfuncs; }
static bool has_table(wasm_module *m) { return m->ntables + imported_count(m, WASM_EXT_TABLE) > 0; }
static bool has_memory(wasm_module *m) { return m->has_memory || imported_count(m, WASM_EXT_MEM) > 0; }
static uint32_t initial_pages(wasm_module *m)
{
    if (m->has_memory) return m->memory.initial;
    for (uint32_t i = 0; i < m->nimports; i++)
        if (m->imports[i].kind == WASM_EXT_MEM) return m->imports[i].index;
    return 0;
}

static uint32_t func_type_index(wasm_module *m, uint32_t idx)
{
    if (idx >= m->nimported_funcs) return m->funcs_types[idx - m->nimported_funcs];
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->nimports; i++)
        if (m->imports[i].kind == WASM_EXT_FUNC && n++ == idx) return m->imports[i].type;
    return 0xffffffffu; /* unreachable: parser numbered the imported funcs */
}

static uint8_t global_type(wasm_module *m, uint32_t gi, bool *mut)
{
    uint32_t n = imported_count(m, WASM_EXT_GLOBAL);
    if (gi < n) {
        uint32_t k = 0;
        for (uint32_t i = 0; i < m->nimports; i++)
            if (m->imports[i].kind == WASM_EXT_GLOBAL && k++ == gi) {
                *mut = m->imports[i].mutable_;
                return (uint8_t)m->imports[i].gtype;
            }
    }
    *mut = m->globals[gi - n].mutable_;
    return (uint8_t)m->globals[gi - n].type;
}

/* ---- numeric operators ---------------------------------------------------
 * Returns false if `op` is not a numeric instruction. `*b` is WT_VOID for
 * unary operators (eqz, clz, ..., conversions). */
static bool num_op(uint8_t op, uint8_t *a, uint8_t *b, uint8_t *res)
{
    static const uint8_t src[25] = { WT_I64, WT_F32, WT_F32, WT_F64, WT_F64, WT_I32, WT_I32, WT_F32, WT_F32, WT_F64,
                                     WT_F64, WT_I32, WT_I32, WT_I64, WT_I64, WT_F64, WT_I32, WT_I32, WT_I64, WT_I64,
                                     WT_F32, WT_F32, WT_F64, WT_I32, WT_I64 };
    static const uint8_t dst[25] = { WT_I32, WT_I32, WT_I32, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64, WT_I64, WT_I64,
                                     WT_I64, WT_F32, WT_F32, WT_F32, WT_F32, WT_F32, WT_F64, WT_F64, WT_F64, WT_F64,
                                     WT_F64, WT_I32, WT_I64, WT_F32, WT_F64 };
    *b = WT_VOID;
    switch (op) {
    case 0x45: *a = WT_I32; *res = WT_I32; return true;                       /* i32.eqz */
    case 0x50: *a = WT_I64; *res = WT_I32; return true;                       /* i64.eqz */
    case 0x67: case 0x68: case 0x69: *a = WT_I32; *res = WT_I32; return true; /* i32.clz/ctz/popcnt */
    case 0x79: case 0x7a: case 0x7b: *a = WT_I64; *res = WT_I64; return true; /* i64.clz/ctz/popcnt */
    case 0xc0: case 0xc1: *a = WT_I32; *res = WT_I32; return true;            /* i32.extend8_s/16_s */
    case 0xc2: case 0xc3: case 0xc4: *a = WT_I64; *res = WT_I64; return true; /* i64.extend8_s/16_s/32_s */
    default: break;
    }
    if (op >= 0xa7 && op <= 0xbf) { *a = src[op - 0xa7]; *res = dst[op - 0xa7]; return true; }
    /* ranges of binary operators: [lo, hi], operand type, result type */
    static const struct { uint8_t lo, hi, t, res; } bin[] = {
        { 0x46, 0x4f, WT_I32, WT_I32 }, /* i32 comparisons */
        { 0x5b, 0x60, WT_F32, WT_I32 }, /* f32 comparisons */
        { 0x61, 0x66, WT_F64, WT_I32 }, /* f64 comparisons */
        { 0x51, 0x5a, WT_I64, WT_I32 }, /* i64 comparisons */
        { 0x6a, 0x78, WT_I32, WT_I32 }, /* i32 arithmetic */
        { 0x7c, 0x8a, WT_I64, WT_I64 }, /* i64 arithmetic */
        { 0x8b, 0x91, WT_F32, WT_F32 }, /* f32 abs .. sqrt */
        { 0x92, 0x98, WT_F32, WT_F32 }, /* f32 add .. copysign */
        { 0x99, 0x9f, WT_F64, WT_F64 }, /* f64 abs .. sqrt */
        { 0xa0, 0xa6, WT_F64, WT_F64 }, /* f64 add .. copysign */
    };
    for (size_t i = 0; i < sizeof(bin) / sizeof(bin[0]); i++)
        if (op >= bin[i].lo && op <= bin[i].hi) {
            *a = *b = bin[i].t;
            *res = bin[i].res;
            /* the first seven entries of the float ranges are unary */
            if ((op >= 0x8b && op <= 0x91) || (op >= 0x99 && op <= 0x9f)) *b = WT_VOID;
            return true;
        }
    return false;
}

/* ---- one function body -------------------------------------------------- */
static int validate_body(v *vp)
{
    wasm_module *m = vp->m;
    const wasm_func *f = vp->f;
    wasm_functype *ft = &m->types[f->type];
    uint32_t nlocals = ft->nparams + f->nlocals;
    brd r = { f->body, f->body_size, 0 };
    int rc = 1;

    vp->sp = vp->max_sp = vp->csp = 0;
    if (!push_ctrl(vp, 0, ft->result)) goto out;

    for (;;) {
        size_t rel = r.pos;
        uint8_t op;
        if (bu8(&r, &op)) { err_at(vp, rel, "truncated body"); goto out; }
        uint8_t a, b, res;
        bool handled = true;
        switch (op) {
        case 0x00: set_unreachable(vp); break;
        case 0x01: break;
        case 0x02: case 0x03: case 0x04: { /* block, loop, if */
            uint8_t bt = 0;
            if (bu8(&r, &bt)) { err_at(vp, rel, "truncated block type"); goto out; }
            if (bt != WT_VOID && bt != WT_I32 && bt != WT_I64 && bt != WT_F32 && bt != WT_F64) {
                err_at(vp, rel, "unsupported block type 0x%02x (multi-value is not supported)", bt);
                goto out;
            }
            if (op == 0x04 && !pop(vp, WT_I32, rel)) goto out;
            if (!push_ctrl(vp, op, bt)) goto out;
            break;
        }
        case 0x05: { /* else */
            struct ctrl *c = &vp->ctrl[vp->csp - 1];
            if (c->opcode != 4) { err_at(vp, rel, "else without if"); goto out; }
            if (c->result != WT_VOID && !pop(vp, c->result, rel)) goto out;
            if (vp->sp != c->height) { err_at(vp, rel, "type mismatch: values left on the stack at else"); goto out; }
            c->opcode = 5;
            c->unreachable = false;
            break;
        }
        case 0x0b: { /* end */
            struct ctrl *c = &vp->ctrl[vp->csp - 1];
            bool is_if = c->opcode == 4;
            if (c->result != WT_VOID && !pop(vp, c->result, rel)) goto out;
            if (vp->sp != c->height) {
                err_at(vp, rel, "type mismatch: %zu value(s) left on the stack at the end of a block", vp->sp - c->height);
                goto out;
            }
            res = c->result;
            vp->csp--;
            if (vp->csp == 0) {
                if (r.pos != r.n) { err_at(vp, rel, "unexpected end: instructions after the end of the function"); goto out; }
                rc = 0;
                goto out;
            }
            if (is_if && res != WT_VOID) { err_at(vp, rel, "type mismatch: if with a result needs an else branch"); goto out; }
            if (res != WT_VOID && !push(vp, res)) goto out;
            break;
        }
        case 0x0c: case 0x0d: { /* br, br_if */
            uint32_t l;
            if (buleb(&r, &l)) { err_at(vp, rel, "bad label index"); goto out; }
            if (l >= vp->csp) { err_at(vp, rel, "unknown label %u", l); goto out; }
            if (op == 0x0d && !pop(vp, WT_I32, rel)) goto out;
            struct ctrl *c = &vp->ctrl[vp->csp - 1 - l];
            if (c->opcode != 3 && c->result != WT_VOID) { /* loop labels carry no value */
                if (!pop(vp, c->result, rel)) goto out;
                if (op == 0x0d && !push(vp, c->result)) goto out;
            }
            if (op == 0x0c) set_unreachable(vp);
            break;
        }
        case 0x0e: { /* br_table */
            uint32_t n;
            if (buleb(&r, &n)) { err_at(vp, rel, "bad target count"); goto out; }
            if (n > 65536) { err_at(vp, rel, "br_table with %u targets (limit 65536)", n); goto out; }
            uint32_t *labels = malloc(((size_t)n + 1) * sizeof(uint32_t));
            if (!labels) { err_at(vp, rel, "out of memory"); goto out; }
            bool bad = false;
            for (uint32_t i = 0; i <= n; i++) bad |= buleb(&r, &labels[i]) != 0;
            if (bad) { free(labels); err_at(vp, rel, "truncated br_table"); goto out; }
            if (!pop(vp, WT_I32, rel)) { free(labels); goto out; }
            int arity = -1;
            for (uint32_t i = 0; i <= n && !bad; i++) {
                uint32_t l = labels[i];
                if (l >= vp->csp) { err_at(vp, rel, "br_table: unknown label %u", l); bad = true; break; }
                struct ctrl *c = &vp->ctrl[vp->csp - 1 - l];
                int ar = (c->opcode == 3 || c->result == WT_VOID) ? 0 : 1;
                if (arity < 0) arity = ar;
                else if (arity != ar) { err_at(vp, rel, "br_table: targets have different result arities"); bad = true; break; }
                if (ar && (!pop(vp, c->result, rel) || !push(vp, c->result))) { bad = true; break; }
            }
            free(labels);
            if (bad) goto out;
            set_unreachable(vp);
            break;
        }
        case 0x0f: /* return */
            if (ft->result != WT_VOID && !pop(vp, ft->result, rel)) goto out;
            set_unreachable(vp);
            break;
        case 0x10: { /* call */
            uint32_t fi;
            if (buleb(&r, &fi)) { err_at(vp, rel, "bad function index"); goto out; }
            if (fi >= total_funcs(m)) { err_at(vp, rel, "unknown function %u", fi); goto out; }
            wasm_functype *t = &m->types[func_type_index(m, fi)];
            for (uint32_t i = t->nparams; i-- > 0;)
                if (!pop(vp, t->params[i], rel)) goto out;
            if (t->result != WT_VOID && !push(vp, t->result)) goto out;
            break;
        }
        case 0x11: { /* call_indirect */
            uint32_t ti, tbl;
            if (buleb(&r, &ti) || buleb(&r, &tbl)) { err_at(vp, rel, "bad call_indirect operands"); goto out; }
            if (ti >= m->ntypes) { err_at(vp, rel, "unknown type %u", ti); goto out; }
            if (tbl != 0) { err_at(vp, rel, "unknown table %u", tbl); goto out; }
            if (!has_table(m)) { err_at(vp, rel, "call_indirect without a table"); goto out; }
            if (!pop(vp, WT_I32, rel)) goto out;
            wasm_functype *t = &m->types[ti];
            for (uint32_t i = t->nparams; i-- > 0;)
                if (!pop(vp, t->params[i], rel)) goto out;
            if (t->result != WT_VOID && !push(vp, t->result)) goto out;
            break;
        }
        case 0x1a: if (!pop(vp, WT_NONE, rel)) goto out; break; /* drop */
        case 0x1b: { /* select */
            if (!pop(vp, WT_I32, rel)) goto out;
            uint8_t t1 = WT_NONE, t2 = WT_NONE;
            if (vp->sp > vp->ctrl[vp->csp - 1].height) t1 = vp->stack[vp->sp - 1];
            if (!pop(vp, WT_NONE, rel)) goto out;
            if (vp->sp > vp->ctrl[vp->csp - 1].height) t2 = vp->stack[vp->sp - 1];
            if (!pop(vp, WT_NONE, rel)) goto out;
            if (t1 != WT_NONE && t2 != WT_NONE && t1 != t2) {
                err_at(vp, rel, "type mismatch: select operands differ (%s vs %s)", wasm_type_name((wasm_type)t1),
                       wasm_type_name((wasm_type)t2));
                goto out;
            }
            if (!push(vp, t1 != WT_NONE ? t1 : t2)) goto out;
            break;
        }
        case 0x20: case 0x21: case 0x22: { /* local.get/set/tee */
            uint32_t li;
            if (buleb(&r, &li)) { err_at(vp, rel, "bad local index"); goto out; }
            if (li >= nlocals) { err_at(vp, rel, "unknown local %u (%u locals)", li, nlocals); goto out; }
            uint8_t t = li < ft->nparams ? ft->params[li] : f->locals[li - ft->nparams];
            if (vp->uses) {
                unsigned loops = 0;
                for (size_t i = 0; i < vp->csp; i++) loops += vp->ctrl[i].opcode == 3;
                uint64_t w = (uint64_t)vp->uses[li] + (1ull << (3 * (loops < 6 ? loops : 6)));
                vp->uses[li] = w > UINT32_MAX ? UINT32_MAX : (uint32_t)w;
            }
            if (op == 0x20) { if (!push(vp, t)) goto out; }
            else if (!pop(vp, t, rel)) goto out;
            else if (op == 0x22 && !push(vp, t)) goto out;
            break;
        }
        case 0x23: case 0x24: { /* global.get/set */
            uint32_t gi;
            if (buleb(&r, &gi)) { err_at(vp, rel, "bad global index"); goto out; }
            if (gi >= m->nglobals + imported_count(m, WASM_EXT_GLOBAL)) { err_at(vp, rel, "unknown global %u", gi); goto out; }
            bool mut;
            uint8_t t = global_type(m, gi, &mut);
            if (op == 0x23) { if (!push(vp, t)) goto out; }
            else {
                if (!mut) { err_at(vp, rel, "global %u is immutable", gi); goto out; }
                if (!pop(vp, t, rel)) goto out;
            }
            break;
        }
        case 0x3f: case 0x40: { /* memory.size, memory.grow */
            uint8_t mi = 0;
            if (bu8(&r, &mi)) { err_at(vp, rel, "truncated memory index"); goto out; }
            if (mi != 0) { err_at(vp, rel, "unknown memory %u", mi); goto out; }
            if (!has_memory(m)) { err_at(vp, rel, "memory instruction without a memory"); goto out; }
            if (op == 0x40 && !pop(vp, WT_I32, rel)) goto out;
            if (!push(vp, WT_I32)) goto out;
            break;
        }
        case 0xfc: { /* prefixed: saturating truncation, memory.copy, memory.fill (wasm 2.0) */
            uint32_t sub;
            if (buleb(&r, &sub)) { err_at(vp, rel, "truncated 0xfc opcode"); goto out; }
            if (sub <= 7) { /* i32/i64.trunc_sat_f32/f64_s/u */
                if (!pop(vp, sub & 2 ? WT_F64 : WT_F32, rel) || !push(vp, sub >= 4 ? WT_I64 : WT_I32)) goto out;
                break;
            }
            if (sub == 10 || sub == 11) {
                uint8_t m0 = 0, m1 = 0;
                if (bu8(&r, &m0) || (sub == 10 && bu8(&r, &m1))) { err_at(vp, rel, "truncated memory index"); goto out; }
                if (m0 || m1) { err_at(vp, rel, "unknown memory"); goto out; }
                if (!has_memory(m)) { err_at(vp, rel, "memory instruction without a memory"); goto out; }
                if (!pop(vp, WT_I32, rel) || !pop(vp, WT_I32, rel) || !pop(vp, WT_I32, rel)) goto out;
                break;
            }
            if (sub == 8 || sub == 9) { /* memory.init, data.drop (bulk memory) */
                uint32_t seg;
                uint8_t m0 = 0;
                if (buleb(&r, &seg) || (sub == 8 && bu8(&r, &m0))) { err_at(vp, rel, "truncated data index"); goto out; }
                if (seg >= m->ndatas) { err_at(vp, rel, "unknown data segment %u", seg); goto out; }
                if (m0) { err_at(vp, rel, "unknown memory"); goto out; }
                if (sub == 8 && (!has_memory(m) || !pop(vp, WT_I32, rel) || !pop(vp, WT_I32, rel) || !pop(vp, WT_I32, rel))) {
                    if (!has_memory(m)) err_at(vp, rel, "memory instruction without a memory");
                    goto out;
                }
                break;
            }
            err_at(vp, rel, "unsupported opcode 0xfc %u (table operations are not supported)", sub);
            goto out;
        }
        case 0xfe: { /* threads proposal: atomic memory accesses, wait/notify, fence */
            uint32_t sub, align, offs;
            static const uint8_t at[7] = { WT_I32, WT_I64, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64 };
            static const uint8_t as[7] = { 2, 3, 0, 1, 0, 1, 2 }; /* log2 of the access size */
            if (buleb(&r, &sub)) { err_at(vp, rel, "truncated 0xfe opcode"); goto out; }
            if (sub == 3) { /* atomic.fence */
                uint8_t z;
                if (bu8(&r, &z) || z) { err_at(vp, rel, "bad atomic.fence"); goto out; }
                break;
            }
            int w = sub <= 2 ? -1 : sub >= 0x10 && sub <= 0x4e ? (int)((sub - 0x10) % 7) : -2;
            if (w == -2) { err_at(vp, rel, "unknown opcode 0xfe 0x%x", sub); goto out; }
            unsigned want = sub == 2 ? 3 : sub <= 1 ? 2 : as[w];
            if (buleb(&r, &align) || buleb(&r, &offs)) { err_at(vp, rel, "bad memory immediate"); goto out; }
            if (align != want) { err_at(vp, rel, "atomic access needs alignment 2^%u (got 2^%u)", want, align); goto out; }
            if (!has_memory(m)) { err_at(vp, rel, "memory instruction without a memory"); goto out; }
            bool ok;
            if (sub == 0) ok = pop(vp, WT_I32, rel) && pop(vp, WT_I32, rel) && push(vp, WT_I32);
            else if (sub <= 2)
                ok = pop(vp, WT_I64, rel) && pop(vp, sub == 2 ? WT_I64 : WT_I32, rel) && pop(vp, WT_I32, rel) && push(vp, WT_I32);
            else if (sub <= 0x16) ok = pop(vp, WT_I32, rel) && push(vp, at[w]);                          /* load */
            else if (sub <= 0x1d) ok = pop(vp, at[w], rel) && pop(vp, WT_I32, rel);                       /* store */
            else if (sub <= 0x47) ok = pop(vp, at[w], rel) && pop(vp, WT_I32, rel) && push(vp, at[w]);    /* rmw */
            else ok = pop(vp, at[w], rel) && pop(vp, at[w], rel) && pop(vp, WT_I32, rel) && push(vp, at[w]); /* cmpxchg */
            if (!ok) goto out;
            break;
        }
        default: handled = false; break;
        }
        if (handled) continue;

        /* loads and stores, 0x28..0x3e */
        if (op >= 0x28 && op <= 0x3e) {
            /* loads 0x28..0x35: value type and access size */
            static const uint8_t lt[14] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I32, WT_I32,
                                            WT_I64, WT_I64, WT_I64, WT_I64, WT_I64, WT_I64 };
            static const uint8_t ls[14] = { 4, 8, 4, 8, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4 };
            /* stores 0x36..0x3e */
            static const uint8_t st[9] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64 };
            static const uint8_t ss[9] = { 4, 8, 4, 8, 1, 2, 1, 2, 4 };
            uint32_t align, offs;
            bool store = op >= 0x36;
            unsigned k = store ? op - 0x36 : op - 0x28;
            uint8_t acc_sz = store ? ss[k] : ls[k];
            uint8_t vt = store ? st[k] : lt[k];
            if (buleb(&r, &align) || buleb(&r, &offs)) { err_at(vp, rel, "bad memory immediate"); goto out; }
            if (align > 3 || (1u << align) > acc_sz) {
                err_at(vp, rel, "alignment 2^%u exceeds the access size %u", align, acc_sz);
                goto out;
            }
            if (!has_memory(m)) { err_at(vp, rel, "memory instruction without a memory"); goto out; }
            if (store) {
                if (!pop(vp, vt, rel) || !pop(vp, WT_I32, rel)) goto out;
            } else {
                if (!pop(vp, WT_I32, rel) || !push(vp, vt)) goto out;
            }
            continue;
        }

        /* constants 0x41..0x44 */
        if (op >= 0x41 && op <= 0x44) {
            int64_t c;
            if (op <= 0x42 ? bsleb(&r, &c, op == 0x41 ? 32 : 64) < 0 : bskip(&r, op == 0x43 ? 4 : 8)) {
                err_at(vp, rel, "bad constant"); goto out;
            }
            static const uint8_t ct[4] = { WT_I32, WT_I64, WT_F32, WT_F64 };
            if (!push(vp, ct[op - 0x41])) goto out;
            continue;
        }

        /* numeric operators */
        if (num_op(op, &a, &b, &res)) {
            if (!pop(vp, a, rel)) goto out;
            if (b != WT_VOID && !pop(vp, b, rel)) goto out;
            if (!push(vp, res)) goto out;
            continue;
        }

        err_at(vp, rel, "unsupported opcode 0x%02x%s", op,
               op == 0xfc || op >= 0xc0 ? " (not in the wasm core MVP)" : "");
        goto out;
    }
out:
    return rc;
}

int wasm_validate(wasm_module *m, char *err, size_t errsize, size_t *err_off)
{
    if (err && errsize) err[0] = 0;
    uint32_t nfuncs = total_funcs(m), nglobals = m->nglobals + imported_count(m, WASM_EXT_GLOBAL);
    for (uint32_t i = 0; i < m->nexports; i++) {
        wasm_export *e = &m->exports[i];
        for (uint32_t j = 0; j < i; j++)
            if (!strcmp(m->exports[j].name, e->name))
                return msg(err, errsize, err_off, 0, "duplicate export name \"%s\"", e->name);
        bool ok;
        switch (e->kind) {
        case WASM_EXT_FUNC: ok = e->index < nfuncs; break;
        case WASM_EXT_TABLE: ok = e->index < has_table(m); break;
        case WASM_EXT_MEM: ok = e->index == 0 && has_memory(m); break;
        default: ok = e->index < nglobals; break;
        }
        if (!ok) return msg(err, errsize, err_off, 0, "export \"%s\": unknown %s index %u", e->name,
                            e->kind == WASM_EXT_FUNC ? "function" : e->kind == WASM_EXT_TABLE ? "table"
                            : e->kind == WASM_EXT_MEM ? "memory" : "global", e->index);
    }
    if (m->has_start) {
        if (m->start >= nfuncs) return msg(err, errsize, err_off, 0, "start: unknown function %u", m->start);
        wasm_functype *t = &m->types[func_type_index(m, m->start)];
        if (t->nparams || t->result != WT_VOID) return msg(err, errsize, err_off, 0, "start function must have type [] -> []");
    }
    if (m->nelems && !has_table(m)) return msg(err, errsize, err_off, 0, "element section without a table");
    for (uint32_t i = 0; i < m->nelems; i++)
        for (uint32_t j = 0; j < m->elems[i].nfuncs; j++)
            if (m->elems[i].funcs[j] >= nfuncs)
                return msg(err, errsize, err_off, 0, "element segment %u: unknown function %u", i, m->elems[i].funcs[j]);
    if (m->ndatas && !has_memory(m)) return msg(err, errsize, err_off, 0, "data section without a memory");
    uint64_t memsz = (uint64_t)initial_pages(m) * 65536ull;
    for (uint32_t i = 0; i < m->ndatas; i++)
        if (!m->datas[i].passive && (uint64_t)m->datas[i].offset + m->datas[i].size > memsz)
            return msg(err, errsize, err_off, 0, "data segment %u: %u bytes at %u lie beyond the initial memory of %llu bytes",
                        i, m->datas[i].size, m->datas[i].offset, (unsigned long long)memsz);
    for (uint32_t i = 0; i < m->nelems; i++)
        if ((uint64_t)m->elems[i].offset + m->elems[i].nfuncs > 0xffffffffull)
            return msg(err, errsize, err_off, 0, "element segment %u: offset %u + %u entries overflows a table", i,
                       m->elems[i].offset, m->elems[i].nfuncs);

    for (uint32_t i = 0; i < m->nfuncs; i++) {
        wasm_func *f = &m->bodies[i];
        wasm_functype *ft = &m->types[f->type];
        v vp = { 0 };
        vp.m = m; vp.err = err; vp.es = errsize; vp.eo = err_off; vp.f = f; vp.body_off = f->body_off;
        f->frame_locals = ft->nparams + f->nlocals;
        free(f->local_uses);
        vp.uses = f->local_uses = calloc(f->frame_locals ? f->frame_locals : 1, sizeof *f->local_uses);
        int rc = validate_body(&vp);
        free(vp.stack);
        free(vp.ctrl);
        if (rc) {
            char tmp[512];
            uint32_t idx = m->nimported_funcs + i;
            snprintf(tmp, sizeof tmp, "function %u%s%s: %s", idx, m->func_names && m->func_names[idx] ? " (" : "",
                     m->func_names && m->func_names[idx] ? m->func_names[idx] : "", m->func_names && m->func_names[idx] ? ")" : "");
            size_t used = strlen(tmp);
            snprintf(tmp + used, sizeof tmp - used, "%s", err);
            snprintf(err, errsize, "%s", tmp);
            return rc;
        }
        f->max_stack = (uint32_t)vp.max_sp;
        f->validated = true;
    }
    return 0;
}
