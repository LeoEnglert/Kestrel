/* Kestrel verifier: the rules of the Isolation ABI on top of the decoder
 * (KST-16). TRUSTED CODE, the security boundary.
 *
 * Docs/spec/isolation-abi.md is normative; the rule ids in the comments
 * refer to its sections. Structure (one linear pass over the code, bundle
 * by bundle, then one pass over the branches):
 *
 *   pass 1   decode every instruction of a bundle into ins[] (at most 32
 *            bytes, so at most 32 instructions); for instruction i check
 *            the register / rsp / memory-form rules and the patterns
 *            anchored on their LAST instruction by looking back inside
 *            ins[]: P-IB (5), FC (2), P-SP (2), M2 (2). Record per-byte
 *            flags: START, INTERIOR, FCHEAD, YIELD.
 *   pass 2   every direct branch: target is an instruction start that is
 *            not interior; backward edges only to FC heads or yield calls;
 *            the js of a fuel check targets a yield call.
 *   static   code size, bundle 0, exports.
 *
 * The verifier never executes code and never reads outside code[0..size).
 * Everything not explicitly allowed is rejected (fail closed). */
#include "verifier/verifier.h"

#include <stdlib.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

/* per-byte flags */
#define F_START    0x01u /* first byte of an instruction */
#define F_INTERIOR 0x02u /* instruction that must not be a branch target */
#define F_FCHEAD   0x04u /* `sub qword [r14],k` (a fuel check) */
#define F_YIELD    0x08u /* `call qword [r14+8]` */
#define F_JS       0x10u /* the js of a fuel check */

#define BIT(r) (1u << (r))
#define REG14_15 (BIT(KV_R14) | BIT(KV_R15))

typedef struct bundle {
    kv_insn ins[KV_BUNDLE_SIZE];
    uint32_t off[KV_BUNDLE_SIZE]; /* code offset of each instruction */
    uint32_t base;                /* code offset of the bundle */
    unsigned n;
} bundle;

static kv_result res(kv_rule r, uint32_t off) {
    kv_result x = {r, off, 0};
    return x;
}

static bool is_reg(const kv_insn *in, unsigned i, unsigned r, unsigned size) {
    const kv_operand *o = &in->ops[i];
    return i < in->nops && o->kind == KV_OPK_REG && o->rclass == KV_RC_GPR && o->reg == r &&
           (size == 0 || o->size == size);
}

/* `add rsp, r15` (64-bit, register form): the second half of P-SP. */
static bool is_add_rsp_r15(const kv_insn *in) {
    return in->op == KV_OP_ADD && in->opsize == 8 && in->nops == 2 && !(in->attr & KV_A_MEM) &&
           !(in->prefixes & KV_PFX_LOCK) && is_reg(in, 0, KV_RSP, 8) &&
           (in->ops[0].access & KV_ACC_W) && is_reg(in, 1, KV_R15, 8);
}

/* Fuel instruction `sub qword [r14], k` (k in 1..127), any encoding. */
static bool is_fuel_sub(const kv_insn *in) {
    return in->op == KV_OP_SUB && in->opsize == 8 && (in->attr & KV_A_MEM) && (in->attr & KV_A_IMM) &&
           !(in->attr & KV_A_MEM_NOACC) && !(in->prefixes & KV_PFX_LOCK) &&
           in->mem.base == KV_R14 && in->mem.index == KV_REG_NONE && in->mem.disp == 0 &&
           in->mem.size == 8 && in->imm >= 1 && in->imm <= 127 && in->gpr_write == 0;
}

static bool is_js(const kv_insn *in) { return in->op == KV_OP_JCC && in->cond == 8; }

/* `call qword [r14+8]`: the yield call Y. */
static bool is_yield_call(const kv_insn *in) {
    return in->op == KV_OP_CALL && (in->attr & KV_A_MEM) && in->mem.base == KV_R14 && in->mem.index == KV_REG_NONE && in->mem.disp == KV_TCB_FUEL_YIELD &&
           in->mem.size == 8 && !(in->prefixes & KV_PFX_LOCK);
}

