/* Kestrel isolator: WebAssembly binary parser (KST-22). See wasm.h. */
#include "isolator/wasm.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- error reporting ----------------------------------------------------- */
static int fail(char *err, size_t errsize, size_t *err_off, size_t off, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (err && errsize) vsnprintf(err, errsize, fmt, ap);
    va_end(ap);
    if (err_off) *err_off = off;
    return 1;
}

/* ---- byte reader ----------------------------------------------------------- */
typedef struct {
    const uint8_t *p;
    size_t n, pos;
    size_t base; /* file offset of p[0], for error positions */
} rd;

static int rd_u8(rd *r, uint8_t *v)
{
    if (r->pos >= r->n) return -1;
    *v = r->p[r->pos++];
    return 0;
}

static int rd_bytes(rd *r, const uint8_t **v, size_t len)
{
    if (len > r->n - r->pos) return -1;
    *v = r->p + r->pos;
    r->pos += len;
    return 0;
}

static int rd_le(rd *r, void *dst, size_t len)
{
    const uint8_t *p;
    if (rd_bytes(r, &p, len)) return -1;
    memcpy(dst, p, len);
    return 0;
}

/* Unsigned LEB128, at most 5 bytes, value < 2^32. */
static int rd_uleb(rd *r, uint32_t *v)
{
    uint32_t result = 0;
    int shift = 0;
    for (int i = 0; i < 5; i++) {
        uint8_t b;
        if (rd_u8(r, &b)) return -1;
        result |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *v = result;
            return 0;
        }
        shift += 7;
    }
    return -2; /* too long */
}

/* Signed LEB128, 32-bit (max 5 bytes) or 64-bit (max 10 bytes), range checked. */
static int rd_sleb(rd *r, int64_t *v, int bits)
{
    int64_t result = 0;
    int shift = 0, maxlen = (bits + 6) / 7;
    for (int i = 0; i < maxlen; i++) {
        uint8_t b;
        if (rd_u8(r, &b)) return -1;
        result |= (int64_t)(b & 0x7f) << shift;
        shift += 7;
        if (!(b & 0x80)) {
            if (shift < 64 && (b & 0x40)) result |= (int64_t)(~(uint64_t)0 << shift);
            if (bits < 64) {
                uint64_t half = (uint64_t)1 << (bits - 1);
                int64_t lo = (int64_t)(0 - half), hi = (int64_t)(half - 1);
                if (result < lo || result > hi) return -2;
            } else {
                /* 10th byte may only carry the sign bits */
                if (i == 9 && (uint8_t)(b & 0x7f) > 1) return -2;
            }
            *v = result;
            return 0;
        }
    }
    return -2;
}

static char *rd_name(rd *r)
{
    uint32_t len;
    const uint8_t *p;
    if (rd_uleb(r, &len) || rd_bytes(r, &p, len)) return NULL;
    char *s = malloc((size_t)len + 1);
    if (!s) return NULL;
    memcpy(s, p, len);
    s[len] = 0;
    return s;
}

static const char *type_name(uint8_t t)
{
    switch (t) {
    case WT_I32: return "i32";
    case WT_I64: return "i64";
    case WT_F32: return "f32";
    case WT_F64: return "f64";
    case WT_FUNCREF: return "funcref";
    case WT_VOID: return "void";
    default: return "?";
    }
}

const char *wasm_type_name(wasm_type t) { return type_name((uint8_t)t); }

static bool is_valtype(uint8_t t)
{
    return t == WT_I32 || t == WT_I64 || t == WT_F32 || t == WT_F64;
}

static int parse_init_expr(rd *r, uint8_t type, uint8_t *out8, char *err, size_t es, size_t *eo, size_t off);

bool wasm_functype_equal(const wasm_functype *a, const wasm_functype *b)
{
    return a->nparams == b->nparams && a->result == b->result &&
           (a->nparams == 0 || !memcmp(a->params, b->params, a->nparams));
}

