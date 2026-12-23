/* Tests for the isolator's Wasm parser and validator (KST-22). */
#include "ktest.h"
#include "isolator/wasm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- byte builder ----------------------------------------------------- */
#define CAP 4096
typedef struct {
    uint8_t b[CAP];
    size_t n;
} buf;

static void put(buf *b, const void *p, size_t n) { memcpy(b->b + b->n, p, n); b->n += n; }
static void u8(buf *b, unsigned v) { uint8_t x = (uint8_t)v; put(b, &x, 1); }
static void leb(buf *b, uint32_t v) { do { uint8_t x = v & 0x7f; v >>= 7; if (v) x |= 0x80; u8(b, x); } while (v); }
static void hdr(buf *b) { put(b, "\0asm\x01\0\0\0", 8); }

static int parse(const uint8_t *p, size_t n, wasm_module *m, char *err, size_t *off)
{
    err[0] = 0;
    return wasm_parse(p, n, m, err, 256, off);
}

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

/* ---- the committed modules -------------------------------------------- */
KTEST(loop_module_parses)
{
    size_t n;
    uint8_t *d = read_file("tests/isolator/data/loop.wasm", &n);
    KCHECK(d != NULL);
    if (!d) return;
    wasm_module m;
    char err[256];
    size_t off = 0;
    int rc = wasm_parse(d, n, &m, err, sizeof err, &off);
    if (rc) fprintf(stderr, "  parse error: %s @%zu\n", err, off);
    KCHECK_EQ(rc, 0);
    if (rc) { free(d); return; }
    KCHECK_EQ(m.ntypes, 4);
    KCHECK_EQ(m.nimports, 2);
    KCHECK_EQ(m.nimported_funcs, 2);
    KCHECK_EQ(m.nfuncs, 3);
    KCHECK_EQ(m.nbodies, 3);
    KCHECK(m.has_memory && m.memory.initial == 1 && m.memory.has_max && m.memory.max == 16);
    KCHECK_EQ(m.ntables, 1);
    KCHECK(m.tables[0].initial == 2 && !m.tables[0].has_max);
    KCHECK_EQ(m.nglobals, 1);
    KCHECK(m.globals[0].mutable_ && m.globals[0].type == WT_I32);
    KCHECK_EQ(m.nexports, 2);
    KCHECK_STR(m.exports[1].name, "main");
    KCHECK_EQ(m.nelems, 1);
    KCHECK(m.elems[0].nfuncs == 1 && m.elems[0].funcs[0] == 2);
    KCHECK_EQ(m.ndatas, 1);
    KCHECK(m.datas[0].size == 25 && m.datas[0].offset == 0);
    KCHECK_STR(m.imports[0].module, "kestrel.krt");
    KCHECK_STR(m.imports[1].name, "krt_yield");
    KCHECK(!strcmp(m.imports[0].name, "krt_log") && m.imports[0].type == 0);
    KCHECK(wasm_functype_equal(&m.types[0], &m.types[0]) && !wasm_functype_equal(&m.types[0], &m.types[1]));
    KCHECK_EQ(m.types[0].nparams, 2);
    KCHECK_EQ(m.types[0].result, WT_VOID);

    /* validation: all bodies type-check; main's operand stack peaks at 3 */
    rc = wasm_validate(&m, err, sizeof err, &off);
    if (rc) fprintf(stderr, "  validate error: %s @%zu\n", err, off);
    KCHECK_EQ(rc, 0);
    KCHECK(m.bodies[0].validated);
    KCHECK_EQ(m.bodies[2].max_stack, 2); /* n%2 and the table index */
    KCHECK_EQ(m.bodies[2].frame_locals, 1);
    wasm_module_free(&m);
    free(d);
}

KTEST(empty_module)
{
    size_t n;
    uint8_t *d = read_file("tests/isolator/data/empty.wasm", &n);
    KCHECK(d != NULL);
    if (!d) return;
    wasm_module m;
    char err[256];
    size_t off;
    KCHECK_EQ(wasm_parse(d, n, &m, err, sizeof err, &off), 0);
    KCHECK_EQ(wasm_validate(&m, err, sizeof err, &off), 0);
    KCHECK_EQ(m.nfuncs, 1);
    KCHECK_EQ(m.bodies[0].max_stack, 1);
    KCHECK_EQ(m.types[0].result, WT_I32);
    wasm_module_free(&m);
    free(d);
}

/* ---- parse errors ----------------------------------------------------- */
static void sec(buf *b, unsigned id, const buf *p) { u8(b, id); leb(b, (uint32_t)p->n); put(b, p->b, p->n); }