/* ---- rule checks of pass 1 ------------------------------------------------ */

/* §4: an accessed memory operand must be M1..M4 (F, Y, T are handled where
 * the instruction itself is checked). prev is the preceding instruction of
 * the bundle or NULL. */
/* §4.2 pattern BT: bt/bts/btr/btc with a register bit offset and a memory
 * operand reach up to 2^60 bytes past it; accepted only as
 *   and rB, imm (0 <= imm < operand bits) ; ZEXT32 of rX ; bt* [r15+rX+d], rB
 * in one bundle: the masked offset stays inside the operand, so the access
 * is the M2 operand's own. */
static bool bit_offset_insn(const kv_insn *in) {
    return in->map == 1 && (in->opcode == 0xa3 || in->opcode == 0xab || in->opcode == 0xb3 || in->opcode == 0xbb) &&
           (in->attr & KV_A_MEM);
}

static bool bit_offset_masked(const kv_insn *in, const bundle *b, unsigned i) {
    const kv_mem *m = &in->mem;
    unsigned rb = in->ops[1].reg;
    if (m->base != KV_R15 || m->index == KV_REG_NONE || m->index == rb || i < 2) return false;
    const kv_insn *and = &b->ins[i - 2];
    return and->op == KV_OP_AND && !(and->attr & KV_A_MEM) && (and->attr & KV_A_IMM) && and->nops == 2 &&
           and->ops[0].kind == KV_OPK_REG && and->ops[0].rclass == KV_RC_GPR && and->ops[0].reg == rb &&
           and->opsize >= in->opsize && and->imm >= 0 && and->imm < 8 * in->opsize;
}

static kv_rule mem_form(const kv_insn *in, const bundle *b, unsigned i) {
    const kv_mem *m = &in->mem;
    if (bit_offset_insn(in) && !bit_offset_masked(in, b, i)) return KV_R_MEM_FORM;
    if (m->base == KV_R15 && m->index == KV_REG_NONE) return KV_OK;          /* M1 */
    if (m->base == KV_R15) {                                                 /* M2 */
        if (m->scale != 1) return KV_R_MEM_FORM;
        if (i == 0) return KV_R_M2_ZEXT;
        const kv_insn *p = &b->ins[i - 1];
        if (!(p->attr & KV_A_ZEXT32) || p->ops[0].reg != m->index) return KV_R_M2_ZEXT;
        return KV_OK;
    }
    if (m->base == KV_RSP && m->index == KV_REG_NONE) return KV_OK;          /* M3 */
    if (m->base == KV_REG_RIP && m->index == KV_REG_NONE) return KV_OK;      /* M4 */
    return KV_R_MEM_FORM; /* absolute, other bases, r14 (unless F/Y/T below) */
}

/* §7.3: P-IB anchored on its last instruction i (the indirect branch):
 *   sub qword [r14],k ; js Y ; and eR,-32 ; add rR,r15 ; jmp/call rR
 * All five in one bundle; R not rsp/r14/r15. Returns the rule violated. */
static kv_rule check_pib(const bundle *b, unsigned i, unsigned *r_out) {
    if (i < 4) return KV_R_PIB;
    const kv_insn *sub = &b->ins[i - 4], *js = &b->ins[i - 3], *and = &b->ins[i - 2],
                  *add = &b->ins[i - 1], *br = &b->ins[i];
    unsigned r = br->ops[0].reg;
    if (r == KV_RSP || r == KV_R14 || r == KV_R15) return KV_R_PIB;
    if (!is_fuel_sub(sub) || !is_js(js) ||
        !(and->op == KV_OP_AND && and->opsize == 4 && !(and->attr & KV_A_MEM) &&
          and->imm == -32 && (and->attr & KV_A_ZEXT32) && and->ops[0].reg == r) ||
        !(add->op == KV_OP_ADD && add->opsize == 8 && !(add->attr & KV_A_MEM) && add->nops == 2 &&
          is_reg(add, 0, r, 8) && is_reg(add, 1, KV_R15, 8)) ||
        !(br->op == KV_OP_JMP || br->op == KV_OP_CALL))
        return KV_R_PIB;
    *r_out = r;
    return KV_OK;
}