/* ---- type section --------------------------------------------------------- */
static int parse_types(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "type section: truncated count");
    m->types = calloc(count ? count : 1, sizeof(wasm_functype));
    if (!m->types) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->ntypes = count;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t form;
        size_t off = r->pos + r->base;
        uint8_t *ps = NULL;
        if (rd_u8(r, &form)) return fail(err, es, eo, off, "type %u: truncated", i);
        if (form != 0x60) return fail(err, es, eo, off, "type %u: expected form 0x60, got 0x%02x", i, form);
        uint32_t np;
        if (rd_uleb(r, &np)) return fail(err, es, eo, off, "type %u: bad param count", i);
        if (np > 1000) return fail(err, es, eo, off, "type %u: %u params (limit 1000)", i, np);
        ps = malloc(np ? np : 1);
        if (!ps) return fail(err, es, eo, off, "out of memory");
        for (uint32_t j = 0; j < np; j++) {
            uint8_t t = 0;
            if (rd_u8(r, &t) || !is_valtype(t)) {
                free(ps);
                return fail(err, es, eo, off, "type %u: bad param type 0x%02x", i, t);
            }
            ps[j] = t;
        }
        uint32_t nr;
        if (rd_uleb(r, &nr)) { free(ps); return fail(err, es, eo, off, "type %u: bad result count", i); }
        if (nr > 1) {
            free(ps);
            return fail(err, es, eo, off, "type %u: %u results (multi-value not supported)", i, nr);
        }
        uint8_t res = WT_VOID;
        if (nr) {
            uint8_t t = 0;
            if (rd_u8(r, &t) || !is_valtype(t)) {
                free(ps);
                return fail(err, es, eo, off, "type %u: bad result type 0x%02x", i, t);
            }
            res = t;
        }
        m->types[i] = (wasm_functype){ np, ps, res };
    }
    return 0;
}

/* ---- limits -------------------------------------------------------------- */
/* Flags 2/3 (shared, threads proposal) only where `shared` is given (memories);
 * a shared memory must declare a maximum. */
static int parse_limits_ex(rd *r, uint32_t *initial, uint32_t *max, bool *has_max, bool *shared, uint32_t limit,
                           char *err, size_t es, size_t *eo, size_t off, const char *what)
{
    uint8_t flags;
    if (rd_u8(r, &flags)) return fail(err, es, eo, off, "%s: truncated limits", what);
    if (flags > (shared ? 3 : 1) || flags == 2) return fail(err, es, eo, off, "%s: bad limits flags 0x%02x", what, flags);
    if (shared) *shared = flags & 2;
    flags &= 1;
    if (rd_uleb(r, initial)) return fail(err, es, eo, off, "%s: bad initial", what);
    if (*initial > limit) return fail(err, es, eo, off, "%s: initial %u exceeds %u", what, *initial, limit);
    *has_max = flags == 1;
    *max = 0;
    if (*has_max) {
        if (rd_uleb(r, max)) return fail(err, es, eo, off, "%s: bad max", what);
        if (*max < *initial) return fail(err, es, eo, off, "%s: max %u below initial %u", what, *max, *initial);
        if (*max > limit) return fail(err, es, eo, off, "%s: max %u exceeds %u", what, *max, limit);
    }
    return 0;
}

static int parse_limits(rd *r, uint32_t *initial, uint32_t *max, bool *has_max, uint32_t limit,
                        char *err, size_t es, size_t *eo, size_t off, const char *what)
{
    return parse_limits_ex(r, initial, max, has_max, NULL, limit, err, es, eo, off, what);
}