static void expect_err(const char *what, buf *b, size_t off, const char *substr)
{
    wasm_module m;
    char err[256];
    size_t eoff = 0;
    int rc = parse(b->b, b->n, &m, err, &eoff);
    if (rc == 0) rc = wasm_validate(&m, err, sizeof err, &eoff);
    if (rc == 0) { fprintf(stderr, "  %s: accepted\n", what); ktest_failed_checks++; wasm_module_free(&m); return; }
    if (eoff != off) { fprintf(stderr, "  %s: offset %zu, expected %zu (%s)\n", what, eoff, off, err); ktest_failed_checks++; }
    if (!strstr(err, substr)) { fprintf(stderr, "  %s: message \"%s\" lacks \"%s\"\n", what, err, substr); ktest_failed_checks++; }
    wasm_module_free(&m);
}

/* A module with one function of type (params) -> (result) and the body
 * given verbatim (including the final end byte). */
static void func_module(buf *b, const uint8_t *params, unsigned np, uint8_t result, const uint8_t *body, size_t blen,
                        size_t *body_off)
{
    buf t = {{0}, 0}, f = {{0}, 0}, c = {{0}, 0};
    b->n = 0;
    leb(&t, 1);
    u8(&t, 0x60);
    leb(&t, np);
    for (unsigned i = 0; i < np; i++) u8(&t, params[i]);
    leb(&t, result == WT_VOID ? 0 : 1);
    if (result != WT_VOID) u8(&t, result);
    hdr(b);
    sec(b, 1, &t);
    leb(&f, 1);
    leb(&f, 0);
    sec(b, 3, &f);
    /* code section: id, size, count, body size, locals count -- all one byte */
    *body_off = b->n + 5;
    leb(&c, 1);
    leb(&c, (uint32_t)blen + 1); /* + the locals-count byte */
    u8(&c, 0); /* no locals */
    put(&c, body, blen);
    sec(b, 10, &c);
}

static void void_type(buf *t) { leb(t, 1); u8(t, 0x60); leb(t, 0); leb(t, 0); }

KTEST(parse_errors)
{
    buf b, t;
    char err[256];
    size_t off;
    wasm_module m;

    memset(&b, 0, sizeof b);
    KCHECK_EQ(parse(b.b, 0, &m, err, &off), 1);
    KCHECK_STR(err, "file too short (0 bytes)");
    wasm_module_free(&m);
    KCHECK_EQ(off, 0);

    memset(&b, 0, sizeof b);
    hdr(&b);
    KCHECK_EQ(parse(b.b, 7, &m, err, &off), 1); /* truncated header */
    memset(&b, 0, sizeof b);
    put(&b, "ELF\x01\0\0\0", 8);
    KCHECK_EQ(parse(b.b, 8, &m, err, &off), 1);
    KCHECK_STR(err, "bad magic (not a wasm module)");
    memset(&b, 0, sizeof b);
    put(&b, "\0asm\x02\0\0\0", 8);
    KCHECK(parse(b.b, 8, &m, err, &off) != 0);
    KCHECK_EQ(off, 4);

    /* unknown section id */
    memset(&b, 0, sizeof b);
    hdr(&b);
    u8(&b, 13);
    leb(&b, 0);
    expect_err("unknown section", &b, 8, "unknown section id 13");

    /* section size beyond the file */
    memset(&b, 0, sizeof b);
    hdr(&b);
    u8(&b, 1);
    leb(&b, 100);
    expect_err("short section", &b, 8, "run past the end");

    /* section out of order: import before type */
    memset(&t, 0, sizeof t);
    leb(&t, 0);
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 2, &t);
    sec(&b, 1, &t);
    expect_err("out of order", &b, 11, "out of order");

    /* bad type form */
    memset(&t, 0, sizeof t);
    leb(&t, 1);
    u8(&t, 0x61);
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 1, &t);
    expect_err("bad form", &b, 11, "expected form 0x60");

    /* two results */
    memset(&t, 0, sizeof t);
    leb(&t, 1);
    u8(&t, 0x60);
    leb(&t, 0);
    leb(&t, 2);
    u8(&t, WT_I32);
    u8(&t, WT_I32);
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 1, &t);
    expect_err("two results", &b, 11, "multi-value");

    /* trailing bytes in a section */
    memset(&t, 0, sizeof t);
    leb(&t, 0);
    u8(&t, 0);
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 1, &t);
    expect_err("trailing bytes", &b, 8, "trailing bytes");

    /* one type [] -> []: 60 00 00 */
    memset(&t, 0, sizeof t);
    leb(&t, 1);
    u8(&t, 0x60);
    leb(&t, 0);
    leb(&t, 0);

    /* one type [] -> [] */
    memset(&t, 0, sizeof t);
    void_type(&t);

    /* code count mismatch */
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 1, &t);
    buf one = {{0}, 0};
    leb(&one, 1);
    leb(&one, 0);
    sec(&b, 3, &one);
    buf two = {{0}, 0};
    leb(&two, 2);
    sec(&b, 10, &two);
    expect_err("code count", &b, b.n, "2 bodies for 1 declared function");

    /* type index out of range */
    memset(&b, 0, sizeof b);
    hdr(&b);
    sec(&b, 1, &t);
    buf five = {{0}, 0};
    leb(&five, 1);
    leb(&five, 5);
    sec(&b, 3, &five);
    expect_err("type index", &b, b.n, "type index 5 out of range (1 types)");
}