/* The instruction at i writes rsp: allowed only for push/pop (not of rsp),
 * call and the second half of P-SP (§5). */
static kv_rule check_rsp_write(const bundle *b, unsigned i) {
    const kv_insn *in = &b->ins[i];
    if (in->op == KV_OP_PUSH || in->op == KV_OP_CALL) return KV_OK;
    if ((in->attr & KV_A_ZEXT32) && in->ops[0].reg == KV_RSP) return KV_OK; /* P-SP head */
    if (in->op == KV_OP_POP)
        return is_reg(in, 0, KV_RSP, 0) ? KV_R_RSP_WRITE : KV_OK;
    if (is_add_rsp_r15(in)) { /* P-SP, anchored on its second instruction */
        if (i == 0) return KV_R_RSP_WRITE;
        const kv_insn *p = &b->ins[i - 1];
        if (!(p->attr & KV_A_ZEXT32) || p->ops[0].reg != KV_RSP) return KV_R_RSP_WRITE;
        return KV_OK;
    }
    return KV_R_RSP_WRITE;
}

/* §4.1 / §5: a 32-bit write of esp must be rebased immediately (P-SP, anchored
 * on its first instruction: the following instruction must exist in the bundle
 * and be `add rsp, r15`). */
static kv_rule check_psp_head(const bundle *b, unsigned i, bool last) {
    if (last || !is_add_rsp_r15(&b->ins[i + 1])) return KV_R_PSP;
    return KV_OK;
}

/* §7.2: bundle 0 = `call qword ptr [r15]` + 29 x CC. */
static kv_result check_bundle0(const uint8_t *code) {
    if (code[0] != 0x41 || code[1] != 0xff || code[2] != 0x17) return res(KV_R_BUNDLE0, 0);
    for (unsigned i = 3; i < KV_BUNDLE_SIZE; i++)
        if (code[i] != 0xcc) return res(KV_R_BUNDLE0, i);
    return res(KV_OK, 0);
}

static const char *const rule_name[] = {
    "KV_OK", "KV_R_DECODE", "KV_R_BUNDLE_CROSS", "KV_R_BUNDLE0", "KV_R_MEM_FORM", "KV_R_PREFIX",
    "KV_R_M2_ZEXT", "KV_R_RSP_WRITE", "KV_R_PSP", "KV_R_REG_WRITE", "KV_R_RET", "KV_R_INDIRECT",
    "KV_R_PIB", "KV_R_FUEL", "KV_R_YIELD_FORM", "KV_R_SLOT_CALL", "KV_R_THREAD_PTR",
    "KV_R_BRANCH_TARGET", "KV_R_BACKWARD", "KV_R_JS_TARGET", "KV_R_CODE_SIZE", "KV_R_EXPORT",
    "KV_R_NOMEM", "KV_R_CONTAINER",
};