/* ---- import section -------------------------------------------------------- */
static int parse_imports(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "import section: truncated count");
    m->imports = calloc(count ? count : 1, sizeof(wasm_import));
    if (!m->imports) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nimports = count;
    uint32_t nf = 0, nt = 0, nm = 0, ng = 0;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_import *im = &m->imports[i];
        im->module = rd_name(r);
        im->name = im->module ? rd_name(r) : NULL;
        if (!im->module || !im->name)
            return fail(err, es, eo, off, "import %u: truncated module/name", i);
        uint8_t kind;
        if (rd_u8(r, &kind)) return fail(err, es, eo, off, "import %u: truncated kind", i);
        im->kind = kind;
        switch (kind) {
        case WASM_EXT_FUNC:
            if (rd_uleb(r, &im->type)) return fail(err, es, eo, off, "import %u: bad type index", i);
            if (im->type >= m->ntypes)
                return fail(err, es, eo, off, "import %u: type index %u out of range (%u types)", i, im->type, m->ntypes);
            im->index = nf++;
            break;
        case WASM_EXT_TABLE: {
            uint8_t et = 0;
            uint32_t initial = 0, max = 0;
            bool hm;
            if (rd_u8(r, &et) || et != WT_FUNCREF)
                return fail(err, es, eo, off, "import %u: unsupported table element type 0x%02x", i, et);
            if (parse_limits(r, &initial, &max, &hm, 0xffffffffu, err, es, eo, off, "imported table")) return 1;
            im->index = nt;
            im->type = initial; /* table size, for the validator */
            nt++;
            break;
        }
        case WASM_EXT_MEM:
            if (parse_limits(r, &im->index, &im->type, &im->mutable_, 65536u, err, es, eo, off, "imported memory")) return 1;
            nm++;
            break;
        case WASM_EXT_GLOBAL: {
            uint8_t gt = 0, mut = 0;
            if (rd_u8(r, &gt) || !is_valtype(gt))
                return fail(err, es, eo, off, "import %u: bad global type 0x%02x", i, gt);
            if (rd_u8(r, &mut) || mut > 1)
                return fail(err, es, eo, off, "import %u: bad global mutability %u", i, mut);
            im->gtype = (wasm_type)gt;
            im->mutable_ = mut;
            im->index = ng++;
            break;
        }
        default:
            return fail(err, es, eo, off, "import %u: bad kind %u", i, kind);
        }
    }
    if (nt > 1 || nm > 1)
        return fail(err, es, eo, r->pos + r->base, "at most one imported table and memory are supported");
    m->nimported_funcs = nf;
    return 0;
}

/* ---- function section ----------------------------------------------------- */
static int parse_funcs(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "function section: truncated count");
    m->funcs_types = calloc(count ? count : 1, sizeof(uint32_t));
    if (!m->funcs_types) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nfuncs = count;
    for (uint32_t i = 0; i < count; i++) {
        if (rd_uleb(r, &m->funcs_types[i])) return fail(err, es, eo, r->pos + r->base, "function %u: truncated type index", i);
        if (m->funcs_types[i] >= m->ntypes)
            return fail(err, es, eo, r->pos + r->base, "function %u: type index %u out of range (%u types)", i,
                        m->funcs_types[i], m->ntypes);
    }
    m->nfuncs = count;
    return 0;
}

/* ---- table / memory sections ---------------------------------------------- */
static int parse_table(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "table section: truncated count");
    if (count > 1) return fail(err, es, eo, r->pos + r->base, "at most one table is supported (%u declared)", count);
    m->tables = calloc(count ? count : 1, sizeof(wasm_table));
    if (!m->tables) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->ntables = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_table *t = &m->tables[i];
        if (rd_u8(r, (uint8_t *)&t->elem) || t->elem != WT_FUNCREF)
            return fail(err, es, eo, off, "table %u: unsupported element type 0x%02x", i, t->elem);
        if (parse_limits(r, &t->initial, &t->max, &t->has_max, 0xffffffffu, err, es, eo, off, "table")) return 1;
    }
    return 0;
}