KTEST(validate_errors)
{
    buf b;
    size_t body_off;
    uint8_t code[32];
    wasm_module m;
    char err[256];
    size_t eoff;

    /* body without the final end */
    code[0] = 0x01;
    func_module(&b, NULL, 0, WT_VOID, code, 1, &body_off);
    expect_err("body without end", &b, body_off, "does not end with the end opcode");

    /* type mismatch: i32.add on an i64 */
    code[0] = 0x20; code[1] = 0; code[2] = 0x20; code[3] = 0; code[4] = 0x6a; code[5] = 0x0b;
    uint8_t p64 = WT_I64;
    func_module(&b, &p64, 1, WT_I64, code, 6, &body_off);
    expect_err("i32.add on i64", &b, body_off + 4, "expected i32, found i64");

    /* unknown label */
    code[0] = 0x0c; code[1] = 1; code[2] = 0x0b;
    func_module(&b, NULL, 0, WT_VOID, code, 3, &body_off);
    expect_err("unknown label", &b, body_off, "unknown label 1");

    /* missing result: the end opcode closes a [] -> [i32] function */
    code[0] = 0x01; code[1] = 0x0b;
    func_module(&b, NULL, 0, WT_I32, code, 2, &body_off);
    expect_err("missing result", &b, body_off + 1, "expected i32");

    /* valid: two values, one dropped; the stack peaks at 2 */
    code[0] = 0x41; code[1] = 1; code[2] = 0x41; code[3] = 2; code[4] = 0x1a; code[5] = 0x0b;
    func_module(&b, NULL, 0, WT_I32, code, 6, &body_off);
    KCHECK_EQ(parse(b.b, b.n, &m, err, &eoff), 0);
    KCHECK_EQ(wasm_validate(&m, err, sizeof err, &eoff), 0);
    KCHECK_EQ(m.bodies[0].max_stack, 2);
    wasm_module_free(&m);

    /* two values left on the stack */
    code[4] = 0x01;
    func_module(&b, NULL, 0, WT_I32, code, 6, &body_off);
    {
        wasm_module mm; char e2[256]; size_t o2;
        KCHECK_EQ(parse(b.b, b.n, &mm, e2, &o2), 0);
        wasm_module_free(&mm);
    }
    expect_err("values left", &b, body_off + 5, "1 value(s) left");

    /* unreachable code is polymorphic at the bottom: i32.add on two unknown
     * values yields the i32 result */
    code[0] = 0x00; code[1] = 0x6a; code[2] = 0x0b;
    func_module(&b, NULL, 0, WT_I32, code, 3, &body_off);
    KCHECK_EQ(parse(b.b, b.n, &m, err, &eoff), 0);
    KCHECK_EQ(wasm_validate(&m, err, sizeof err, &eoff), 0);
    wasm_module_free(&m);

    /* call to an unknown function */
    code[0] = 0x10; code[1] = 7; code[2] = 0x0b;
    func_module(&b, NULL, 0, WT_VOID, code, 3, &body_off);
    expect_err("unknown function", &b, body_off, "unknown function 7");

    /* an opcode outside the MVP */
    code[0] = 0xfc; code[1] = 0x0c; code[2] = 0x0b; /* table.init: not supported */
    func_module(&b, NULL, 0, WT_I32, code, 3, &body_off);
    expect_err("not MVP", &b, body_off, "not supported");

    /* a memory load without a memory */
    code[0] = 0x41; code[1] = 0; code[2] = 0x28; code[3] = 2; code[4] = 0; code[5] = 0x0b;
    func_module(&b, NULL, 0, WT_I32, code, 6, &body_off);
    expect_err("load without memory", &b, body_off + 2, "without a memory");

    /* if without else but with a result */
    code[0] = 0x41; code[1] = 1; code[2] = 0x04; code[3] = 0x7f; code[4] = 0x41; code[5] = 2; code[6] = 0x0b; code[7] = 0x0b;
    func_module(&b, NULL, 0, WT_I32, code, 8, &body_off);
    expect_err("if without else", &b, body_off + 6, "needs an else branch");
}

KTEST_MAIN()