static const char *const rule_text[] = {
    "accepted",
    "instruction is not in the allowlist (isolation-abi 9)",
    "instruction crosses a 32-byte bundle boundary (7.2)",
    "bundle 0 must be 41 ff 17 followed by 29 bytes cc (7.2)",
    "memory operand must be [r15+d], [r15+rX*1+d], [rsp+d] or [rip+d] (4)",
    "no segment or address-size prefix on a memory access (4)",
    "index register of [r15+rX*1+d] must be written by the preceding 32-bit instruction in the bundle (4)",
    "rsp may change only through push/pop/call, <32-bit write of esp>;add rsp,r15, or returns via P-IB (5)",
    "32-bit write of esp must be followed in the bundle by add rsp, r15 (5)",
    "r14 and r15 are never written (6)",
    "ret is not allowed; returns use P-IB (7.3)",
    "indirect branches are only P-IB, call [r14+8] and call [r15+8*slot] (7.3, 8.1)",
    "indirect branch must be the end of: sub [r14],k ; js Y ; and eR,-32 ; add rR,r15 ; jmp/call rR (7.3)",
    "sub qword [r14],k must be followed by js in the same bundle (7.5)",
    "yield call must be call qword [r14+8] ending a bundle (7.5)",
    "runtime call must be call qword [r15+d], d < 64 KiB, 8-aligned, ending a bundle (8.1)",
    "thread pointer is read only by mov r64, qword [r14+32] (6)",
    "direct branch must target an instruction start of the code that is not inside a pattern (7.4)",
    "backward branches must target a fuel check or a yield call (7.4)",
    "the js of a fuel check must target a yield call (7.5)",
    "code size must be a positive multiple of 32 bytes ending at or below 1 GiB (3.2)",
    "exports must be bundle-aligned offsets inside the code (7.6)",
    "out of memory",
    "the .kxe container was rejected (verifier/kxe.h rule in the index)",
};

const char *kv_rule_name(kv_rule r) {
    return (unsigned)r < sizeof rule_name / sizeof *rule_name ? rule_name[r] : "?";
}

const char *kv_rule_text(kv_rule r) {
    return (unsigned)r < sizeof rule_text / sizeof *rule_text ? rule_text[r] : "?";
}

/* ---- pass 1 ---------------------------------------------------------------- */

/* Check instruction i of bundle b; returns KV_OK or the rule. Marks the
 * pattern membership in flags (INTERIOR / FCHEAD / YIELD / JS). */
static kv_rule check_insn(const bundle *b, unsigned i, uint8_t *flags, uint32_t bias) {
    const kv_insn *in = &b->ins[i];
    const uint32_t off = b->off[i];
    const bool last = i + 1 == b->n;
    const uint32_t end = off + in->len;

    if (in->op == KV_OP_RET) return KV_R_RET;
    if (in->gpr_write & REG14_15) return KV_R_REG_WRITE;
    /* §4: no segment or address-size prefix on any accessed memory operand,
     * whatever its base register (the r14 forms below change meaning under 67). */
    if ((in->attr & KV_A_MEM) && !(in->attr & KV_A_MEM_NOACC) &&
        (in->seg != KV_SEG_NONE || (in->prefixes & KV_PFX_ADDR32)))
        return KV_R_PREFIX;

    /* r14-relative operands: exactly F, Y or T. */
    if ((in->attr & KV_A_MEM) && !(in->attr & KV_A_MEM_NOACC) && in->mem.base == KV_R14) {
        if (is_fuel_sub(in)) {
            if (last || !is_js(&b->ins[i + 1])) return KV_R_FUEL;
            flags[off - bias] |= F_FCHEAD;
            flags[b->off[i + 1] - bias] |= F_JS;
            return KV_OK; /* the js is checked as a branch in pass 2 */
        }
        if (is_yield_call(in)) {
            if (end % KV_BUNDLE_SIZE) return KV_R_YIELD_FORM;
            flags[off - bias] |= F_YIELD;
            return KV_OK;
        }
        if (in->op == KV_OP_MOV && in->opsize == 8 && in->nops == 2 && !(in->attr & KV_A_IMM) &&
            in->mem.index == KV_REG_NONE && in->mem.disp == KV_TCB_TP && in->mem.size == 8 &&
            is_reg(in, 0, in->ops[0].reg, 8) && (in->ops[0].access & KV_ACC_W) &&
            in->ops[1].kind == KV_OPK_MEM)
            return KV_OK; /* T */
        if (in->op == KV_OP_CALL) return in->mem.disp == KV_TCB_FUEL_YIELD ? KV_R_YIELD_FORM : KV_R_MEM_FORM;
        if (in->op == KV_OP_JMP) return KV_R_INDIRECT;
        if (in->mem.disp == KV_TCB_TP) return KV_R_THREAD_PTR;
        return KV_R_MEM_FORM;
    }

    /* Branches. */
    if (in->attr & KV_A_INDIRECT) {
        if (in->attr & KV_A_MEM) { /* memory-indirect: slot call only */
            if (in->op == KV_OP_CALL && in->mem.base == KV_R15 && in->mem.index == KV_REG_NONE &&
                in->mem.disp >= 0 && in->mem.disp < (int32_t)KV_SLOT_TABLE_SIZE &&
                in->mem.disp % 8 == 0 && in->mem.size == 8) {
                if (end % KV_BUNDLE_SIZE) return KV_R_SLOT_CALL;
                return KV_OK;
            }
            return in->op == KV_OP_CALL ? KV_R_SLOT_CALL : KV_R_INDIRECT;
        }
        unsigned r;
        kv_rule bad = check_pib(b, i, &r);
        if (bad) return bad;
        for (unsigned k = i - 3; k <= i; k++) flags[b->off[k] - bias] |= F_INTERIOR;
        return KV_OK;
    }

    /* Register writes of rsp (§5): P-SP is checked first so that an
     * unrebased esp write reports the pattern it is missing. */
    if ((in->attr & KV_A_ZEXT32) && in->ops[0].reg == KV_RSP) {
        kv_rule bad = check_psp_head(b, i, last);
        if (bad) return bad;
    }
    if (in->gpr_write & BIT(KV_RSP)) {
        kv_rule bad = check_rsp_write(b, i);
        if (bad) return bad;
        if (is_add_rsp_r15(in)) flags[off - bias] |= F_INTERIOR;
    }

    /* Memory operand forms (§4). */
    if ((in->attr & KV_A_MEM) && !(in->attr & KV_A_MEM_NOACC)) {
        kv_rule bad = mem_form(in, b, i);
        if (bad) return bad;
        if (in->mem.base == KV_R15 && in->mem.index != KV_REG_NONE) flags[off - bias] |= F_INTERIOR; /* M2 */
    }
    return KV_OK;
}