static int parse_memory(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "memory section: truncated count");
    if (count > 1) return fail(err, es, eo, r->pos + r->base, "at most one memory is supported (%u declared)", count);
    if (count) {
        size_t off = r->pos + r->base;
        if (parse_limits_ex(r, &m->memory.initial, &m->memory.max, &m->memory.has_max, &m->memory.shared, 65536u, err, es, eo, off,
                            "memory"))
            return 1;
        m->memory.elem = WT_NONE;
        m->has_memory = true;
    }
    return 0;
}

/* ---- global section ----------------------------------------------------- */
static int parse_globals(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "global section: truncated count");
    m->globals = calloc(count ? count : 1, sizeof(wasm_global));
    if (!m->globals) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nglobals = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_global *g = &m->globals[i];
        uint8_t t = 0, mut = 0;
        if (rd_u8(r, &t) || !is_valtype(t)) return fail(err, es, eo, off, "global %u: bad type 0x%02x", i, t);
        if (rd_u8(r, &mut) || mut > 1) return fail(err, es, eo, off, "global %u: bad mutability %u", i, mut);
        g->type = (wasm_type)t;
        g->mutable_ = mut;
        if (parse_init_expr(r, t, g->init, err, es, eo, off)) return 1;
    }
    return 0;
}

/* Parse an MVP init expression: one constant of type `type` followed by end. */
static int parse_init_expr(rd *r, uint8_t type, uint8_t *out8, char *err, size_t es, size_t *eo, size_t off)
{
    uint8_t op;
    int64_t v = 0;
    if (rd_u8(r, &op)) return fail(err, es, eo, off, "init expression: truncated");
    memset(out8, 0, 8);
    switch (op) {
    case 0x41:
        if (rd_sleb(r, &v, 32)) return fail(err, es, eo, off, "init expression: bad i32.const");
        memcpy(out8, &v, 4);
        break;
    case 0x42:
        if (rd_sleb(r, &v, 64)) return fail(err, es, eo, off, "init expression: bad i64.const");
        memcpy(out8, &v, 8);
        break;
    case 0x43:
        if (rd_le(r, out8, 4)) return fail(err, es, eo, off, "init expression: truncated f32.const");
        break;
    case 0x44:
        if (rd_le(r, out8, 8)) return fail(err, es, eo, off, "init expression: truncated f64.const");
        break;
    default:
        return fail(err, es, eo, off, "init expression: unsupported opcode 0x%02x (constant expected)", op);
    }
    uint8_t end;
    if (rd_u8(r, &end)) return fail(err, es, eo, off, "init expression: missing end");
    if (end != 0x0b) return fail(err, es, eo, off, "init expression: expected end, got 0x%02x", end);
    /* type check the constant */
    switch (type) {
    case WT_I32: if (op != 0x41) return fail(err, es, eo, off, "init expression: expected i32.const"); break;
    case WT_I64: if (op != 0x42) return fail(err, es, eo, off, "init expression: expected i64.const"); break;
    case WT_F32: if (op != 0x43) return fail(err, es, eo, off, "init expression: expected f32.const"); break;
    case WT_F64: if (op != 0x44) return fail(err, es, eo, off, "init expression: expected f64.const"); break;
    default: break;
    }
    return 0;
}

/* ---- export section ----------------------------------------------------- */
static int parse_exports(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "export section: truncated count");
    m->exports = calloc(count ? count : 1, sizeof(wasm_export));
    if (!m->exports) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nexports = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_export *e = &m->exports[i];
        e->name = rd_name(r);
        if (!e->name) return fail(err, es, eo, off, "export %u: truncated name", i);
        uint8_t kind;
        if (rd_u8(r, &kind)) return fail(err, es, eo, off, "export %u: truncated kind", i);
        if (rd_uleb(r, &e->index)) return fail(err, es, eo, off, "export %u: truncated index", i);
        if (kind > WASM_EXT_GLOBAL) return fail(err, es, eo, off, "export %u: bad kind %u", i, kind);
        e->kind = kind;
    }
    return 0;
}

/* ---- start / element sections --------------------------------------------- */
static int parse_start(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    if (rd_uleb(r, &m->start)) return fail(err, es, eo, r->pos + r->base, "start section: truncated index");
    m->has_start = true;
    return 0;
}

static int parse_elem(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "element section: truncated count");
    m->elems = calloc(count ? count : 1, sizeof(wasm_elem));
    if (!m->elems) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nelems = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_elem *e = &m->elems[i];
        if (rd_uleb(r, &e->table)) return fail(err, es, eo, off, "element segment %u: truncated", i);
        if (e->table != 0) return fail(err, es, eo, off, "element segment %u: table index must be 0", i);
        uint8_t init[8];
        if (parse_init_expr(r, WT_I32, init, err, es, eo, off)) return 1;
        memcpy(&e->offset, init, 4);
        uint32_t nf;
        if (rd_uleb(r, &nf)) return fail(err, es, eo, off, "element segment %u: truncated count", i);
        e->funcs = malloc(nf ? (size_t)nf * sizeof(uint32_t) : 4);
        if (!e->funcs) return fail(err, es, eo, off, "out of memory");
        e->nfuncs = nf;
        for (uint32_t j = 0; j < nf; j++)
            if (rd_uleb(r, &e->funcs[j]))
                return fail(err, es, eo, off, "element segment %u: truncated function index", i);
    }
    return 0;
}

/* ---- code section --------------------------------------------------------- */
static int parse_code(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "code section: truncated count");
    if (count != m->nfuncs)
        return fail(err, es, eo, r->pos + r->base, "code section: %u bodies for %u declared functions", count, m->nfuncs);
    m->bodies = calloc(count ? count : 1, sizeof(wasm_func));
    if (!m->bodies) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->nbodies = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_func *f = &m->bodies[i];
        uint32_t size;
        const uint8_t *body;
        if (rd_uleb(r, &size)) return fail(err, es, eo, off, "code %u: truncated size", i);
        if (rd_bytes(r, &body, size)) return fail(err, es, eo, off, "code %u: body of %u bytes runs past the section", i, size);
        f->type = m->funcs_types[i];
        rd br = { body, size, 0, off };
        uint32_t ngroups;
        if (rd_uleb(&br, &ngroups)) return fail(err, es, eo, off, "code %u: bad local group count", i);
        uint32_t nloc = 0;
        for (uint32_t g = 0; g < ngroups; g++) {
            uint32_t n;
            uint8_t t = 0;
            if (rd_uleb(&br, &n) || rd_u8(&br, &t) || !is_valtype(t))
                return fail(err, es, eo, off, "code %u: bad local declaration", i);
            if (n > 100000 || nloc + n > 100000) return fail(err, es, eo, off, "code %u: too many locals", i);
            uint8_t *nl = realloc(f->locals, (size_t)(nloc + n) * sizeof(uint8_t));
            if (!nl) return fail(err, es, eo, off, "out of memory");
            f->locals = nl;
            memset(f->locals + nloc, t, n);
            nloc += n;
        }
        f->nlocals = nloc;
        f->body = body + br.pos;
        f->body_size = size - (uint32_t)br.pos;
        f->body_off = off + 1 + br.pos;
        if (f->body_size == 0) return fail(err, es, eo, off, "code %u: empty body", i);
        if (f->body[f->body_size - 1] != 0x0b)
            return fail(err, es, eo, off + size, "code %u: body does not end with the end opcode", i);
    }
    return 0;
}