/* code[] and flags[] hold the bytes from code address `bias` on (bias 0 for a
 * whole code section, the chunk's offset for kv_verify_chunk). */
static kv_result pass1(const uint8_t *code, size_t from, size_t to, uint8_t *flags, uint32_t **branches_out,
                      size_t *nbranches_out, uint32_t bias) {
    uint32_t *branches = NULL;
    size_t nb = 0, cap = 0;
    for (size_t base = from; base < to; base += KV_BUNDLE_SIZE) {
        bundle b;
        memset(&b, 0, sizeof b);
        b.base = (uint32_t)base;
        size_t pos = 0;
        while (pos < KV_BUNDLE_SIZE) {
            if (b.n == KV_BUNDLE_SIZE) { *branches_out = branches; return res(KV_R_DECODE, (uint32_t)(base + pos)); }
            kv_dec_status st = kv_decode(code + base + pos - bias, KV_BUNDLE_SIZE - pos, base + pos,
                                         &b.ins[b.n]);
            *branches_out = branches; /* every exit hands the array to the caller */
            if (st == KV_DEC_TRUNCATED) return res(KV_R_BUNDLE_CROSS, (uint32_t)(base + pos));
            if (st != KV_DEC_OK) return res(KV_R_DECODE, (uint32_t)(base + pos));
            kv_insn *in = &b.ins[b.n];
            b.off[b.n] = (uint32_t)(base + pos);
            flags[base + pos - bias] |= F_START;
            if (in->attr & KV_A_REL) {
                if (nb == cap) {
                    cap = cap ? cap * 2 : 256;
                    uint32_t *n = realloc(branches, cap * sizeof *n);
                    if (!n) { *branches_out = branches; return res(KV_R_NOMEM, 0); }
                    branches = n;
                    *branches_out = branches;
                }
                branches[nb++] = (uint32_t)(base + pos);
            }
            b.n++;
            pos += in->len;
        }
        if (base == 0) continue; /* bundle 0 is fixed by its bytes (check_bundle0) */
        for (unsigned i = 0; i < b.n; i++) {
            kv_rule bad = check_insn(&b, i, flags, bias);
            if (bad) { *branches_out = branches; return res(bad, b.off[i]); }
        }
    }
    *branches_out = branches;
    *nbranches_out = nb;
    return res(KV_OK, 0);
}