/* ---- data section --------------------------------------------------------- */
static int parse_data(rd *r, wasm_module *m, char *err, size_t es, size_t *eo)
{
    uint32_t count;
    if (rd_uleb(r, &count)) return fail(err, es, eo, r->pos + r->base, "data section: truncated count");
    m->datas = calloc(count ? count : 1, sizeof(wasm_data));
    if (!m->datas) return fail(err, es, eo, r->pos + r->base, "out of memory");
    m->ndatas = count;
    for (uint32_t i = 0; i < count; i++) {
        size_t off = r->pos + r->base;
        wasm_data *d = &m->datas[i];
        uint32_t kind, idx = 0;
        if (rd_uleb(r, &kind)) return fail(err, es, eo, off, "data segment %u: truncated", i);
        if (kind > 2) return fail(err, es, eo, off, "data segment %u: bad kind %u", i, kind);
        if (kind == 2 && rd_uleb(r, &idx)) return fail(err, es, eo, off, "data segment %u: truncated", i);
        if (idx != 0) return fail(err, es, eo, off, "data segment %u: memory index must be 0", i);
        d->passive = kind == 1;
        if (!d->passive) {
            uint8_t init[8];
            if (parse_init_expr(r, WT_I32, init, err, es, eo, off)) return 1;
            memcpy(&d->offset, init, 4);
        }
        if (rd_uleb(r, &d->size)) return fail(err, es, eo, off, "data segment %u: bad length", i);
        if (rd_bytes(r, (const uint8_t **)&d->bytes, d->size))
            return fail(err, es, eo, off, "data segment %u: %u bytes run past the section", i, d->size);
    }
    return 0;
}

/* ---- "name" custom section --------------------------------------------- */
static int parse_name_section(const uint8_t *p, size_t n, wasm_module *m)
{
    rd r = { p, n, 0, 0 };
    while (r.pos < r.n) {
        uint8_t id;
        uint32_t size;
        if (rd_u8(&r, &id) || rd_uleb(&r, &size) || size > r.n - r.pos) break;
        const uint8_t *sub = p + r.pos;
        rd sr = { sub, size, 0, 0 };
        r.pos += size;
        if (id == 0) { /* module name */
            rd tmp = sr;
            char *nm = rd_name(&tmp);
            if (nm && !tmp.pos) m->module_name = nm; else free(nm);
        } else if (id == 1) { /* function names */
            uint32_t count;
            if (rd_uleb(&sr, &count)) continue;
            uint32_t total = m->nimported_funcs + m->nfuncs;
            if (!m->func_names) {
                m->func_names = calloc(total ? total : 1, sizeof(char *));
                if (!m->func_names) return -1;
                m->nfunc_names = total;
            }
            for (uint32_t i = 0; i < count; i++) {
                uint32_t idx;
                if (rd_uleb(&sr, &idx)) break;
                char *nm = rd_name(&sr);
                if (!nm) break;
                if (idx < m->nfunc_names) {
                    free(m->func_names[idx]);
                    m->func_names[idx] = nm;
                } else free(nm);
            }
        }
    }
    return 0;
}

/* ---- custom sections ------------------------------------------------------ */
static int parse_custom(rd *r, size_t size, wasm_module *m)
{
    size_t start = r->pos;
    char *name = rd_name(r);
    if (!name) return -1;
    bool is_name = !strcmp(name, "name");
    free(name);
    if (!is_name) return 0;
    return parse_name_section(r->p + r->pos, size - (r->pos - start), m);
}

/* ---- module --------------------------------------------------------------- */
int wasm_parse(const uint8_t *buf, size_t size, wasm_module *m, char *err, size_t errsize, size_t *err_off)
{
    memset(m, 0, sizeof *m);
    if (err && errsize) err[0] = 0;
    rd r = { buf, size, 0, 0 };
    uint8_t magic[4], version[4];
    if (size < 8) return fail(err, errsize, err_off, 0, "file too short (%zu bytes)", size);
    rd_le(&r, magic, 4);
    rd_le(&r, version, 4);
    if (memcmp(magic, "\0asm", 4)) return fail(err, errsize, err_off, 0, "bad magic (not a wasm module)");
    if (version[0] != 1 || version[1] || version[2] || version[3])
        return fail(err, errsize, err_off, 4, "unsupported wasm version %u.%u.%u.%u", version[0], version[1], version[2], version[3]);

    /* Section ids in their canonical order; 0 (custom), 12 (data count
     * hint, accepted but must be consistent) and 13 (tag) may not appear. */
    int last_id = -1;
    bool seen_code = false;
    /* data count (12) sits between element (9) and code (10) */
    static const int8_t order[13] = { 99, 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 9 };
    while (r.pos < r.n) {
        size_t off = r.pos;
        uint8_t id;
        uint32_t ssize;
        if (rd_u8(&r, &id)) return fail(err, errsize, err_off, off, "truncated section header");
        if (id > 12) return fail(err, errsize, err_off, off, "unknown section id %u", id);
        if (rd_uleb(&r, &ssize)) return fail(err, errsize, err_off, off, "section %u: bad size", id);
        if (ssize > r.n - r.pos) return fail(err, errsize, err_off, off, "section %u: %u bytes run past the end of the file", id, ssize);
        const uint8_t *data = buf + r.pos;
        rd sr = { data, ssize, 0, r.pos };
        if (id != 0) {
            if (order[id] <= last_id)
                return fail(err, errsize, err_off, off, "section %u out of order", id);
            last_id = order[id];
        }
        int rc = 0;
        switch (id) {
        case 0:
            if (parse_custom(&sr, ssize, m)) return fail(err, errsize, err_off, off, "out of memory");
            break;
        case 1: rc = parse_types(&sr, m, err, errsize, err_off); break;
        case 2: rc = parse_imports(&sr, m, err, errsize, err_off); break;
        case 3: rc = parse_funcs(&sr, m, err, errsize, err_off); break;
        case 4: rc = parse_table(&sr, m, err, errsize, err_off); break;
        case 5: rc = parse_memory(&sr, m, err, errsize, err_off); break;
        case 6: rc = parse_globals(&sr, m, err, errsize, err_off); break;
        case 7: rc = parse_exports(&sr, m, err, errsize, err_off); break;
        case 8: rc = parse_start(&sr, m, err, errsize, err_off); break;
        case 9: rc = parse_elem(&sr, m, err, errsize, err_off); break;
        case 10:
            rc = parse_code(&sr, m, err, errsize, err_off);
            seen_code = true;
            break;
        case 11: rc = parse_data(&sr, m, err, errsize, err_off); break;
        case 12:
            if (seen_code) return fail(err, errsize, err_off, off, "data count section after code section");
            { uint32_t dc; if (rd_uleb(&sr, &dc)) return fail(err, errsize, err_off, off, "data count section: truncated"); }
            break;
        }
        if (rc) return rc;
        if (sr.pos != ssize && id != 0)
            return fail(err, errsize, err_off, off, "section %u: %u trailing bytes", id, (unsigned)(ssize - sr.pos));
        r.pos += ssize;
    }
    if (m->nfuncs && !m->bodies)
        return fail(err, errsize, err_off, size, "function section without code section");
    m->buf = buf;
    m->size = size;
    return 0;
}

void wasm_module_free(wasm_module *m)
{
    if (!m) return;
    for (uint32_t i = 0; i < m->ntypes; i++) free(m->types[i].params);
    free(m->types);
    for (uint32_t i = 0; i < m->nimports; i++) {
        free(m->imports[i].module);
        free(m->imports[i].name);
    }
    free(m->imports);
    free(m->funcs_types);
    free(m->tables);
    free(m->globals);
    for (uint32_t i = 0; i < m->nexports; i++) free(m->exports[i].name);
    free(m->exports);
    for (uint32_t i = 0; i < m->nelems; i++) free(m->elems[i].funcs);
    free(m->elems);
    for (uint32_t i = 0; i < m->nbodies; i++) { free(m->bodies[i].locals); free(m->bodies[i].local_uses); }
    free(m->bodies);
    free(m->datas);
    free(m->module_name);
    if (m->func_names) {
        for (uint32_t i = 0; i < m->nfunc_names; i++) free(m->func_names[i]);
        free(m->func_names);
    }
    memset(m, 0, sizeof *m);
}