/* ---- pass 2 ---------------------------------------------------------------- */

static kv_result pass2(const uint8_t *code, size_t size, const uint8_t *flags,
                       const uint32_t *branches, size_t nb) {
    for (size_t k = 0; k < nb; k++) {
        uint32_t off = branches[k];
        kv_insn in;
        if (kv_decode(code + off, KV_BUNDLE_SIZE - (off % KV_BUNDLE_SIZE), off, &in) != KV_DEC_OK)
            return res(KV_R_DECODE, off); /* cannot happen after pass 1 */
        uint64_t t = in.target;
        if (t >= size || !(flags[t] & F_START) || (flags[t] & F_INTERIOR))
            return res(KV_R_BRANCH_TARGET, off);
        if (flags[off] & F_JS) {
            if (!(flags[t] & F_YIELD)) return res(KV_R_JS_TARGET, off);
        } else if (t <= off && !((flags[t] & F_FCHEAD) || (flags[t] & F_YIELD))) {
            return res(KV_R_BACKWARD, off);
        }
    }
    return res(KV_OK, 0);
}

/* Big programs (WebKit: 275 MB of code) are checked on every core: pass 1
 * in bundle-aligned parts (each bundle writes only its own flags), then
 * pass 2 over each part's branches. The answer is the one a single pass
 * gives: the first failing part's first failure. */
typedef struct {
    const uint8_t *code;
    size_t size, from, to;
    uint8_t *flags;
    uint32_t *branches;
    size_t nb;
    kv_result r;
} part;

static void *part_pass1(void *p)
{
    part *t = p;
    t->r = pass1(t->code, t->from, t->to, t->flags, &t->branches, &t->nb, 0);
    return NULL;
}

static void *part_pass2(void *p)
{
    part *t = p;
    t->r = pass2(t->code, t->size, t->flags, t->branches, t->nb);
    return NULL;
}

#define MAX_PARTS 16
static kv_result verify_parallel(const uint8_t *code, size_t size, uint8_t *flags)
{
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    size_t n = size < (4u << 20) || cpus < 2 ? 1 : (size_t)(cpus < MAX_PARTS ? cpus : MAX_PARTS);
    part parts[MAX_PARTS];
    pthread_t th[MAX_PARTS];
    bool started[MAX_PARTS] = {0};
    size_t bundles = size / KV_BUNDLE_SIZE;
    for (size_t i = 0; i < n; i++)
        parts[i] = (part){code, size, bundles * i / n * KV_BUNDLE_SIZE, bundles * (i + 1) / n * KV_BUNDLE_SIZE, flags, NULL, 0, {KV_OK, 0, 0}};
    kv_result r = res(KV_OK, 0);
    for (int pass = 1; pass <= 2 && r.rule == KV_OK; pass++) {
        for (size_t i = 1; i < n; i++)
            started[i] = !pthread_create(&th[i], NULL, pass == 1 ? part_pass1 : part_pass2, &parts[i]);
        for (size_t i = 0; i < n; i++)
            if (i == 0 || !started[i]) (pass == 1 ? part_pass1 : part_pass2)(&parts[i]);
        for (size_t i = 1; i < n; i++)
            if (started[i]) pthread_join(th[i], NULL);
        for (size_t i = 0; i < n; i++)
            if (parts[i].r.rule != KV_OK) { r = parts[i].r; break; }
    }
    for (size_t i = 0; i < n; i++) free(parts[i].branches);
    return r;
}

kv_result kv_verify_code(const uint8_t *code, size_t size, const uint32_t *exports, size_t nexports) {
    if (size == 0 || size % KV_BUNDLE_SIZE || size > KV_CODE_MAX)
        return res(KV_R_CODE_SIZE, 0);
    for (size_t i = 0; i < nexports; i++) {
        if (exports[i] % KV_BUNDLE_SIZE || exports[i] >= size) {
            kv_result x = {KV_R_EXPORT, exports[i], (uint32_t)i};
            return x;
        }
    }
    uint8_t *flags = calloc(size, 1);
    if (!flags) return res(KV_R_NOMEM, 0);
    kv_result r = check_bundle0(code);
    if (r.rule == KV_OK) r = verify_parallel(code, size, flags);
    free(flags);
    return r;
}

/* ---- dynamic code (isolation-abi.md §12) ------------------------------------ */

/* Is `t` (a code address outside the chunk) a fuel check or a yield call in
 * verified code? Bundle starts are instruction starts, so the bundle decodes
 * from its first byte. */
static bool outside_is_fc_or_y(const uint8_t *bundle_bytes, uint32_t t)
{
    kv_insn a, b;
    if (kv_decode(bundle_bytes, KV_BUNDLE_SIZE, t, &a) != KV_DEC_OK) return false;
    if (is_yield_call(&a)) return (t + a.len) % KV_BUNDLE_SIZE == 0;
    if (!is_fuel_sub(&a) || a.len >= KV_BUNDLE_SIZE) return false;
    return kv_decode(bundle_bytes + a.len, KV_BUNDLE_SIZE - a.len, t + a.len, &b) == KV_DEC_OK && is_js(&b);
}

kv_result kv_verify_chunk(const uint8_t *chunk, size_t size, uint32_t at, kv_outside_fn outside, void *ctx)
{
    if (size == 0 || size % KV_BUNDLE_SIZE || at % KV_BUNDLE_SIZE || at == 0 ||
        (uint64_t)at + size > KV_CODE_MAX)
        return res(KV_R_CODE_SIZE, at);
    uint8_t *flags = calloc(size, 1);
    if (!flags) return res(KV_R_NOMEM, at);
    uint32_t *br = NULL;
    size_t nb = 0;
    kv_result r = pass1(chunk, at, at + size, flags, &br, &nb, at);
    for (size_t k = 0; r.rule == KV_OK && k < nb; k++) {
        uint32_t off = br[k];
        kv_insn in;
        if (kv_decode(chunk + (off - at), KV_BUNDLE_SIZE - (off % KV_BUNDLE_SIZE), off, &in) != KV_DEC_OK) {
            r = res(KV_R_DECODE, off);
            break;
        }
        uint64_t t = in.target;
        if (t >= at && t < at + size) { /* inside: the rules of pass 2 */
            uint8_t f = flags[t - at];
            if (!(f & F_START) || (f & F_INTERIOR)) r = res(KV_R_BRANCH_TARGET, off);
            else if (flags[off - at] & F_JS) { if (!(f & F_YIELD)) r = res(KV_R_JS_TARGET, off); }
            else if (t <= off && !(f & (F_FCHEAD | F_YIELD))) r = res(KV_R_BACKWARD, off);
            continue;
        }
        /* outside: a bundle start of verified code (static or installed) */
        const uint8_t *bytes = NULL;
        if (t % KV_BUNDLE_SIZE || t > UINT32_MAX || !(bytes = outside(ctx, (uint32_t)t))) {
            r = res(KV_R_BRANCH_TARGET, off);
            continue;
        }
        if (flags[off - at] & F_JS) { if (!outside_is_fc_or_y(bytes, (uint32_t)t)) r = res(KV_R_JS_TARGET, off); }
        else if (t <= off && !outside_is_fc_or_y(bytes, (uint32_t)t)) r = res(KV_R_BACKWARD, off);
    }
    free(br);
    free(flags);
    return r;
}
