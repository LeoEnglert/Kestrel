/* Kestrel isolator: Wasm -> .kxe code generator (KST-23). See iso_wasm.h.
 *
 * Code model
 * ----------
 * Frame (after the P-SP allocation), all slots 8 bytes, addressed [rsp+d]:
 *   [rsp + 8*i]            local i (params first)
 *   [rsp + 8*(nlocals + k)] operand stack slot k (k = stack depth index)
 * The frame size is 8*(nlocals + max_stack) rounded so that rsp is 16-byte
 * aligned at call sites (System V: the runtime enters with rsp % 16 == 8).
 * Integer work registers: rax (accumulator), rcx, rdx; r11 for M2 indexes and
 * returns; r12 for indirect call targets. Floats: xmm0 (a), xmm1 (b), xmm2/3
 * scratch.
 *
 * Register locals (KST-217): the three most used integer locals of a function
 * (uses weighted by loop depth, counted by the validator) live in rbx, rbp and
 * r13 for the whole function instead of their slots: local.get/set/tee are
 * register moves, and an operation takes them as register operands. The
 * three are callee-saved between Kestrel functions: a function saves the ones
 * it uses in its frame (3 slots after the operand stack, `csave`) and
 * restores them before it returns. Around every runtime call all three go to
 * memory and come back (a register local to its own slot, any other to its
 * csave slot): the trampolines restore them anyway, but a fork child starts
 * with them zeroed and must find them in its copy of the stack.
 *
 * Control flow: every function starts with a fuel check (its bundle-aligned
 * start is the export offset); loops get one at their head (the branch target
 * of back edges); each fuel check owns a yield stub at the function's end
 * (call [r14+8] ending a bundle, then jmp back to the fuel-check head).
 * Returns pop r11 and run the P-IB; one shared yield stub per function serves
 * every P-IB on r11 (and one for r12 after indirect calls).
 */
#include "iso_wasm.h"

#include "isolator/iso_emit.h"
#include "isolator/iso_kxe.h"
#include "isolator/wasm.h"

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---- per-function state ------------------------------------------------- */
typedef struct {
    uint8_t kind; /* 0 function, 2 block, 3 loop, 4 if, 5 else */
    int end_label, else_label, head_label;
    uint32_t height;
    uint8_t result;
    bool unreachable;
} frame;

typedef struct {
    int yield_label, head_label;
} stub;

typedef struct { uint8_t kind, reg, t; uint32_t k, local; uint64_t imm; } pend_t;
#define MAX_PEND 4

typedef struct {
    iso_emitter *e;
    wasm_module *m;
    char *err;
    size_t es;
    uint32_t nlocals, max_stack, framesize;
    uint32_t depth;      /* operand stack depth */
    uint8_t *types;      /* type of operand slot k */
    frame *ctrl;
    uint32_t csp, ccap;
    int trap_label, epilogue_label, y_r11, y_r12;
    stub *stubs;
    uint32_t nstubs, scap;
    uint32_t ncode_stubs; /* count of fuel checks (statistics) */
    uint32_t func_index;  /* defined function index (bodies[]) */
    /* module-level */
    int *flabel;          /* emitter label per defined function */
    uint32_t table_size;  /* entries of table 0 (0 = no table) */
    int grow_import;      /* kxe import index of kestrel.mem.grow (-1: none) */
    int args_import;      /* kxe import index of kestrel.args.load (-1: none) */
    int copy_import, fill_import; /* kestrel.mem.copy / fill (with a memory) */
    bool used_r12;        /* a call_indirect was emitted */
    /* threads (shared memory): mutable globals live in a per-task block at the
     * thread pointer ([r14+32], set by the runtime); atomics; wait/notify */
    bool threads;
    bool native_casts;   /* call_indirect: no signature check (iso_wasm_options) */
    int wait32_import, wait64_import, notify_import; /* kestrel.thread.* (-1: none) */
    const uint32_t *seg_src; /* data segment offsets in the RODATA data area */
    uint32_t code_off;    /* start of the function in the code section */
    /* lazy top of stack: the newest integer operand may not be in its slot
     * yet but be a constant, a local's value or in a register; any other
     * emission (EMIT), label or conflicting load first writes it to its slot
     * (flush). The next operation usually takes it straight from there:
     * no store and reload through memory. */
    uint8_t *lreg;        /* per local: its register (rbx, rbp, r13) or ISO_NONE */
    uint32_t csave;       /* frame offset of the 3 callee-saved slots; 0 = none (entry code) */
    pend_t pend[4];      /* MAX_PEND */
    int npend;
    uint32_t gone;        /* slot whose pending value was taken (this opcode) */
    bool gone_read;       /* ... and was read from memory again (a bug) */
} fnctx;

enum { P_NONE, P_CONST, P_LOCAL, P_REG };
#define P_SCRATCH ISO_R10 /* free for flushes: the isolator uses it nowhere else */

#define GLOBALS_OFF ((int32_t)(ISO_W_DATA_OFF + 0))     /* globals: 8 bytes each */
#define MEMSZ_OFF ((int32_t)(ISO_W_DATA_OFF + 0x8000))    /* current linear memory size in bytes */
#define SEGLEN_OFF ((int32_t)(ISO_W_DATA_OFF + 0x8010)) /* current data segment lengths (data.drop: 0) */
#define MAX_GLOBALS 4096
#define MAX_DATAS 65536

#define EMIT_RAW(f, call) do { if ((call)) return err_msg(f, "emitter failure"); } while (0)
static int flush(fnctx *f);
static int bind_label(fnctx *f, int label) { return flush(f) || iso_label_bind(f->e, label); }
#define EMIT(f, call) do { if (flush(f) || (call)) return err_msg(f, "emitter failure"); } while (0)

static uint8_t local_type(fnctx *f, uint32_t idx)
{
    wasm_functype *ft = &f->m->types[f->m->bodies[f->func_index].type];
    if (idx < ft->nparams) return ft->params[idx];
    return f->m->bodies[f->func_index].locals[idx - ft->nparams];
}

static uint32_t imported_count(wasm_module *m, uint8_t kind)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->nimports; i++) if (m->imports[i].kind == kind) n++;
    return n;
}

static uint32_t func_type_index(wasm_module *m, uint32_t idx)
{
    if (idx >= m->nimported_funcs) return m->funcs_types[idx - m->nimported_funcs];
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->nimports; i++)
        if (m->imports[i].kind == WASM_EXT_FUNC && n++ == idx) return m->imports[i].type;
    return 0;
}

static int err_msg(fnctx *f, const char *msg)
{
    snprintf(f->err, f->es, "%s", msg);
    return 1;
}

static int err_fmt(fnctx *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(f->err, f->es, fmt, ap);
    va_end(ap);
    return 1;
}

/* ---- operand stack ------------------------------------------------------ */
static bool is_float(uint8_t t) { return t == WT_F32 || t == WT_F64; }
static unsigned size_of(uint8_t t) { return t == WT_I64 || t == WT_F64 ? ISO_S64 : ISO_S32; }

static iso_mem slot_mem(fnctx *f, uint32_t k) /* to read */
{
    if (k == f->gone) f->gone_read = true;
    return iso_mem_m3((int32_t)(8 * (f->nlocals + k)));
}
static iso_mem slot_mem_w(fnctx *f, uint32_t k) /* to write: the slot holds its value again */
{
    if (k == f->gone) f->gone = UINT32_MAX;
    return iso_mem_m3((int32_t)(8 * (f->nlocals + k)));
}

static int push_type(fnctx *f, uint8_t t)
{
    if (f->depth >= f->max_stack) return err_msg(f, "internal: operand stack overflow");
    f->types[f->depth++] = t;
    return 0;
}

static uint8_t pop_type(fnctx *f)
{
    if (f->depth == 0) { err_msg(f, "internal: operand stack underflow"); return WT_NONE; }
    return f->types[--f->depth];
}

static iso_mem local_mem(uint32_t idx) { return iso_mem_m3((int32_t)(8 * idx)); }
static uint8_t lreg_of(const fnctx *f, uint32_t idx) { return f->lreg ? f->lreg[idx] : ISO_NONE; }
static const uint8_t cs_regs[3] = { ISO_RBX, ISO_RBP, ISO_R13 };

static int find_pend(const fnctx *f, uint32_t k)
{
    for (int i = 0; i < f->npend; i++)
        if (f->pend[i].k == k) return i;
    return -1;
}

static void drop_pend(fnctx *f, int i)
{
    f->pend[i] = f->pend[--f->npend];
}

/* Write pending operand i to its slot. */
static int flush_one(fnctx *f, int i)
{
    pend_t p = f->pend[i];
    drop_pend(f, i);
    unsigned sz = size_of(p.t);
    iso_mem dst = slot_mem_w(f, p.k);
    if (p.kind == P_REG) return iso_emit_insn(f->e, iso_mov_mr(dst, p.reg, sz));
    if (p.kind == P_LOCAL && lreg_of(f, p.local) != ISO_NONE) return iso_emit_insn(f->e, iso_mov_mr(dst, lreg_of(f, p.local), sz));
    if (p.kind == P_CONST && iso_emit_insn(f->e, iso_mov_ri(P_SCRATCH, (int64_t)p.imm, sz))) return 1;
    if (p.kind == P_LOCAL && iso_emit_insn(f->e, iso_mov_rm(P_SCRATCH, local_mem(p.local), sz))) return 1;
    return iso_emit_insn(f->e, iso_mov_mr(dst, P_SCRATCH, sz));
}

static int flush(fnctx *f)
{
    while (f->npend)
        if (flush_one(f, 0)) return 1;
    return 0;
}

/* Before reg is written: a pending value held in it (other than slot
 * `except`) goes to its slot. */
static int free_reg(fnctx *f, uint8_t reg, uint32_t except)
{
    for (int i = 0; i < f->npend; i++)
        if (f->pend[i].kind == P_REG && f->pend[i].reg == reg && f->pend[i].k != except) {
            if (flush_one(f, i)) return err_msg(f, "emitter failure");
            i = -1;
        }
    return 0;
}

/* The value pushed last (index depth - 1) is pending as described. */
static int set_pending(fnctx *f, uint8_t kind, uint8_t reg, uint32_t local, uint64_t imm)
{
    uint32_t k = f->depth - 1;
    /* pending values at or above it were dropped (popped, never taken) */
    for (int i = 0; i < f->npend; i++)
        if (f->pend[i].k >= k) drop_pend(f, i--);
    if (kind == P_REG)
        for (int i = 0; i < f->npend; i++)
            if (f->pend[i].kind == P_REG && f->pend[i].reg == reg) return err_msg(f, "internal: pending register overwritten");
    if (f->npend == MAX_PEND && flush_one(f, 0)) return err_msg(f, "emitter failure");
    if (f->gone == k) f->gone = UINT32_MAX;
    f->pend[f->npend++] = (pend_t){ kind, reg, f->types[k], k, local, imm };
    return 0;
}

/* Load operand slot k (0 = bottom of the operand stack) into a register. */
static int load_int(fnctx *f, uint8_t reg, uint32_t k, uint8_t t)
{
    if (free_reg(f, reg, k)) return 1;
    int i = find_pend(f, k);
    if (i >= 0) {
        pend_t p = f->pend[i];
        drop_pend(f, i);
        f->gone = k; /* not in its slot: taking it twice would read stale memory */
        if (p.kind == P_CONST) EMIT_RAW(f, iso_emit_insn(f->e, iso_mov_ri(reg, (int64_t)p.imm, size_of(t))));
        else if (p.kind == P_LOCAL && lreg_of(f, p.local) != ISO_NONE)
            EMIT_RAW(f, iso_emit_insn(f->e, iso_mov_rr(reg, lreg_of(f, p.local), size_of(t))));
        else if (p.kind == P_LOCAL) EMIT_RAW(f, iso_emit_insn(f->e, iso_mov_rm(reg, local_mem(p.local), size_of(t))));
        else if (p.reg != reg) EMIT_RAW(f, iso_emit_insn(f->e, iso_mov_rr(reg, p.reg, size_of(t))));
        return 0;
    }
    EMIT_RAW(f, iso_emit_insn(f->e, iso_mov_rm(reg, slot_mem(f, k), size_of(t))));
    return 0;
}
static int store_int(fnctx *f, uint8_t reg, uint8_t t) /* pushes the register's value (pending) */
{
    if (push_type(f, t)) return 1;
    return set_pending(f, P_REG, reg, 0, 0);
}
static int load_flt(fnctx *f, uint8_t xmm, uint32_t k, uint8_t t)
{
    EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x10, xmm, 0, slot_mem(f, k), t == WT_F32 ? ISO_S32 : ISO_S64, 1,
                                              t == WT_F32 ? 0xf3 : 0xf2)));
    return 0;
}
static int store_flt(fnctx *f, uint8_t xmm, uint8_t t)
{
    EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x11, 0, xmm, slot_mem_w(f, f->depth), t == WT_F32 ? ISO_S32 : ISO_S64, 0,
                                              t == WT_F32 ? 0xf3 : 0xf2)));
    return push_type(f, t);
}

/* Pop into rax / xmm0 of the expected type (the type comes from the stack). */
static int pop_acc(fnctx *f, uint8_t t)
{
    uint8_t actual = pop_type(f);
    if (actual != t) return err_msg(f, "internal: type mismatch on pop");
    if (is_float(t)) return load_flt(f, 0, f->depth, t);
    return load_int(f, ISO_RAX, f->depth, t);
}

/* Push a constant (raw bits) of type t. */
static int push_const(fnctx *f, uint8_t t, uint64_t bits)
{
    if (is_float(t)) {
        EMIT(f, iso_emit_insn(f->e, iso_mov_ri(ISO_RAX, (int64_t)bits, ISO_S64)));
        /* movq/movd xmm0, rax then store */
        EMIT(f, iso_emit_insn(f->e, iso_op0f(0x6e, 0, ISO_RAX, t == WT_F32 ? ISO_S32 : ISO_S64, 1, 0x66)));
        return store_flt(f, 0, t);
    }
    if (push_type(f, t)) return 1;
    return set_pending(f, P_CONST, 0, 0, t == WT_I32 ? (uint32_t)bits : bits);
}

/* A runtime call (slot): rbx, rbp and r13 go to memory first and come back
 * after it (see the top: a fork child finds them in its stack copy). */
static int runtime_call(fnctx *f, unsigned slot)
{
    if (!f->csave) { EMIT(f, iso_emit_runtime_call(f->e, slot)); return 0; }
    iso_mem home[3];
    for (int j = 0; j < 3; j++) {
        home[j] = iso_mem_m3((int32_t)(f->csave + 8 * j));
        for (uint32_t i = 0; f->lreg && i < f->nlocals; i++)
            if (f->lreg[i] == cs_regs[j]) home[j] = local_mem(i);
        EMIT(f, iso_emit_insn(f->e, iso_mov_mr(home[j], cs_regs[j], ISO_S64)));
    }
    EMIT(f, iso_emit_runtime_call(f->e, slot));
    for (int j = 0; j < 3; j++) EMIT(f, iso_emit_insn(f->e, iso_mov_rm(cs_regs[j], home[j], ISO_S64)));
    return 0;
}

/* ---- control frames ----------------------------------------------------- */
static int push_frame(fnctx *f, uint8_t kind, uint8_t result)
{
    if (f->csp == f->ccap) {
        f->ccap = f->ccap * 2 + 32;
        frame *c = realloc(f->ctrl, f->ccap * sizeof *c);
        if (!c) return err_msg(f, "out of memory");
        f->ctrl = c;
    }
    f->ctrl[f->csp++] = (frame){ kind, 0, 0, 0, f->depth, result, false };
    return 0;
}

static frame *top(fnctx *f) { return &f->ctrl[f->csp - 1]; }

static int new_label(fnctx *f, int *label)
{
    *label = iso_label_new(f->e);
    if (*label < 0) return err_msg(f, "out of memory");
    return 0;
}

/* Fuel check at the current position; registers its yield stub. */
static int fuel_check(fnctx *f, int *head)
{
    int y;
    if (new_label(f, &y)) return 1;
    if (f->nstubs == f->scap) {
        f->scap = f->scap * 2 + 16;
        stub *s = realloc(f->stubs, f->scap * sizeof *s);
        if (!s) return err_msg(f, "out of memory");
        f->stubs = s;
    }
    EMIT(f, iso_emit_fuel_check(f->e, 1, y, head));
    f->stubs[f->nstubs++] = (stub){ y, *head };
    f->ncode_stubs++;
    return 0;
}

/* ---- memory operands: M2 index + displacement -------------------------- */
/* ---- helpers for control flow ------------------------------------------- */
static int emit_jmp(fnctx *f, int label)
{
    EMIT(f, iso_emit_jmp(f->e, label));
    return 0;
}

static int emit_jcc(fnctx *f, unsigned cc, int label)
{
    EMIT(f, iso_emit_jcc(f->e, cc, label));
    return 0;
}


static int emit_align(fnctx *f)
{
    EMIT(f, iso_emit_align(f->e));
    return 0;
}

/* ---- integer arithmetic ------------------------------------------------- */
/* Binary integer operator: b in rcx, a in rax, result in rax. */
static int int_binop(fnctx *f, uint8_t op, unsigned bits)
{
    unsigned sz = bits == 64 ? ISO_S64 : ISO_S32;
    uint8_t b = pop_type(f), a = pop_type(f);
    if (a != b) return err_msg(f, "internal: binop type mismatch");
    iso_emitter *e = f->e;
    bool cmp = (op >= 0x46 && op <= 0x4f) || (op >= 0x51 && op <= 0x5a);
    unsigned k = op >= 0x7c ? op - 0x7c : op - 0x6a;
    /* b a constant or a local's value (pending): the operation takes it as
     * its immediate or memory operand, no register for it */
    static const unsigned alu_of[10] = { ISO_ADD, ISO_SUB, 0, 0, 0, 0, 0, ISO_AND, ISO_OR, ISO_XOR };
    uint32_t kb = f->depth + 1;
    int pi = find_pend(f, kb);
    bool pb = pi >= 0;
    pend_t pv = pb ? f->pend[pi] : (pend_t){ 0 };
    int64_t iv = sz == ISO_S32 ? (int64_t)(int32_t)(uint32_t)pv.imm : (int64_t)pv.imm;
    bool alu = cmp || k <= 2 || (k >= 7 && k <= 9);
    if (pb && pv.kind == P_CONST && iv == (int32_t)iv && (alu || (k >= 10 && k <= 12))) {
        drop_pend(f, pi);
        f->gone = kb;
        if (load_int(f, ISO_RAX, f->depth, a)) return 1;
        if (cmp) EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RAX, iv, sz)));
        else if (k == 2) EMIT(f, iso_emit_insn(e, iso_imul_ri(ISO_RAX, iv, sz)));
        else if (k <= 9) EMIT(f, iso_emit_insn(e, iso_alu_ri(alu_of[k], ISO_RAX, iv, sz)));
        else {
            static const unsigned kind[3] = { 4, 7, 5 }; /* shl, sar, shr */
            uint8_t n = (uint8_t)(iv & (sz == ISO_S64 ? 63 : 31));
            if (n) EMIT(f, iso_emit_insn(e, iso_shift(ISO_RAX, kind[k - 10], n, sz)));
            else if (sz == ISO_S32) EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RAX, ISO_S32))); /* i32: upper half 0 */
        }
        if (!cmp) return store_int(f, ISO_RAX, a);
    } else if (pb && pv.kind == P_LOCAL && alu && lreg_of(f, pv.local) != ISO_NONE) {
        uint8_t lr = lreg_of(f, pv.local);
        drop_pend(f, pi);
        f->gone = kb;
        if (load_int(f, ISO_RAX, f->depth, a)) return 1;
        if (cmp) EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_RAX, lr, sz)));
        else if (k == 2) EMIT(f, iso_emit_insn(e, iso_op0f(0xaf, ISO_RAX, lr, sz, 1, 0)));
        else EMIT(f, iso_emit_insn(e, iso_alu_rr(alu_of[k], ISO_RAX, lr, sz)));
        if (!cmp) return store_int(f, ISO_RAX, a);
    } else if (pb && pv.kind == P_LOCAL && alu) {
        iso_mem lm = local_mem(pv.local);
        drop_pend(f, pi);
        f->gone = kb;
        if (load_int(f, ISO_RAX, f->depth, a)) return 1;
        if (cmp) EMIT(f, iso_emit_insn(e, iso_alu_rm(ISO_CMP, ISO_RAX, lm, sz)));
        else if (k == 2) EMIT(f, iso_emit_insn(e, iso_op0f_mem(0xaf, ISO_RAX, 0, lm, sz, 1, 0)));
        else EMIT(f, iso_emit_insn(e, iso_alu_rm(alu_of[k], ISO_RAX, lm, sz)));
        if (!cmp) return store_int(f, ISO_RAX, a);
    } else {
        if (load_int(f, ISO_RCX, kb, b) || load_int(f, ISO_RAX, f->depth, a)) return 1;
        if (cmp) EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_RAX, ISO_RCX, sz)));
    }
    if (cmp) { /* flags set above */
        static const unsigned cc[10] = { ISO_CC_E, ISO_CC_NE, ISO_CC_L, ISO_CC_B, ISO_CC_G, ISO_CC_A, ISO_CC_LE, ISO_CC_BE,
                                         ISO_CC_GE, ISO_CC_AE };
        EMIT(f, iso_emit_insn(e, iso_setcc(ISO_RAX, cc[(op <= 0x4f ? op - 0x46 : op - 0x51)])));
        EMIT(f, iso_emit_insn(e, iso_movzx(ISO_RAX, ISO_RAX, ISO_S8)));
        return store_int(f, ISO_RAX, WT_I32);
    }
    switch (k) {
    case 0: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RAX, ISO_RCX, sz))); break;
    case 1: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_SUB, ISO_RAX, ISO_RCX, sz))); break;
    case 2: EMIT(f, iso_emit_insn(e, iso_op0f(0xaf, ISO_RAX, ISO_RCX, sz, 1, 0))); break; /* imul */
    case 3: case 4: case 5: case 6: { /* div/rem */
        bool sgn = k == 3 || k == 5;
        if (sgn) EMIT(f, iso_emit_insn(e, iso_cdq(sz)));
        else EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RDX, ISO_RDX, ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_grp3(sgn ? 7 : 6, ISO_RCX, sz)));
        if (k == 5 || k == 6) EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RDX, sz))); /* remainder */
        break;
    }
    case 7: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RAX, ISO_RCX, sz))); break;
    case 8: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_OR, ISO_RAX, ISO_RCX, sz))); break;
    case 9: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RAX, ISO_RCX, sz))); break;
    case 10: EMIT(f, iso_emit_insn(e, iso_shift_cl(ISO_RAX, 4, sz))); break; /* shl */
    case 11: EMIT(f, iso_emit_insn(e, iso_shift_cl(ISO_RAX, 7, sz))); break; /* shr_s = sar */
    case 12: EMIT(f, iso_emit_insn(e, iso_shift_cl(ISO_RAX, 5, sz))); break; /* shr_u */
    case 13: EMIT(f, iso_emit_insn(e, iso_shift_cl(ISO_RAX, 0, sz))); break; /* rotl */
    case 14: EMIT(f, iso_emit_insn(e, iso_shift_cl(ISO_RAX, 1, sz))); break; /* rotr */
    default: return err_msg(f, "internal: unknown integer operator");
    }
    return store_int(f, ISO_RAX, a);
}

/* Unary integer operator: x in rax, result in rax (i32 result for eqz). */
static int int_unop(fnctx *f, uint8_t op)
{
    uint8_t t = pop_type(f);
    unsigned sz = size_of(t);
    if (load_int(f, ISO_RAX, f->depth, t)) return 1;
    iso_emitter *e = f->e;
    if (op == 0x45 || op == 0x50) { /* eqz */
        EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RAX, ISO_RAX, sz)));
        EMIT(f, iso_emit_insn(e, iso_setcc(ISO_RAX, ISO_CC_E)));
        EMIT(f, iso_emit_insn(e, iso_movzx(ISO_RAX, ISO_RAX, ISO_S8)));
        return store_int(f, ISO_RAX, WT_I32);
    }
    if (op == 0x69 || op == 0x7b) { /* popcnt by bit counting in parallel (the POPCNT
                                       * instruction is missing on processors before 2008) */
        bool w = sz == ISO_S64;
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_RAX, sz)));
        EMIT(f, iso_emit_insn(e, iso_shift(ISO_RCX, 5, 1, sz)));
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RDX, w ? 0x5555555555555555ll : 0x55555555, w ? ISO_S64 : ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RCX, ISO_RDX, sz)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_SUB, ISO_RAX, ISO_RCX, sz)));     /* pairs */
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RDX, w ? 0x3333333333333333ll : 0x33333333, w ? ISO_S64 : ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_RAX, sz)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RAX, ISO_RDX, sz)));
        EMIT(f, iso_emit_insn(e, iso_shift(ISO_RCX, 5, 2, sz)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RCX, ISO_RDX, sz)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RAX, ISO_RCX, sz)));     /* nibbles */
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_RAX, sz)));
        EMIT(f, iso_emit_insn(e, iso_shift(ISO_RCX, 5, 4, sz)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RAX, ISO_RCX, sz)));
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RDX, w ? 0x0f0f0f0f0f0f0f0fll : 0x0f0f0f0f, w ? ISO_S64 : ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RAX, ISO_RDX, sz)));     /* bytes */
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RDX, w ? 0x0101010101010101ll : 0x01010101, w ? ISO_S64 : ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_op0f(0xaf, ISO_RAX, ISO_RDX, sz, 1, 0)));    /* imul: sum in the top byte */
        EMIT(f, iso_emit_insn(e, iso_shift(ISO_RAX, 5, w ? 56 : 24, sz)));
        return store_int(f, ISO_RAX, t);
    }
    if (op == 0x68 || op == 0x7a) { /* ctz: 32/64 when zero, else bsf */
        int done;
        if (new_label(f, &done)) return 1;
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RCX, sz == ISO_S64 ? 64 : 32, ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RAX, ISO_RAX, sz)));
        EMIT(f, emit_jcc(f, ISO_CC_E, done));
        EMIT(f, iso_emit_insn(e, iso_op0f(0xbc, ISO_RCX, ISO_RAX, sz, 1, 0))); /* bsf */
        if (bind_label(f, done)) return err_msg(f, "label");
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RCX, ISO_S32)));
        return store_int(f, ISO_RAX, t);
    }
    if (op == 0x67 || op == 0x79) { /* clz: 32/64 when zero, else 31/63 - bsr */
        int done;
        if (new_label(f, &done)) return 1;
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RCX, sz == ISO_S64 ? 64 : 32, ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RAX, ISO_RAX, sz)));
        EMIT(f, emit_jcc(f, ISO_CC_E, done));
        EMIT(f, iso_emit_insn(e, iso_op0f(0xbd, ISO_RCX, ISO_RAX, sz, 1, 0))); /* bsr */
        EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_XOR, ISO_RCX, sz == ISO_S64 ? 63 : 31, ISO_S32)));
        if (bind_label(f, done)) return err_msg(f, "label");
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RCX, ISO_S32)));
        return store_int(f, ISO_RAX, t);
    }
    return err_msg(f, "internal: unknown integer operator");
}

/* ---- floating point ---------------------------------------------------- */
/* Constants in RODATA (16-byte aligned, see rodata constants in compile()). */
enum {
    C_SIGN32 = 0, C_ABS32 = 16, C_SIGN64 = 32, C_ABS64 = 48,
    C_F32_M2P31 = 64, C_F32_2P31 = 68, C_F32_M1 = 72, C_F32_2P32 = 76, C_F32_M2P63 = 80, C_F32_2P63 = 84,
    C_F32_2P64 = 88, C_F32_2P23 = 92,
    C_F64_M2P31M1 = 96, C_F64_2P31 = 104, C_F64_M1 = 112, C_F64_2P32 = 120, C_F64_M2P63 = 128, C_F64_2P63 = 136,
    C_F64_2P64 = 144, C_F64_2P52 = 152,
    C_RODATA_SIZE = 160,
};
#define RO(off) ((int32_t)(ISO_W_RODATA_OFF + (off)))

static iso_mem ro_const(int off) { return iso_mem_m1(RO(off)); }

/* a -> xmm0, b -> xmm1 (both popped). */
static int pop2_flt(fnctx *f, uint8_t t)
{
    uint8_t b = pop_type(f), a = pop_type(f);
    if (a != t || b != t) return err_msg(f, "internal: float type mismatch");
    if (load_flt(f, 1, f->depth + 1, b) || load_flt(f, 0, f->depth, a)) return 1;
    return 0;
}

static int flt_binop(fnctx *f, uint8_t op, uint8_t t)
{
    bool d = t == WT_F64;
    unsigned sz = d ? ISO_S64 : ISO_S32;
    uint8_t pfx = d ? 0xf2 : 0xf3, vpfx = d ? 0x66 : 0; /* packed (movaps/andps) prefix */
    iso_emitter *e = f->e;
    if (pop2_flt(f, t)) return 1;
    unsigned k = op - (d ? 0x99 : 0x8b); /* abs=0 .. copysign=13 */
    if (k >= 7 && k <= 10) { /* add sub mul div */
        static const uint8_t opc[4] = { 0x58, 0x5c, 0x59, 0x5e };
        EMIT(f, iso_emit_insn(e, iso_op0f(opc[k - 7], 0, 1, sz, 1, pfx)));
        return store_flt(f, 0, t);
    }
    if (k == 11 || k == 12) { /* min / max */
        bool is_max = k == 12;
        if (is_max) { /* max(a,b) = flip(min(flip(a), flip(b))) */
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_SIGN64 : C_SIGN32), ISO_S32, 1, 0))); /* movups */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x57, 0, 2, ISO_S32, 1, 0))); /* xorps xmm0, xmm2 */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x57, 1, 2, ISO_S32, 1, 0))); /* xorps xmm1, xmm2 */
        }
        /* xmm2 = NaN operand if either is NaN, else +0 */
        /* CMPSS yields an all-ones mask when the predicate holds, else 0.
         * xmm2 = "unordered" mask; result = min(a, b), fixed up by OR with
         * a when a == b (so that -0 wins) and with the mask when unordered
         * (0xffffffff / all ones is a quiet NaN). */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x28, 2, 0, ISO_S32, 1, 0)));                    /* movaps xmm2, xmm0 */
        EMIT(f, iso_emit_insn(e, iso_op0f_imm(0xc2, 2, 1, 3, pfx)));                       /* cmpunordss/d xmm2, xmm1 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x28, 3, 1, ISO_S32, 1, 0)));                    /* movaps xmm3, xmm1 */
        EMIT(f, iso_emit_insn(e, iso_op0f_imm(0xc2, 3, 0, 0, pfx)));                       /* cmpeqss/d xmm3, xmm0 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x54, 3, 0, ISO_S32, 1, vpfx)));                 /* andps/d xmm3, xmm0: a if a == b */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x5d, 0, 1, sz, 1, pfx)));                       /* minss/d xmm0, xmm1 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x56, 0, 3, ISO_S32, 1, 0)));                    /* orps xmm0, xmm3 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x56, 0, 2, ISO_S32, 1, 0)));                    /* orps xmm0, xmm2 */
        if (is_max) {
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_SIGN64 : C_SIGN32), ISO_S32, 1, 0)));
            EMIT(f, iso_emit_insn(e, iso_op0f(0x57, 0, 2, ISO_S32, 1, 0)));
        }
        return store_flt(f, 0, t);
    }
    if (k == 13) { /* copysign(a, b) = (a & ~sign) | (b & sign) */
        int sign = d ? C_SIGN64 : C_SIGN32;
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_ABS64 : C_ABS32), ISO_S32, 1, 0))); /* movups xmm2, mask */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x54, 0, 2, ISO_S32, 1, vpfx)));  /* andps/d xmm0, xmm2 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x28, 3, 1, ISO_S32, 1, 0)));      /* movaps xmm3, xmm1 */
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x54, 3, 0, ro_const(sign), ISO_S32, 1, vpfx))); /* andps/d xmm3, [sign] */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x56, 0, 3, ISO_S32, 1, 0)));     /* orps xmm0, xmm3 */
        return store_flt(f, 0, t);
    }
    return err_msg(f, "internal: unknown float operator");
}

/* Float comparison -> i32. */
static int flt_cmp(fnctx *f, uint8_t op)
{
    bool d = op >= 0x61;
    uint8_t pfx = d ? 0x66 : 0;
    iso_emitter *e = f->e;
    uint8_t t = d ? WT_F64 : WT_F32;
    if (pop2_flt(f, t)) return 1;
    unsigned k = op - (d ? 0x61 : 0x5b); /* eq ne lt gt le ge */
    unsigned cc1 = 0, cc2 = 0; /* cc2: combined with and (np) or or (p) */
    bool swapped = false;
    switch (k) {
    case 0: cc1 = ISO_CC_E; cc2 = ISO_CC_NP; break;            /* eq: e && np */
    case 1: cc1 = ISO_CC_NE; cc2 = ISO_CC_P; break;            /* ne: ne || p */
    case 2: cc1 = ISO_CC_B; cc2 = ISO_CC_NP; break;            /* lt: b && np */
    case 3: cc1 = ISO_CC_A; cc2 = 0xff; break;                 /* gt: a */
    case 4: swapped = true; cc1 = ISO_CC_AE; cc2 = ISO_CC_NP; break; /* le: b >= a && np */
    default: cc1 = ISO_CC_AE; cc2 = ISO_CC_NP; break;           /* ge: a >= b && np */
    }
    if (swapped) EMIT(f, iso_emit_insn(e, iso_op0f(0x2e, 1, 0, ISO_S32, 1, pfx)));
    else EMIT(f, iso_emit_insn(e, iso_op0f(0x2e, 0, 1, ISO_S32, 1, pfx)));
    EMIT(f, iso_emit_insn(e, iso_setcc(ISO_RAX, cc1)));
    if (cc2 != 0xff) {
        EMIT(f, iso_emit_insn(e, iso_setcc(ISO_RCX, cc2)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(k == 1 ? ISO_OR : ISO_AND, ISO_RAX, ISO_RCX, ISO_S8)));
    }
    EMIT(f, iso_emit_insn(e, iso_movzx(ISO_RAX, ISO_RAX, ISO_S8)));
    return store_int(f, ISO_RAX, WT_I32);
}

static int flt_unop(fnctx *f, uint8_t op)
{
    uint8_t t = pop_type(f);
    bool d = t == WT_F64;
    uint8_t pfx = d ? 0xf2 : 0xf3, vpfx = d ? 0x66 : 0;
    iso_emitter *e = f->e;
    if (load_flt(f, 0, f->depth, t)) return 1;
    unsigned k = op - (d ? 0x99 : 0x8b); /* abs neg ceil floor trunc nearest sqrt */
    switch (k) {
    case 0:
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_ABS64 : C_ABS32), ISO_S32, 1, 0)));
        EMIT(f, iso_emit_insn(e, iso_op0f(0x54, 0, 2, ISO_S32, 1, vpfx)));
        break;
    case 1:
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_SIGN64 : C_SIGN32), ISO_S32, 1, 0)));
        EMIT(f, iso_emit_insn(e, iso_op0f(0x57, 0, 2, ISO_S32, 1, 0)));
        break;
    case 2: case 3: case 4: case 5: { /* ceil floor trunc nearest, SSE2 only (no SSE4.1 roundss/d:
                                          * processors before 2008 lack it) */
        int done, skip;
        uint8_t lp = d ? 0x66 : 0;          /* ucomis[sd] */
        int lim = d ? C_F64_2P52 : C_F32_2P23, m1 = d ? C_F64_M1 : C_F32_M1;
        if (new_label(f, &done) || new_label(f, &skip)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x28, 1, 0, ISO_S32, 1, 0)));                              /* movaps xmm1, xmm0 */
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x54, 1, 0, ro_const(d ? C_ABS64 : C_ABS32), ISO_S32, 1, 0))); /* andps: |x| */
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 1, 0, ro_const(lim), ISO_S32, 1, lp)));        /* |x| vs 2^52/2^23 */
        EMIT(f, emit_jcc(f, ISO_CC_P, done));   /* NaN: itself */
        EMIT(f, emit_jcc(f, ISO_CC_AE, done));  /* already whole (or infinite) */
        if (k == 5) { /* nearest, ties to even (MXCSR default): (|x| + 2^n) - 2^n */
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x58, 1, 0, ro_const(lim), ISO_S32, 1, pfx)));
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x5c, 1, 0, ro_const(lim), ISO_S32, 1, pfx)));
        } else { /* towards zero through a 64-bit integer (|x| < 2^52 fits) */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2c, ISO_RAX, 0, ISO_S64, 1, pfx)));             /* cvtts*2si rax, xmm0 */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2a, 1, ISO_RAX, ISO_S64, 1, pfx)));             /* cvtsi2s* xmm1, rax */
        }
        /* the sign of x (-0.0 results: trunc(-0.5), nearest(-0.2)) */
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 2, 0, ro_const(d ? C_SIGN64 : C_SIGN32), ISO_S32, 1, 0))); /* movups */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x54, 2, 0, ISO_S32, 1, 0)));                              /* andps xmm2, xmm0 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x56, 1, 2, ISO_S32, 1, 0)));                              /* orps xmm1, xmm2 */
        if (k == 3) { /* floor: one less when truncating went up */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2e, 1, 0, ISO_S32, 1, lp)));                         /* t vs x */
            EMIT(f, emit_jcc(f, ISO_CC_BE, skip));
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x58, 1, 0, ro_const(m1), ISO_S32, 1, pfx)));     /* t + -1 */
        } else if (k == 2) { /* ceil: one more when truncating went down */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2e, 0, 1, ISO_S32, 1, lp)));                         /* x vs t */
            EMIT(f, emit_jcc(f, ISO_CC_BE, skip));
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x5c, 1, 0, ro_const(m1), ISO_S32, 1, pfx)));     /* t - -1 */
        }
        if (bind_label(f, skip)) return err_msg(f, "label");
        EMIT(f, iso_emit_insn(e, iso_op0f(0x28, 0, 1, ISO_S32, 1, 0)));                              /* movaps xmm0, xmm1 */
        if (bind_label(f, done)) return err_msg(f, "label");
        break;
    }
    case 6:
        EMIT(f, iso_emit_insn(e, iso_op0f(0x51, 0, 0, ISO_S32, 1, pfx)));
        break;
    default: return err_msg(f, "internal: unknown float operator");
    }
    return store_flt(f, 0, t);
}

/* Range check before a truncation: value in xmm0; traps when out of range. */
static int trunc_check(fnctx *f, bool d, bool to64, bool uns)
{
    uint8_t pfx = d ? 0x66 : 0;
    iso_emitter *e = f->e;
    int lo, hi, cc_lo;
    if (to64) {
        if (uns) { lo = d ? C_F64_M1 : C_F32_M1; hi = d ? C_F64_2P64 : C_F32_2P64; cc_lo = ISO_CC_BE; }
        else { lo = d ? C_F64_M2P63 : C_F32_M2P63; hi = d ? C_F64_2P63 : C_F32_2P63; cc_lo = ISO_CC_B; }
    } else {
        if (uns) { lo = d ? C_F64_M1 : C_F32_M1; hi = d ? C_F64_2P32 : C_F32_2P32; cc_lo = ISO_CC_BE; }
        else if (d) { lo = C_F64_M2P31M1; hi = C_F64_2P31; cc_lo = ISO_CC_BE; }
        else { lo = C_F32_M2P31; hi = C_F32_2P31; cc_lo = ISO_CC_B; }
    }
    EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 0, 0, ro_const(lo), ISO_S32, 1, pfx)));
    EMIT(f, emit_jcc(f, cc_lo, f->trap_label));
    EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 0, 0, ro_const(hi), ISO_S32, 1, pfx)));
    EMIT(f, emit_jcc(f, ISO_CC_AE, f->trap_label));
    return 0;
}

/* xmm0 (in range for the target) -> rax: cvtts*2si, u64 above 2^63 by
 * converting x - 2^63 and setting bit 63. */
static int trunc_convert(fnctx *f, bool d, bool to64, bool uns)
{
    iso_emitter *e = f->e;
    uint8_t vp = d ? 0xf2 : 0xf3; /* scalar double / single prefix */
    if (to64 && uns) {
        int big, done;
        uint8_t lp = d ? 0x66 : 0; /* ucomis prefix */
        if (new_label(f, &big) || new_label(f, &done)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 0, 0, ro_const(d ? C_F64_2P63 : C_F32_2P63), ISO_S32, 1, lp)));
        EMIT(f, emit_jcc(f, ISO_CC_AE, big));
        EMIT(f, iso_emit_insn(e, iso_op0f(0x2c, ISO_RAX, 0, ISO_S64, 1, vp)));
        EMIT(f, emit_jmp(f, done));
        if (bind_label(f, big)) return err_msg(f, "label");
        EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x10, 1, 0, ro_const(d ? C_F64_2P63 : C_F32_2P63), ISO_S32, 1, vp)));
        EMIT(f, iso_emit_insn(e, iso_op0f(0x5c, 0, 1, ISO_S32, 1, vp)));    /* subs[sd] xmm0, xmm1 */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x2c, ISO_RAX, 0, ISO_S64, 1, vp)));
        EMIT(f, iso_emit_insn(e, iso_op0f_imm(0xba, 5, ISO_RAX, 63, 0))); /* bts rax, 63 */
        if (bind_label(f, done)) return err_msg(f, "label");
        return 0;
    }
    EMIT(f, iso_emit_insn(e, iso_op0f(0x2c, ISO_RAX, 0, to64 || uns ? ISO_S64 : ISO_S32, 1, vp))); /* cvtts*2si */
    return 0;
}

/* i32/i64.trunc_sat_f32/f64_s/u (0xfc 0..7): NaN -> 0, below the range ->
 * the minimum, above -> the maximum, never a trap. */
static int trunc_sat(fnctx *f, unsigned sub)
{
    iso_emitter *e = f->e;
    bool uns = sub & 1, d = sub & 2, to64 = sub >= 4;
    uint8_t t = pop_type(f);
    if (t != (d ? WT_F64 : WT_F32) || load_flt(f, 0, f->depth, t)) return err_msg(f, "internal: trunc_sat");
    uint8_t pfx = d ? 0x66 : 0;
    int lo, hi, cc_lo;
    if (to64) {
        if (uns) { lo = d ? C_F64_M1 : C_F32_M1; hi = d ? C_F64_2P64 : C_F32_2P64; cc_lo = ISO_CC_BE; }
        else { lo = d ? C_F64_M2P63 : C_F32_M2P63; hi = d ? C_F64_2P63 : C_F32_2P63; cc_lo = ISO_CC_B; }
    } else {
        if (uns) { lo = d ? C_F64_M1 : C_F32_M1; hi = d ? C_F64_2P32 : C_F32_2P32; cc_lo = ISO_CC_BE; }
        else if (d) { lo = C_F64_M2P31M1; hi = C_F64_2P31; cc_lo = ISO_CC_BE; }
        else { lo = C_F32_M2P31; hi = C_F32_2P31; cc_lo = ISO_CC_B; }
    }
    int l_nan, l_lo, l_hi, done;
    if (new_label(f, &l_nan) || new_label(f, &l_lo) || new_label(f, &l_hi) || new_label(f, &done)) return 1;
    EMIT(f, iso_emit_insn(e, iso_op0f(0x2e, 0, 0, ISO_S32, 1, pfx)));            /* ucomis xmm0, xmm0 */
    EMIT(f, emit_jcc(f, ISO_CC_P, l_nan));
    EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 0, 0, ro_const(lo), ISO_S32, 1, pfx)));
    EMIT(f, emit_jcc(f, cc_lo, l_lo));
    EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x2e, 0, 0, ro_const(hi), ISO_S32, 1, pfx)));
    EMIT(f, emit_jcc(f, ISO_CC_AE, l_hi));
    if (trunc_convert(f, d, to64, uns)) return 1;
    EMIT(f, emit_jmp(f, done));
    if (bind_label(f, l_nan)) return err_msg(f, "label");
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RAX, ISO_RAX, ISO_S32)));    /* 0 */
    EMIT(f, emit_jmp(f, done));
    if (bind_label(f, l_lo)) return err_msg(f, "label");
    if (uns) EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RAX, ISO_RAX, ISO_S32)));  /* 0 */
    else if (to64) {                                                                       /* INT64_MIN */
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RAX, 1, ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_shift(ISO_RAX, 4, 63, ISO_S64)));
    } else EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RAX, 0x80000000u, ISO_S32)));        /* INT32_MIN */
    EMIT(f, emit_jmp(f, done));
    if (bind_label(f, l_hi)) return err_msg(f, "label");
    if (to64) {
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RAX, -1, ISO_S64)));                       /* UINT64_MAX */
        if (!uns) EMIT(f, iso_emit_insn(e, iso_shift(ISO_RAX, 5, 1, ISO_S64)));          /* INT64_MAX */
    } else EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RAX, uns ? 0xffffffffu : 0x7fffffffu, ISO_S32)));
    if (bind_label(f, done)) return err_msg(f, "label");
    return store_int(f, ISO_RAX, to64 ? WT_I64 : WT_I32);
}

/* i32.extend8_s .. i64.extend32_s (0xc0..0xc4) */
static int sign_ext(fnctx *f, uint8_t op)
{
    uint8_t t = pop_type(f);
    if (load_int(f, ISO_RAX, f->depth, t)) return 1;
    iso_emitter *e = f->e;
    if (op == 0xc4) EMIT(f, iso_emit_insn(e, iso_movsxd(ISO_RAX, ISO_RAX)));
    else EMIT(f, iso_emit_insn(e, iso_movsx(ISO_RAX, ISO_RAX, op == 0xc0 || op == 0xc2 ? ISO_S8 : ISO_S16,
                                             op <= 0xc1 ? ISO_S32 : ISO_S64)));
    return store_int(f, ISO_RAX, t);
}

/* memory.copy (dst, src, n) / memory.fill (dst, value, n): the runtime does
 * them (bounds-checked memmove/memset); 0 on success, else out of bounds. */
static int mem_bulk(fnctx *f, bool fill)
{
    if (f->depth < 3) return err_msg(f, "internal: memory.copy/fill operands");
    uint32_t base = f->depth - 3;
    if (load_int(f, ISO_RDI, base, WT_I32) || load_int(f, ISO_RSI, base + 1, WT_I32) || load_int(f, ISO_RDX, base + 2, WT_I32))
        return 1;
    f->depth = base;
    iso_emitter *e = f->e;
    if (runtime_call(f, 16 + (unsigned)(fill ? f->fill_import : f->copy_import))) return 1;
    EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RAX, ISO_RAX, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_NE, f->trap_label));
    return 0;
}

/* Conversions 0xa7..0xbf. */
static int convert(fnctx *f, uint8_t op)
{
    iso_emitter *e = f->e;
    unsigned k = op - 0xa7;
    switch (k) {
    case 0: { /* i32.wrap_i64 */
        uint8_t t = pop_type(f);
        if (t != WT_I64 || load_int(f, ISO_RAX, f->depth, WT_I64)) return err_msg(f, "internal: wrap");
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RAX, ISO_S32)));
        return store_int(f, ISO_RAX, WT_I32);
    }
    case 1: case 2: case 3: case 4: case 7: case 8: case 9: case 10: { /* trunc */
        bool to64 = k >= 7, d = k == 3 || k == 4 || k == 9 || k == 10, uns = k == 2 || k == 4 || k == 8 || k == 10;
        uint8_t t = pop_type(f);
        if (t != (d ? WT_F64 : WT_F32) || load_flt(f, 0, f->depth, t)) return 1;
        if (trunc_check(f, d, to64, uns)) return 1;
        if (trunc_convert(f, d, to64, uns)) return 1;
        return store_int(f, ISO_RAX, to64 ? WT_I64 : WT_I32);
    }
    case 5: case 6: { /* i64.extend_i32_s/u */
        uint8_t t = pop_type(f);
        if (t != WT_I32 || load_int(f, ISO_RAX, f->depth, WT_I32)) return 1;
        if (k == 5) EMIT(f, iso_emit_insn(e, iso_movsxd(ISO_RAX, ISO_RAX)));
        else EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RAX, ISO_S32)));
        return store_int(f, ISO_RAX, WT_I64);
    }
    case 11: case 12: case 13: case 14: case 16: case 17: case 18: case 19: { /* int -> float */
        bool dbl = k >= 16;            /* f64.convert_* */
        bool src64 = k == 13 || k == 14 || k == 18 || k == 19; /* i64 source */
        bool uns = k == 12 || k == 14 || k == 17 || k == 19; /* unsigned */
        uint8_t t = pop_type(f);
        if (t != (src64 ? WT_I64 : WT_I32)) return err_msg(f, "internal: convert");
        if (load_int(f, ISO_RAX, f->depth, t)) return 1;
        uint8_t pfx = dbl ? 0xf2 : 0xf3;
        if (!src64) {
            if (uns) EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RAX, ISO_RAX, ISO_S32))); /* zero-extend */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2a, 0, ISO_RAX, uns ? ISO_S64 : ISO_S32, 1, pfx)));
        } else if (!uns) {
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2a, 0, ISO_RAX, ISO_S64, 1, pfx)));
        } else { /* u64: 2 * (x >> 1) + (x & 1), each step exact, one final rounding */
            EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_RAX, ISO_S64)));
            EMIT(f, iso_emit_insn(e, iso_shift(ISO_RCX, 5, 1, ISO_S64)));               /* shr rcx, 1 */
            EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_AND, ISO_RAX, 1, ISO_S64)));         /* and rax, 1 */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2a, 0, ISO_RCX, ISO_S64, 1, pfx)));      /* cvtsi2ss/d xmm0, rcx */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x58, 0, 0, ISO_S32, 1, pfx)));            /* addss/d xmm0, xmm0 */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x2a, 1, ISO_RAX, ISO_S64, 1, pfx)));      /* cvtsi2ss/d xmm1, rax */
            EMIT(f, iso_emit_insn(e, iso_op0f(0x58, 0, 1, ISO_S32, 1, pfx)));            /* addss/d xmm0, xmm1 */
        }
        return store_flt(f, 0, dbl ? WT_F64 : WT_F32);
    }
    case 15: { /* f32.demote_f64 */
        uint8_t t = pop_type(f);
        if (t != WT_F64 || load_flt(f, 0, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x5a, 0, 0, ISO_S32, 1, 0xf2)));
        return store_flt(f, 0, WT_F32);
    }
    case 20: { /* f64.promote_f32 */
        uint8_t t = pop_type(f);
        if (t != WT_F32 || load_flt(f, 0, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x5a, 0, 0, ISO_S32, 1, 0xf3)));
        return store_flt(f, 0, WT_F64);
    }
    case 21: case 22: { /* i32.reinterpret_f32, i64.reinterpret_f64 */
        uint8_t t = pop_type(f);
        bool d = t == WT_F64;
        if (load_flt(f, 0, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x7e, 0, ISO_RAX, d ? ISO_S64 : ISO_S32, 1, 0x66))); /* movd/movq rax, xmm0 (ModRM reg = xmm) */
        return store_int(f, ISO_RAX, d ? WT_I64 : WT_I32);
    }
    case 23: case 24: { /* f32.reinterpret_i32, f64.reinterpret_i64 */
        uint8_t t = pop_type(f);
        bool d = t == WT_I64;
        if (load_int(f, ISO_RAX, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x6e, 0, ISO_RAX, d ? ISO_S64 : ISO_S32, 1, 0x66))); /* movd/movq xmm, r */
        return store_flt(f, 0, d ? WT_F64 : WT_F32);
    }
    default: return err_msg(f, "internal: unknown conversion");
    }
}

/* ---- locals, globals, memory ------------------------------------------- */
static int local_get(fnctx *f, uint32_t idx)
{
    uint8_t t = local_type(f, idx);
    if (is_float(t)) {
        EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x10, 0, 0, iso_mem_m3((int32_t)(8 * idx)), t == WT_F32 ? ISO_S32 : ISO_S64, 1,
                                                t == WT_F32 ? 0xf3 : 0xf2)));
        return store_flt(f, 0, t);
    }
    if (push_type(f, t)) return 1;
    return set_pending(f, P_LOCAL, 0, idx, 0);
}

static int local_set(fnctx *f, uint32_t idx, bool tee)
{
    uint8_t t = local_type(f, idx);
    uint8_t actual = pop_type(f);
    if (actual != t) return err_msg(f, "internal: local type");
    if (is_float(t)) {
        if (load_flt(f, 0, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x11, 0, 0, iso_mem_m3((int32_t)(8 * idx)), t == WT_F32 ? ISO_S32 : ISO_S64, 0,
                                                t == WT_F32 ? 0xf3 : 0xf2)));
    } else if (lreg_of(f, idx) != ISO_NONE) {
        uint8_t lr = lreg_of(f, idx);
        int pi = find_pend(f, f->depth);
        if (pi >= 0 && f->pend[pi].kind == P_CONST) { /* a constant straight into the register */
            uint64_t imm = f->pend[pi].imm;
            drop_pend(f, pi);
            f->gone = f->depth;
            EMIT(f, iso_emit_insn(f->e, iso_mov_ri(lr, (int64_t)imm, size_of(t))));
        } else {
            if (load_int(f, ISO_RAX, f->depth, t)) return 1;
            EMIT(f, iso_emit_insn(f->e, iso_mov_rr(lr, ISO_RAX, size_of(t))));
        }
    } else {
        if (load_int(f, ISO_RAX, f->depth, t)) return 1;
        EMIT(f, iso_emit_insn(f->e, iso_mov_mr(iso_mem_m3((int32_t)(8 * idx)), ISO_RAX, size_of(t))));
    }
    if (!tee) return 0;
    if (push_type(f, t)) return 1; /* the value stays on the stack: the local's */
    return is_float(t) ? 0 : set_pending(f, P_LOCAL, 0, idx, 0);
    return 0;
}

/* Store a register/xmm as the operand slot `k` (absolute index). */
static int store_int_at(fnctx *f, uint8_t reg, uint8_t t, uint32_t k)
{
    EMIT(f, iso_emit_insn(f->e, iso_mov_mr(slot_mem_w(f, k), reg, size_of(t))));
    return 0;
}
static int store_flt_at(fnctx *f, uint8_t xmm, uint8_t t, uint32_t k)
{
    EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x11, 0, xmm, slot_mem_w(f, k), t == WT_F32 ? ISO_S32 : ISO_S64, 0,
                                            t == WT_F32 ? 0xf3 : 0xf2)));
    return 0;
}

/* Threads: a mutable global is [tp + 8*idx]; r11 = tp, then the access as
 * an M2 group (mov r11d, r11d ; access [r15 + r11 + 8*idx]). */
static bool per_task(fnctx *f, uint32_t idx) { return f->threads && f->m->globals[idx].mutable_; }
static int load_tp(fnctx *f)
{
    iso_mem tp = { ISO_R14, ISO_NONE, 0, 32, false };
    EMIT(f, iso_emit_insn(f->e, iso_mov_rm(ISO_R11, tp, ISO_S64)));
    return 0;
}
static int emit_m2(fnctx *f, iso_insn zext, iso_insn access);

static int global_get(fnctx *f, uint32_t idx, uint8_t t)
{
    iso_mem g = iso_mem_m1(GLOBALS_OFF + 8 * (int32_t)idx);
    if (per_task(f, idx)) {
        iso_mem m = iso_mem_m2(ISO_R11, 8 * (int32_t)idx);
        iso_insn z = iso_mov_rr(ISO_R11, ISO_R11, ISO_S32);
        if (load_tp(f)) return 1;
        if (is_float(t)) {
            if (emit_m2(f, z, iso_op0f_mem(0x10, 0, 0, m, t == WT_F32 ? ISO_S32 : ISO_S64, 1, t == WT_F32 ? 0xf3 : 0xf2))) return 1;
            return store_flt(f, 0, t);
        }
        if (emit_m2(f, z, iso_mov_rm(ISO_RAX, m, size_of(t)))) return 1;
        return store_int(f, ISO_RAX, t);
    }
    if (is_float(t)) {
        EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x10, 0, 0, g, t == WT_F32 ? ISO_S32 : ISO_S64, 1, t == WT_F32 ? 0xf3 : 0xf2)));
        return store_flt(f, 0, t);
    }
    EMIT(f, iso_emit_insn(f->e, iso_mov_rm(ISO_RAX, g, size_of(t))));
    return store_int(f, ISO_RAX, t);
}

static int global_set(fnctx *f, uint32_t idx, uint8_t t)
{
    iso_mem g = iso_mem_m1(GLOBALS_OFF + 8 * (int32_t)idx);
    if (per_task(f, idx)) {
        iso_mem m = iso_mem_m2(ISO_R11, 8 * (int32_t)idx);
        iso_insn z = iso_mov_rr(ISO_R11, ISO_R11, ISO_S32);
        if (pop_acc(f, t) || load_tp(f)) return 1;
        if (is_float(t)) return emit_m2(f, z, iso_op0f_mem(0x11, 0, 0, m, t == WT_F32 ? ISO_S32 : ISO_S64, 0, t == WT_F32 ? 0xf3 : 0xf2));
        return emit_m2(f, z, iso_mov_mr(m, ISO_RAX, size_of(t)));
    }
    if (is_float(t)) {
        if (pop_acc(f, t)) return 1;
        EMIT(f, iso_emit_insn(f->e, iso_op0f_mem(0x11, 0, 0, g, t == WT_F32 ? ISO_S32 : ISO_S64, 0, t == WT_F32 ? 0xf3 : 0xf2)));
    } else {
        if (pop_acc(f, t)) return 1;
        EMIT(f, iso_emit_insn(f->e, iso_mov_mr(g, ISO_RAX, size_of(t))));
    }
    return 0;
}

/* ---- linear memory -------------------------------------------------------- */
/* Address in eax (i32), displacement disp (window offset). Returns the
 * encoded access path; the explicit path is used when disp >= 2^31. */
/* Explicit bounds check for large static offsets: r11 = p + offset
 * (64-bit), compared with the current memory size, then rebased to a
 * 32-bit index holding p + offset + W. Clobbers r8, r9. */
static int mem_explicit_index(fnctx *f, int64_t offset)
{
    iso_emitter *e = f->e;
    EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_R8, offset, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_R11, ISO_R8, ISO_S64)));      /* r11 = p + offset */
    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_R9, iso_mem_m1(MEMSZ_OFF), ISO_S32))); /* size (zero-extended) */
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_R11, ISO_R9, ISO_S64)));
    EMIT(f, emit_jcc(f, ISO_CC_AE, f->trap_label));
    EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_R8, ISO_W_HEAP_OFF, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_R11, ISO_R8, ISO_S64)));      /* + W */
    return 0;
}

/* An M2 access as one bundle-locked group: the zero-extending write of r11d
 * immediately followed by the access (ABI §4.1). */
static int emit_m2(fnctx *f, iso_insn zext, iso_insn access)
{
    uint8_t buf[ISO_BUNDLE];
    size_t n = iso_encode(zext, buf), m;
    if (!n) return err_msg(f, "internal: zext encoding");
    m = iso_encode(access, buf + n);
    if (!m || n + m > ISO_BUNDLE) return err_msg(f, "internal: M2 group too long");
    EMIT(f, iso_emit_group(f->e, buf, n + m));
    return 0;
}

/* Load: op 0x28..0x35 with (align, offset). */
static int mem_load(fnctx *f, uint8_t op, uint32_t offset)
{
    static const uint8_t ty[14] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I32, WT_I32,
                                    WT_I64, WT_I64, WT_I64, WT_I64, WT_I64, WT_I64 };
    unsigned k = op - 0x28;
    uint8_t t = ty[k];
    bool d = t == WT_F64 || t == WT_I64;
    unsigned sz = d ? ISO_S64 : ISO_S32;
    if (pop_acc(f, WT_I32)) return 1; /* address in eax */
    iso_insn zext = iso_mov_rr(ISO_R11, ISO_RAX, ISO_S32);
    iso_insn acc;
    int32_t disp;
    if ((int64_t)ISO_W_HEAP_OFF + offset < 0x80000000ll) {
        disp = (int32_t)(ISO_W_HEAP_OFF + offset);
    } else {
        if (mem_explicit_index(f, offset)) return 1; /* r11 = p + offset + W (< 2^32), checked */
        disp = 0;
        zext = iso_mov_rr(ISO_R11, ISO_R11, ISO_S32);
    }
    iso_mem m = iso_mem_m2(ISO_R11, disp);
    if (k == 0 || k == 13) acc = iso_mov_rm(ISO_RAX, m, ISO_S32);            /* i32.load, i64.load32_u */
    else if (k == 1) acc = iso_mov_rm(ISO_RAX, m, ISO_S64);
    else if (k == 2 || k == 3) acc = iso_op0f_mem(0x10, 0, 0, m, sz, 1, t == WT_F32 ? 0xf3 : 0xf2);
    else if (k == 12) acc = iso_movsxd_rm(ISO_RAX, m);                        /* i64.load32_s */
    else if (k == 5 || k == 9 || k == 7 || k == 11)                            /* zero extending */
        acc = iso_op0f_mem(k == 7 || k == 11 ? 0xb7 : 0xb6, ISO_RAX, 0, m, sz, 1, 0);
    else                                                                      /* sign extending 8/16 */
        acc = iso_op0f_mem(k == 6 || k == 10 ? 0xbf : 0xbe, ISO_RAX, 0, m, sz, 1, 0);
    if (emit_m2(f, zext, acc)) return 1;
    if (is_float(t)) return store_flt(f, 0, t);
    return store_int(f, ISO_RAX, t);
}

/* Store: op 0x36..0x3e. */
static int mem_store(fnctx *f, uint8_t op, uint32_t offset)
{
    static const uint8_t ty[9] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64 };
    static const unsigned sz[9] = { ISO_S32, ISO_S64, ISO_S32, ISO_S64, ISO_S8, ISO_S16, ISO_S8, ISO_S16, ISO_S32 };
    unsigned k = op - 0x36;
    uint8_t t = ty[k];
    bool flt = is_float(t);
    if (flt) { if (pop_acc(f, t)) return 1; } /* value in xmm0 */
    else {
        uint8_t actual = pop_type(f);
        if (actual != t || load_int(f, ISO_RCX, f->depth, t)) return err_msg(f, "internal: store"); /* value in rcx */
    }
    if (pop_acc(f, WT_I32)) return 1; /* address in eax */
    iso_insn zext = iso_mov_rr(ISO_R11, ISO_RAX, ISO_S32);
    int32_t disp;
    if ((int64_t)ISO_W_HEAP_OFF + offset < 0x80000000ll) {
        disp = (int32_t)(ISO_W_HEAP_OFF + offset);
    } else {
        if (mem_explicit_index(f, offset)) return 1;
        disp = 0;
        zext = iso_mov_rr(ISO_R11, ISO_R11, ISO_S32);
    }
    iso_mem m = iso_mem_m2(ISO_R11, disp);
    if (flt) return emit_m2(f, zext, iso_op0f_mem(0x11, 0, 0, m, sz[k], 0, t == WT_F32 ? 0xf3 : 0xf2));
    return emit_m2(f, zext, iso_mov_mr(m, ISO_RCX, sz[k]));
}

/* ---- threads: atomics, wait/notify, memory.init, data.drop ----------------- */
/* Atomic accesses (0xfe). Kestrel runs a program's tasks on one worker and
 * switches only at fuel checks, so a read-modify-write without a fuel check
 * in between is atomic, and plain aligned loads and stores are too. */
static const uint8_t at_type[7] = { WT_I32, WT_I64, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64 };
static const unsigned at_size[7] = { ISO_S32, ISO_S64, ISO_S8, ISO_S16, ISO_S8, ISO_S16, ISO_S32 };

/* Address operand already in eax: zext/disp of the access (as mem_load). */
static int atomic_addr(fnctx *f, uint32_t offset, iso_insn *zext, iso_mem *m)
{
    int32_t disp;
    *zext = iso_mov_rr(ISO_R11, ISO_RAX, ISO_S32);
    if ((int64_t)ISO_W_HEAP_OFF + offset < 0x80000000ll) {
        disp = (int32_t)(ISO_W_HEAP_OFF + offset);
    } else {
        if (mem_explicit_index(f, offset)) return 1;
        disp = 0;
        *zext = iso_mov_rr(ISO_R11, ISO_R11, ISO_S32);
    }
    *m = iso_mem_m2(ISO_R11, disp);
    return 0;
}

static iso_insn load_zx(uint8_t reg, iso_mem m, unsigned sz)
{
    if (sz == ISO_S8 || sz == ISO_S16) return iso_op0f_mem(sz == ISO_S8 ? 0xb6 : 0xb7, reg, 0, m, ISO_S32, 1, 0);
    return iso_mov_rm(reg, m, sz);
}

/* rmw (0x1e..0x47) and cmpxchg (0x48..0x4e): old value in rdx, result old. */
static int atomic_rmw(fnctx *f, uint32_t sub, uint32_t offset)
{
    iso_emitter *e = f->e;
    unsigned w = (sub - 0x10) % 7, sz = at_size[w];
    uint8_t t = at_type[w];
    bool cmpx = sub >= 0x48;
    if (pop_type(f) != t || load_int(f, ISO_RCX, f->depth, t)) return err_msg(f, "internal: atomic operand"); /* value / replacement */
    if (cmpx && (pop_type(f) != t || load_int(f, ISO_R8, f->depth, t))) return err_msg(f, "internal: atomic operand"); /* expected */
    if (pop_acc(f, WT_I32)) return 1;
    iso_insn zext;
    iso_mem m;
    if (atomic_addr(f, offset, &zext, &m)) return 1;
    if (emit_m2(f, zext, load_zx(ISO_RDX, m, sz))) return 1;
    if (cmpx) {
        int skip;
        if (new_label(f, &skip)) return 1;
        if (sz == ISO_S8 || sz == ISO_S16) EMIT(f, iso_emit_insn(e, iso_movzx(ISO_R8, ISO_R8, sz)));
        else if (sz == ISO_S32) EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_R8, ISO_R8, ISO_S32)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_RDX, ISO_R8, ISO_S64)));
        EMIT(f, emit_jcc(f, ISO_CC_NE, skip));
        if (emit_m2(f, zext, iso_mov_mr(m, ISO_RCX, sz))) return 1;
        if (bind_label(f, skip)) return err_msg(f, "label");
        return store_int(f, ISO_RDX, t);
    }
    unsigned op = (sub - 0x1e) / 7; /* add sub and or xor xchg */
    switch (op) {
    case 0: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RCX, ISO_RDX, ISO_S64))); break;
    case 1:
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_R8, ISO_RDX, ISO_S64)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_SUB, ISO_R8, ISO_RCX, ISO_S64)));
        EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_R8, ISO_S64)));
        break;
    case 2: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_AND, ISO_RCX, ISO_RDX, ISO_S64))); break;
    case 3: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_OR, ISO_RCX, ISO_RDX, ISO_S64))); break;
    case 4: EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RCX, ISO_RDX, ISO_S64))); break;
    default: break; /* xchg: the new value is the operand */
    }
    if (emit_m2(f, zext, iso_mov_mr(m, ISO_RCX, sz))) return 1;
    return store_int(f, ISO_RDX, t);
}

/* wait32/wait64/notify: the runtime (kestrel.thread.*) with the effective
 * address (64-bit); a negative result is a trap (out of bounds). */
static int atomic_wait_notify(fnctx *f, uint32_t sub, uint32_t offset)
{
    iso_emitter *e = f->e;
    int imp = sub == 0 ? f->notify_import : sub == 1 ? f->wait32_import : f->wait64_import;
    unsigned n = sub == 0 ? 2 : 3;
    if (imp < 0 || f->depth < n) return err_msg(f, "internal: wait/notify");
    uint32_t base = f->depth - n;
    if (load_int(f, ISO_RDI, base, WT_I32)) return 1;
    if (sub == 0) { if (load_int(f, ISO_RSI, base + 1, WT_I32)) return 1; }
    else if (load_int(f, ISO_RSI, base + 1, sub == 2 ? WT_I64 : WT_I32) || load_int(f, ISO_RDX, base + 2, WT_I64)) return 1;
    if (offset) {
        EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_R8, offset, ISO_S64)));
        EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RDI, ISO_R8, ISO_S64)));
    }
    f->depth = base;
    if (runtime_call(f, 16 + (unsigned)imp)) return 1;
    EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RAX, ISO_RAX, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_S, f->trap_label));
    return store_int(f, ISO_RAX, WT_I32);
}

static int atomic_op(fnctx *f, uint32_t sub, uint32_t offset)
{
    static const uint8_t ld[7] = { 0x28, 0x29, 0x2d, 0x2f, 0x31, 0x33, 0x35 };
    static const uint8_t st[7] = { 0x36, 0x37, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e };
    if (sub <= 2) return atomic_wait_notify(f, sub, offset);
    if (sub >= 0x10 && sub <= 0x16) return mem_load(f, ld[sub - 0x10], offset);
    if (sub >= 0x17 && sub <= 0x1d) return mem_store(f, st[sub - 0x17], offset);
    if (sub >= 0x1e && sub <= 0x4e) return atomic_rmw(f, sub, offset);
    return err_fmt(f, "internal: 0xfe %u", sub);
}

/* memory.init seg (dst, src, n): bounds against the segment's current length
 * and the memory size, then a byte loop from RODATA. */
static int mem_init(fnctx *f, uint32_t seg)
{
    iso_emitter *e = f->e;
    if (f->depth < 3 || !f->seg_src) return err_msg(f, "internal: memory.init");
    uint32_t base = f->depth - 3;
    if (load_int(f, ISO_RDI, base, WT_I32) || load_int(f, ISO_RSI, base + 1, WT_I32) || load_int(f, ISO_RDX, base + 2, WT_I32))
        return 1;
    f->depth = base;
    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RAX, iso_mem_m1(SEGLEN_OFF + 4 * (int32_t)seg), ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_R8, ISO_RSI, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_R8, ISO_RDX, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_R8, ISO_RAX, ISO_S64)));
    EMIT(f, emit_jcc(f, ISO_CC_A, f->trap_label));
    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RAX, iso_mem_m1(MEMSZ_OFF), ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_R8, ISO_RDI, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_R8, ISO_RDX, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_CMP, ISO_R8, ISO_RAX, ISO_S64)));
    EMIT(f, emit_jcc(f, ISO_CC_A, f->trap_label));
    int done, head;
    if (new_label(f, &done)) return 1;
    EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RDX, ISO_RDX, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_E, done));
    if (fuel_check(f, &head)) return 1;
    int32_t src = (int32_t)(ISO_W_RODATA_OFF + C_RODATA_SIZE + f->seg_src[seg]);
    if (emit_m2(f, iso_mov_rr(ISO_R11, ISO_RSI, ISO_S32), load_zx(ISO_RAX, iso_mem_m2(ISO_R11, src), ISO_S8))) return 1;
    if (emit_m2(f, iso_mov_rr(ISO_R11, ISO_RDI, ISO_S32), iso_mov_mr(iso_mem_m2(ISO_R11, (int32_t)ISO_W_HEAP_OFF), ISO_RAX, ISO_S8)))
        return 1;
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_ADD, ISO_RSI, 1, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_ADD, ISO_RDI, 1, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_SUB, ISO_RDX, 1, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_NE, head));
    if (bind_label(f, done)) return err_msg(f, "label");
    return 0;
}

/* ---- calls ----------------------------------------------------------------- */
static const uint8_t arg_regs[6] = { ISO_RDI, ISO_RSI, ISO_RDX, ISO_RCX, ISO_R8, ISO_R9 };

/* Load the `nparams` top operands into the System V argument registers
 * (integer args 1..6 in rdi, rsi, rdx, rcx, r8, r9; float args 1..8 in
 * xmm0..7), then pop them. */
/* Calls pass the parameters that do not fit (integer 7.., float 9..) on the
 * stack: extra k at [caller rsp - 24 - 8k]. The call puts its return address
 * at rsp - 8 and a fuel yield at the callee's entry (before its frame) its
 * own at rsp - 16; nothing else writes the domain stack in between. The
 * callee copies them after allocating its frame, whose top slots are kept
 * free for them (compile_function); the runtime reads them for imports. */
static unsigned extra_params(const wasm_functype *ft)
{
    unsigned ni = 0, nf = 0, x = 0;
    for (uint32_t i = 0; i < ft->nparams; i++) {
        if (is_float(ft->params[i])) { if (nf < 8) nf++; else x++; }
        else { if (ni < 6) ni++; else x++; }
    }
    return x;
}

static int call_args_ex(fnctx *f, const wasm_functype *ft, bool stack_ok)
{
    uint32_t base = f->depth - ft->nparams;
    unsigned ni = 0, nf = 0, x = 0;
    for (uint32_t i = 0; i < ft->nparams; i++) {
        uint8_t t = ft->params[i];
        if (f->types[base + i] != t) return err_msg(f, "internal: argument type");
        bool in_reg = is_float(t) ? nf < 8 : ni < 6;
        if (!in_reg) {
            if (!stack_ok) return err_fmt(f, "imported function with more than 6 integer or 8 float parameters is not supported");
            iso_mem dst = iso_mem_m3(-24 - 8 * (int32_t)x++);
            /* the operand slot's raw 64 bits, whatever the type */
            EMIT(f, iso_emit_insn(f->e, iso_mov_rm(ISO_RAX, slot_mem(f, base + i), ISO_S64)));
            EMIT(f, iso_emit_insn(f->e, iso_mov_mr(dst, ISO_RAX, ISO_S64)));
        } else if (is_float(t)) {
            if (load_flt(f, nf, base + i, t)) return 1;
            nf++;
        } else {
            if (load_int(f, arg_regs[ni], base + i, t)) return 1;
            ni++;
        }
    }
    f->depth = base;
    return 0;
}

static int call_args(fnctx *f, const wasm_functype *ft) { return call_args_ex(f, ft, true); }

static int call_result(fnctx *f, const wasm_functype *ft)
{
    if (ft->result == WT_VOID) return 0;
    if (is_float(ft->result)) return store_flt(f, 0, ft->result);
    return store_int(f, ISO_RAX, ft->result);
}

/* Direct call: Wasm function index. Imported functions go through the slot
 * table (slot 16 + import index). */
static int call_direct(fnctx *f, uint32_t index)
{
    wasm_module *m = f->m;
    wasm_functype *ft = &m->types[func_type_index(m, index)];
    if (index < m->nimported_funcs && ft->nparams > 12)
        return err_fmt(f, "imported function with more than 12 parameters is not supported");
    if (call_args_ex(f, ft, true)) return 1;
    if (index < m->nimported_funcs) { if (runtime_call(f, 16 + index)) return 1; }
    else EMIT(f, iso_emit_call(f->e, f->flabel[index - m->nimported_funcs]));
    return call_result(f, ft);
}

/* call_indirect: table index in eax, type `ti`. */
static int call_indirect(fnctx *f, uint32_t ti)
{
    wasm_module *m = f->m;
    wasm_functype *ft = &m->types[ti];
    iso_emitter *e = f->e;
    if (pop_acc(f, WT_I32)) return 1;
    /* bounds and type check; r12 = code offset */
    f->used_r12 = true;
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RAX, (int64_t)f->table_size, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_AE, f->trap_label));
    if (emit_m2(f, iso_imul_rri(ISO_R11, ISO_RAX, 8, ISO_S32), iso_mov_rm(ISO_RDX, iso_mem_m2(ISO_R11, (int32_t)ISO_W_TABLE_OFF), ISO_S64)))
        return 1; /* r11d = idx * 8 (zero-extended), entry = table[idx] */
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_R12, ISO_RDX, ISO_S32)));        /* code offset (zero-extended) */
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_ADD, ISO_R12, ISO_W_CODE_OFF, ISO_S32))); /* window offset */
    iso_insn shr32 = iso_shift(ISO_RDX, 5, 2, ISO_S64);
    shr32.imm = 32; /* iso_shift masks Wasm-style counts; the raw count here is 32 */
    EMIT(f, iso_emit_insn(e, shr32));                                            /* type id (high half) */
    if (f->native_casts) { /* only: an entry is there (type id + 1 != 0) */
        EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RDX, ISO_RDX, ISO_S64)));
        EMIT(f, emit_jcc(f, ISO_CC_E, f->trap_label));
    } else {
        EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RDX, (int64_t)ti + 1, ISO_S64)));
        EMIT(f, emit_jcc(f, ISO_CC_NE, f->trap_label));
    }
    if (call_args(f, ft)) return 1;
    int ret;
    if (new_label(f, &ret)) return 1;
    EMIT(f, iso_emit_push_label(e, ret, ISO_W_CODE_OFF)); /* return address (window offset) */
    EMIT(f, iso_emit_pib(e, ISO_R12, f->y_r12));
    if (emit_align(f)) return 1;           /* the return address is a bundle start */
    if (bind_label(f, ret)) return err_msg(f, "label");
    return call_result(f, ft);
}

static int emit_select(fnctx *f)
{
    if (f->depth < 3) return err_msg(f, "internal: select underflow");
    uint32_t base = f->depth - 3;
    uint8_t a = f->types[base], b = f->types[base + 1], c = f->types[base + 2];
    if (a != b || c != WT_I32) return err_msg(f, "internal: select types");
    iso_emitter *e = f->e;
    bool flt = is_float(a);
    if (flt) {
        if (load_flt(f, 1, base, a) || load_flt(f, 0, base + 1, b)) return 1;
        EMIT(f, iso_emit_insn(e, iso_op0f(0x7e, 1, ISO_RAX, ISO_S64, 1, 0x66))); /* movq rax, xmm1 (a bits) */
        EMIT(f, iso_emit_insn(e, iso_op0f(0x7e, 0, ISO_RDX, ISO_S64, 1, 0x66))); /* movq rdx, xmm0 (b bits) */
    } else {
        if (load_int(f, ISO_RAX, base, a) || load_int(f, ISO_RDX, base + 1, b)) return 1;
    }
    if (load_int(f, ISO_RCX, base + 2, WT_I32)) return 1;
    f->depth = base;
    EMIT(f, iso_emit_insn(e, iso_test_rr(ISO_RCX, ISO_RCX, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_cmov(ISO_CC_E, ISO_RAX, ISO_RDX, flt ? ISO_S64 : size_of(a)))); /* cond == 0 -> b */
    if (flt) EMIT(f, iso_emit_insn(e, iso_op0f(0x6e, 0, ISO_RAX, ISO_S64, 1, 0x66))); /* movq xmm0, rax */
    if (flt) return store_flt(f, 0, a);
    return store_int(f, ISO_RAX, a);
}

/* ---- body reader ----------------------------------------------------------- */
typedef struct {
    const uint8_t *p;
    size_t n, pos;
} brd;
static int bu8(brd *r, uint8_t *v) { if (r->pos >= r->n) return -1; *v = r->p[r->pos++]; return 0; }
static int buleb(brd *r, uint32_t *v)
{
    uint32_t res = 0;
    for (int i = 0; i < 5; i++) {
        uint8_t b;
        if (bu8(r, &b)) return -1;
        res |= (uint32_t)(b & 0x7f) << (7 * i);
        if (!(b & 0x80)) { *v = res; return 0; }
    }
    return -1;
}
static int bsleb(brd *r, int64_t *v)
{
    int64_t res = 0;
    for (int i = 0; i < 10; i++) {
        uint8_t b;
        if (bu8(r, &b)) return -1;
        res |= (int64_t)((uint64_t)(b & 0x7f) << (7 * i));
        if (!(b & 0x80)) {
            int shift = 7 * (i + 1);
            if (shift < 64 && (b & 0x40)) res |= (int64_t)(~(uint64_t)0 << shift);
            *v = res;
            return 0;
        }
    }
    return -1;
}

/* Label of branch depth l (loop: the fuel-check head, else the block end). */
static int label_for(fnctx *f, uint32_t l)
{
    frame *c = &f->ctrl[f->csp - 1 - l];
    return c->kind == 3 ? c->head_label : c->end_label;
}

/* Move the branch result (if the target has one) into the target's slot. */
static int move_branch_value(fnctx *f, uint32_t l)
{
    frame *c = &f->ctrl[f->csp - 1 - l];
    if (c->kind == 3 || c->result == WT_VOID) return 0;
    uint8_t t = pop_type(f);
    if (t != c->result) return err_msg(f, "internal: branch result type");
    uint32_t k = c->height; /* operand slot index at the target (slot_mem adds the locals) */
    if (is_float(t)) {
        if (load_flt(f, 0, f->depth, t)) return 1;
        return store_flt_at(f, 0, t, k);
    }
    if (load_int(f, ISO_RAX, f->depth, t)) return 1;
    return store_int_at(f, ISO_RAX, t, k);
}

static int global_type(fnctx *f, uint32_t gi)
{
    wasm_module *m = f->m;
    uint32_t n = imported_count(m, WASM_EXT_GLOBAL);
    if (gi < n) return (uint8_t)m->imports[gi].gtype; /* unreachable: imported globals are rejected */
    return (uint8_t)m->globals[gi - n].type;
}

/* ---- function body ------------------------------------------------------- */
static int compile_body(fnctx *f)
{
    wasm_module *m = f->m;
    const wasm_func *wf = &m->bodies[f->func_index];
    wasm_functype *ft = &m->types[wf->type];
    brd r = { wf->body, wf->body_size, 0 };
    int rc = 1;
    if (push_frame(f, 0, ft->result)) return 1;

    f->gone = UINT32_MAX;
    uint8_t op = 0;
    for (;;) {
        if (f->gone_read) return err_fmt(f, "internal: an operand taken twice (opcode 0x%02x)", op);
        f->gone = UINT32_MAX;
        if (bu8(&r, &op)) return err_msg(f, "internal: truncated body");
        frame *c = top(f);
        bool dead = c->unreachable;
        uint32_t imm;
        switch (op) {
        case 0xfc: { /* trunc_sat, memory.copy, memory.fill */
            uint32_t sub;
            if (buleb(&r, &sub)) return err_msg(f, "internal: 0xfc");
            if (sub == 10 || sub == 11) {
                uint8_t m0, m1;
                if (bu8(&r, &m0) || (sub == 10 && bu8(&r, &m1))) return err_msg(f, "internal: memory");
                if (!dead && mem_bulk(f, sub == 11)) return 1;
            } else if (sub <= 7) {
                if (!dead && trunc_sat(f, sub)) return 1;
            } else if (sub == 8 || sub == 9) {
                uint32_t seg;
                uint8_t m0;
                if (buleb(&r, &seg) || (sub == 8 && bu8(&r, &m0))) return err_msg(f, "internal: data index");
                if (!dead && sub == 8 && mem_init(f, seg)) return 1;
                if (!dead && sub == 9) EMIT(f, iso_emit_insn(f->e, iso_grp1_mem(4, iso_mem_m1(SEGLEN_OFF + 4 * (int32_t)seg), 0, ISO_S32)));
            } else return err_fmt(f, "internal: 0xfc %u", sub);
            break;
        }
        case 0xfe: { /* atomics */
            uint32_t sub, align, offset;
            if (buleb(&r, &sub)) return err_msg(f, "internal: 0xfe");
            if (sub == 3) { uint8_t z; if (bu8(&r, &z)) return err_msg(f, "internal: fence"); break; } /* fence: nothing to order */
            if (buleb(&r, &align) || buleb(&r, &offset)) return err_msg(f, "internal: memarg");
            if (!dead && atomic_op(f, sub, offset)) return 1;
            break;
        }
        case 0x00: /* unreachable */
            if (!dead) EMIT(f, iso_emit_ud2(f->e));
            c->unreachable = true;
            break;
        case 0x01: break; /* nop */
        case 0x02: case 0x03: case 0x04: { /* block loop if */
            uint8_t bt;
            if (bu8(&r, &bt)) return err_msg(f, "internal: block type");
            if (op == 0x04 && !dead) {
                if (pop_acc(f, WT_I32)) return 1;
                EMIT(f, iso_emit_insn(f->e, iso_test_rr(ISO_RAX, ISO_RAX, ISO_S32)));
            }
            if (push_frame(f, op, bt)) return 1;
            frame *nf = top(f);
            if (new_label(f, &nf->end_label)) return 1;
            nf->head_label = -1;
            if (op == 0x04) {
                if (new_label(f, &nf->else_label)) return 1;
            } else if (op == 0x03) {
                int head;
                if (dead) {
                    if (new_label(f, &head) || bind_label(f, head)) return err_msg(f, "label");
                } else if (fuel_check(f, &head)) return 1;
                nf->head_label = head;
            }
            if (op == 0x04 && !dead) {
                /* false: jump over the then branch to the else branch; without
                   one, else_label is bound at the end (void results only) */
                EMIT(f, emit_jcc(f, ISO_CC_E, nf->else_label));
            }
            break;
        }
        case 0x05: { /* else */
            if (c->kind != 4) return err_msg(f, "internal: else without if");
            if (!dead) EMIT(f, emit_jmp(f, c->end_label));
            if (bind_label(f, c->else_label)) return err_msg(f, "label");
            c->kind = 5;
            c->unreachable = false;
            f->depth = c->height; /* the else branch starts at the if's height */
            break;
        }
        case 0x0b: { /* end */
            if (f->csp == 1) { /* function end */
                if (!dead && ft->result != WT_VOID && pop_acc(f, ft->result)) return 1;
                if (!dead) EMIT(f, emit_jmp(f, f->epilogue_label));
                rc = 0;
                goto out;
            }
            if (c->kind == 4 && !iso_label_bound(f->e, c->else_label) && bind_label(f, c->else_label))
                return err_msg(f, "label"); /* if without else: bind the unused label */
            if (bind_label(f, c->end_label)) return err_msg(f, "label");
            f->csp--;
            f->depth = c->height + (c->result != WT_VOID ? 1 : 0); /* dead blocks leave a stale depth */
            break;
        }
        case 0x0c: case 0x0d: { /* br br_if */
            if (buleb(&r, &imm)) return err_msg(f, "internal: label");
            if (imm >= f->csp - 1) return err_msg(f, "internal: bad label");
            if (!dead) {
                if (op == 0x0d) {
                    if (pop_acc(f, WT_I32)) return 1; /* condition */
                    EMIT(f, iso_emit_insn(f->e, iso_test_rr(ISO_RAX, ISO_RAX, ISO_S32)));
                    frame *tc = &f->ctrl[f->csp - 1 - imm];
                    if (move_branch_value(f, imm)) return 1;
                    if (tc->kind != 3 && tc->result != WT_VOID) { /* the value stays (it is in rax / xmm0) */
                        if (push_type(f, tc->result)) return 1;
                        if (!is_float(tc->result) && set_pending(f, P_REG, ISO_RAX, 0, 0)) return 1;
                    }
                    EMIT(f, emit_jcc(f, ISO_CC_NE, label_for(f, imm)));
                } else {
                    if (move_branch_value(f, imm)) return 1;
                    EMIT(f, emit_jmp(f, label_for(f, imm)));
                    c->unreachable = true;
                }
            } else if (op == 0x0c) {
                c->unreachable = true;
            }
            break;
        }
        case 0x0e: { /* br_table */
            uint32_t n, def;
            if (buleb(&r, &n)) return err_msg(f, "internal: br_table");
            uint32_t *labels = malloc((size_t)n * sizeof(uint32_t));
            if (!labels) return err_msg(f, "out of memory");
            bool bad = false;
            for (uint32_t i = 0; i < n; i++) bad |= buleb(&r, &labels[i]) != 0;
            bad |= buleb(&r, &def) != 0;
            if (bad || def >= f->csp - 1) { free(labels); return err_msg(f, "internal: br_table"); }
            if (!dead) {
                if (pop_acc(f, WT_I32)) { free(labels); return 1; }
                for (uint32_t i = 0; i < n; i++) {
                    if (labels[i] >= f->csp - 1) { free(labels); return err_msg(f, "internal: br_table label"); }
                    EMIT(f, iso_emit_insn(f->e, iso_alu_ri(ISO_CMP, ISO_RAX, i, ISO_S32)));
                    EMIT(f, emit_jcc(f, ISO_CC_E, label_for(f, labels[i])));
                }
                if (move_branch_value(f, def)) { free(labels); return 1; }
                EMIT(f, emit_jmp(f, label_for(f, def)));
            }
            free(labels);
            c->unreachable = true;
            break;
        }
        case 0x0f: /* return */
            if (!dead) {
                if (ft->result != WT_VOID && pop_acc(f, ft->result)) return 1;
                EMIT(f, emit_jmp(f, f->epilogue_label));
            }
            c->unreachable = true;
            break;
        case 0x10: if (buleb(&r, &imm)) return err_msg(f, "internal: call"); if (!dead && call_direct(f, imm)) return 1; break;
        case 0x11: {
            uint32_t tbl;
            if (buleb(&r, &imm) || buleb(&r, &tbl)) return err_msg(f, "internal: call_indirect");
            if (!dead && call_indirect(f, imm)) return 1;
            break;
        }
        case 0x1a: if (!dead) pop_type(f); break;
        case 0x1b: if (!dead && emit_select(f)) return 1; break;
        case 0x20: case 0x21: case 0x22: {
            if (buleb(&r, &imm)) return err_msg(f, "internal: local");
            if (!dead) {
                if (op == 0x20) { if (local_get(f, imm)) return 1; }
                else if (local_set(f, imm, op == 0x22)) return 1;
            }
            break;
        }
        case 0x23: case 0x24: {
            if (buleb(&r, &imm)) return err_msg(f, "internal: global");
            if (!dead) {
                uint8_t t = global_type(f, imm);
                if (op == 0x23) { if (global_get(f, imm, t)) return 1; }
                else if (global_set(f, imm, t)) return 1;
            }
            break;
        }
        case 0x3f: case 0x40: { /* memory.size / memory.grow */
            uint8_t mi = 0;
            if (bu8(&r, &mi)) return err_msg(f, "internal: memory");
            if (!dead) {
                iso_emitter *e = f->e;
                if (op == 0x3f) {
                    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RAX, iso_mem_m1(MEMSZ_OFF), ISO_S32)));
                    EMIT(f, iso_emit_insn(e, iso_shift(ISO_RAX, 5, 16, ISO_S32))); /* bytes -> pages */
                    if (store_int(f, ISO_RAX, WT_I32)) return 1;
                } else {
                    if (flush(f)) return err_msg(f, "emitter failure"); /* the delta must be in its slot (below) */
                    if (pop_acc(f, WT_I32)) return 1;
                    /* The delta stays in its operand slot: the trampoline zeroes every
                     * argument register on return (KST-104), so it is re-read from the
                     * slot after the call and before the result takes the slot. */
                    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RDI, ISO_RAX, ISO_S32)));
                    if (runtime_call(f, 16 + (unsigned)f->grow_import)) return 1;
                    int no;
                    if (new_label(f, &no)) return 1;
                    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RCX, ISO_RAX, ISO_S32)));              /* old pages (or -1) */
                    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RAX, -1, ISO_S32)));
                    EMIT(f, emit_jcc(f, ISO_CC_E, no));
                    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RDX, iso_mem_m1(MEMSZ_OFF), ISO_S64))); /* old bytes */
                    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RDI, slot_mem(f, f->depth), ISO_S32)));  /* delta */
                    EMIT(f, iso_emit_insn(e, iso_shift(ISO_RDI, 4, 16, ISO_S64)));               /* delta bytes */
                    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_ADD, ISO_RDX, ISO_RDI, ISO_S64)));
                    EMIT(f, iso_emit_insn(e, iso_mov_mr(iso_mem_m1(MEMSZ_OFF), ISO_RDX, ISO_S32)));
                    if (bind_label(f, no)) return err_msg(f, "label");
                    if (store_int(f, ISO_RCX, WT_I32)) return 1;
                }
            }
            break;
        }
        default: break;
        }
        if (op <= 0x27 || op == 0x3f || op == 0x40 || op == 0xfc || op == 0xfe) continue; /* handled by the switch */
        if (op >= 0x28 && op <= 0x3e) {
            uint32_t align, offs;
            if (buleb(&r, &align) || buleb(&r, &offs)) return err_msg(f, "internal: memory op");
            if (!dead) {
                if (op >= 0x36) { if (mem_store(f, op, offs)) return 1; }
                else if (mem_load(f, op, offs)) return 1;
            }
            continue;
        }
        if (op >= 0x41 && op <= 0x44) {
            int64_t v = 0;
            uint8_t bytes[8];
            if (op <= 0x42 ? bsleb(&r, &v) : r.pos + (op == 0x43 ? 4 : 8) > r.n) return err_msg(f, "internal: const");
            if (op > 0x42) memcpy(bytes, r.p + r.pos, op == 0x43 ? 4 : 8), r.pos += op == 0x43 ? 4 : 8;
            else memcpy(bytes, &v, 8);
            uint64_t bits = 0;
            memcpy(&bits, bytes, op == 0x43 ? 4 : 8);
            if (!dead) {
                static const uint8_t ct[4] = { WT_I32, WT_I64, WT_F32, WT_F64 };
                if (push_const(f, ct[op - 0x41], bits)) return 1;
            }
            continue;
        }
        if (!dead) {
            uint8_t t = f->depth ? f->types[f->depth - 1] : WT_NONE;
            if (op >= 0xa7 && op <= 0xbf) { if (convert(f, op)) return 1; }
            else if (op >= 0x5b && op <= 0x66) { if (flt_cmp(f, op)) return 1; }
            else if (op >= 0x8b && op <= 0xa6) {
                unsigned k = op - (t == WT_F64 ? 0x99 : 0x8b);
                if (k >= 7) { if (flt_binop(f, op, t)) return 1; }
                else if (flt_unop(f, op)) return 1;
            } else if (op >= 0xc0 && op <= 0xc4) {
                if (sign_ext(f, op)) return 1;
            } else if (op == 0x45 || op == 0x50 || (op >= 0x67 && op <= 0x69) || (op >= 0x79 && op <= 0x7b)) {
                if (int_unop(f, op)) return 1;
            } else if ((op >= 0x46 && op <= 0x4f) || (op >= 0x51 && op <= 0x5a) || (op >= 0x6a && op <= 0x78) ||
                       (op >= 0x7c && op <= 0x8a)) {
                if (int_binop(f, op, t == WT_I64 ? 64 : 32)) return 1;
            } else {
                return err_fmt(f, "internal: unsupported opcode 0x%02x", op);
            }
        }
    }
out:
    return rc;
}

/* ---- one function ----------------------------------------------------------- */
static int init_fnctx(fnctx *f, wasm_module *m, iso_emitter *e, int *flabel, char *err, size_t es)
{
    memset(f, 0, sizeof *f);
    f->m = m;
    f->e = e;
    f->flabel = flabel;
    f->err = err;
    f->es = es;
    f->grow_import = -1;
    f->copy_import = f->fill_import = -1;
    f->args_import = -1;
    f->wait32_import = f->wait64_import = f->notify_import = -1;
    f->gone = UINT32_MAX;
    f->trap_label = iso_label_new(e);
    f->epilogue_label = iso_label_new(e);
    f->y_r11 = iso_label_new(e);
    f->y_r12 = iso_label_new(e);
    if (f->trap_label < 0 || f->epilogue_label < 0 || f->y_r11 < 0 || f->y_r12 < 0) return -1;
    return 0;
}

static void free_fnctx(fnctx *f)
{
    free(f->lreg);
    f->lreg = NULL;
    free(f->types);
    free(f->ctrl);
    free(f->stubs);
}

/* Function epilogue, trap and yield stubs; binds the epilogue label. */
static int finish_function(fnctx *f, uint32_t framesize)
{
    iso_emitter *e = f->e;
    if (bind_label(f, f->epilogue_label)) return err_msg(f, "label");
    for (int j = 0; j < 3; j++) /* the caller's values of the registers it used */
        for (uint32_t i = 0; f->lreg && i < f->nlocals; i++)
            if (f->lreg[i] == cs_regs[j]) {
                EMIT(f, iso_emit_insn(e, iso_mov_rm(cs_regs[j], iso_mem_m3((int32_t)(f->csave + 8 * j)), ISO_S64)));
                break;
            }
    if (framesize) EMIT(f, iso_emit_rsp_free(e, framesize));
    EMIT(f, iso_emit_return(e, f->y_r11));
    if (bind_label(f, f->trap_label)) return err_msg(f, "label");
    EMIT(f, iso_emit_ud2(e));
    for (uint32_t i = 0; i < f->nstubs; i++) {
        EMIT(f, iso_emit_yield_call(e, f->stubs[i].yield_label));
        EMIT(f, iso_emit_jmp(e, f->stubs[i].head_label));
    }
    EMIT(f, iso_emit_yield_call(e, f->y_r11));
    EMIT(f, iso_emit_pib_resume(e, ISO_R11, f->y_r11));
    if (f->used_r12) {
        EMIT(f, iso_emit_yield_call(e, f->y_r12));
        EMIT(f, iso_emit_pib_resume(e, ISO_R12, f->y_r12));
    }
    return 0;
}

static int compile_function(fnctx *f, uint32_t index)
{
    wasm_module *m = f->m;
    const wasm_func *wf = &m->bodies[index];
    wasm_functype *ft = &m->types[wf->type];
    iso_emitter *e = f->e;
    f->func_index = index;
    f->nlocals = ft->nparams + wf->nlocals;
    f->max_stack = wf->max_stack ? wf->max_stack : 1;
    unsigned extra = extra_params(ft);   /* stack-passed parameters: the frame's top slots */
    uint32_t framesize = 8 * (f->nlocals + f->max_stack + 3 + (extra ? extra + 1 : 0));
    f->csave = 8 * (f->nlocals + f->max_stack);
    /* the most used integer locals into rbx, rbp, r13 */
    f->lreg = malloc(f->nlocals ? f->nlocals : 1);
    if (!f->lreg) return err_msg(f, "out of memory");
    memset(f->lreg, ISO_NONE, f->nlocals ? f->nlocals : 1);
    for (int j = 0; j < 3 && wf->local_uses; j++) {
        uint32_t best = UINT32_MAX, bu = 2; /* used at least 3 times */
        for (uint32_t i = 0; i < f->nlocals; i++) {
            uint8_t t = local_type(f, i);
            if ((t == WT_I32 || t == WT_I64) && f->lreg[i] == ISO_NONE && wf->local_uses[i] > bu) best = i, bu = wf->local_uses[i];
        }
        if (best == UINT32_MAX) break;
        f->lreg[best] = cs_regs[j];
    }
    if (framesize % 16 == 0) framesize += 8; /* rsp % 16 == 0 at call sites */
    f->framesize = framesize;
    f->types = calloc(f->max_stack, 1);
    if (!f->types) return err_msg(f, "out of memory");

    if (iso_emit_align(e)) return err_msg(f, "emitter failure");
    f->code_off = (uint32_t)iso_emit_pos(e);
    if (bind_label(f, f->flabel[index])) return err_msg(f, "label");
    int head;
    if (fuel_check(f, &head)) return 1; /* first: call targets must be fuel-check heads */
    if (framesize) EMIT(f, iso_emit_rsp_alloc(e, framesize));
    for (int j = 0; j < 3; j++) /* the caller's values of the registers this function uses */
        for (uint32_t i = 0; i < f->nlocals; i++)
            if (f->lreg[i] == cs_regs[j]) {
                EMIT(f, iso_emit_insn(e, iso_mov_mr(iso_mem_m3((int32_t)(f->csave + 8 * j)), cs_regs[j], ISO_S64)));
                break;
            }
    /* parameters into their slots; stack-passed ones (extra k at
     * [rsp + framesize - 16 - 8k]) lie in the reserved top slots */
    unsigned ni = 0, nf = 0, x = 0;
    for (uint32_t i = 0; i < ft->nparams; i++) {
        uint8_t t = ft->params[i];
        iso_mem dst = iso_mem_m3((int32_t)(8 * i));
        bool in_reg = is_float(t) ? nf < 8 : ni < 6;
        uint8_t lr = f->lreg[i];
        if (!in_reg) {
            iso_mem src = iso_mem_m3((int32_t)framesize - 16 - 8 * (int32_t)x++);
            EMIT(f, iso_emit_insn(e, iso_mov_rm(lr != ISO_NONE ? lr : ISO_RAX, src, ISO_S64)));
            if (lr == ISO_NONE) EMIT(f, iso_emit_insn(e, iso_mov_mr(dst, ISO_RAX, ISO_S64)));
        } else if (is_float(t)) {
            EMIT(f, iso_emit_insn(e, iso_op0f_mem(0x11, 0, nf, dst, t == WT_F32 ? ISO_S32 : ISO_S64, 0, t == WT_F32 ? 0xf3 : 0xf2)));
            nf++;
        } else {
            if (lr != ISO_NONE) EMIT(f, iso_emit_insn(e, iso_mov_rr(lr, arg_regs[ni], size_of(t))));
            else EMIT(f, iso_emit_insn(e, iso_mov_mr(dst, arg_regs[ni], size_of(t))));
            ni++;
        }
    }
    int rc = compile_body(f);
    if (!rc) rc = finish_function(f, framesize);
    free_fnctx(f);
    return rc;
}

/* Copy one data segment: `len` bytes from RODATA (src) to linear memory (dst). */
static int copy_loop(fnctx *f, int32_t src, int32_t dst, uint32_t len)
{
    iso_emitter *e = f->e;
    int head;
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RCX, ISO_RCX, ISO_S32))); /* ecx = 0 */
    if (fuel_check(f, &head)) return 1;
    if (emit_m2(f, iso_mov_rr(ISO_R11, ISO_RCX, ISO_S32), iso_mov_rm(ISO_RAX, iso_mem_m2(ISO_R11, src), ISO_S8))) return 1;
    if (emit_m2(f, iso_mov_rr(ISO_R11, ISO_RCX, ISO_S32), iso_mov_mr(iso_mem_m2(ISO_R11, dst), ISO_RAX, ISO_S8))) return 1;
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_ADD, ISO_RCX, 1, ISO_S32))); /* inc ecx (zero-extends) */
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RCX, len, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_B, head));
    return 0;
}

static int emit_main_args(fnctx *f, int main_func);

/* Threads: the task's block of mutable globals (at the thread pointer) gets
 * the initial values (kept at GLOBALS_OFF, never written in this mode). */
static int init_task_globals(fnctx *f)
{
    if (!f->threads) return 0;
    for (uint32_t i = 0; i < f->m->nglobals; i++) {
        if (!f->m->globals[i].mutable_) continue;
        EMIT(f, iso_emit_insn(f->e, iso_mov_rm(ISO_RAX, iso_mem_m1(GLOBALS_OFF + 8 * (int32_t)i), ISO_S64)));
        if (load_tp(f) || emit_m2(f, iso_mov_rr(ISO_R11, ISO_R11, ISO_S32), iso_mov_mr(iso_mem_m2(ISO_R11, 8 * (int32_t)i), ISO_RAX, ISO_S64)))
            return 1;
    }
    return 0;
}

/* Threads: entry of a task made by wasi.thread-spawn. rdi = tid | start_arg << 32;
 * calls wasi_thread_start(tid, start_arg). */
static int compile_thread_entry(fnctx *f, uint32_t *code_off, int start_func)
{
    iso_emitter *e = f->e;
    f->func_index = 0;
    f->nlocals = 0;
    f->max_stack = 4;
    f->framesize = 0;
    f->types = calloc(f->max_stack, 1);
    if (!f->types) return err_msg(f, "out of memory");
    if (iso_emit_align(e)) return err_msg(f, "emitter failure");
    *code_off = (uint32_t)iso_emit_pos(e);
    int head;
    if (fuel_check(f, &head)) return 1;
    if (init_task_globals(f)) return 1; /* rax, r11 only: rdi survives */
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RSI, ISO_RDI, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_shift(ISO_RSI, 5, 32, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RDI, ISO_RDI, ISO_S32)));
    EMIT(f, iso_emit_call(e, f->flabel[start_func - f->m->nimported_funcs]));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RAX, ISO_RAX, ISO_S32)));
    return finish_function(f, 0);
}

/* The synthetic entry: data segments, start function, main/_start. */
static int compile_entry(fnctx *f, uint32_t *code_off, int main_func, bool has_start, uint32_t start,
                        const uint32_t *seg_src, const uint32_t *seg_dst, const uint32_t *seg_len, uint32_t nseg)
{
    wasm_module *m = f->m;
    iso_emitter *e = f->e;
    f->func_index = 0;
    f->nlocals = 0;
    f->max_stack = 4;
    f->framesize = 0;
    f->types = calloc(f->max_stack, 1);
    if (!f->types) return err_msg(f, "out of memory");
    if (iso_emit_align(e)) return err_msg(f, "emitter failure");
    *code_off = (uint32_t)iso_emit_pos(e);
    int head;
    if (fuel_check(f, &head)) return 1;
    if (init_task_globals(f)) return 1;
    for (uint32_t i = 0; i < nseg; i++)
        if (seg_len[i] && copy_loop(f, (int32_t)(ISO_W_RODATA_OFF + C_RODATA_SIZE + seg_src[i]), (int32_t)(ISO_W_HEAP_OFF + seg_dst[i]),
                                   seg_len[i])) return 1;
    if (has_start) EMIT(f, iso_emit_call(e, f->flabel[start - m->nimported_funcs]));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RAX, ISO_RAX, ISO_S32))); /* exit code 0 */
    if (main_func >= 0 && !emit_main_args(f, main_func))
        EMIT(f, iso_emit_call(e, f->flabel[main_func - m->nimported_funcs]));
    return finish_function(f, 0);
}

/* main(argc, argv) (KST-105): the entry grows the linear memory by one page
 * for the argument block (kestrel.mem.grow), lets the runtime write it
 * (kestrel.args.load) and calls main(argc, argv) with the block's offset as
 * argv. Without memory, when the grow fails or when the block does not fit,
 * main gets (0, 0). Returns 1 when the call was emitted. */
static int emit_main_args(fnctx *f, int main_func)
{
    wasm_module *m = f->m;
    wasm_functype *ft = &m->types[func_type_index(m, (uint32_t)main_func)];
    if (ft->nparams != 2 || ft->params[0] != WT_I32 || ft->params[1] != WT_I32) return 0;
    if (f->grow_import < 0 || f->args_import < 0) return err_msg(f, "main(argc, argv) needs a memory");
    iso_emitter *e = f->e;
    int no, done;
    if (new_label(f, &no) || new_label(f, &done)) return 1;
    /* A runtime call zeroes every argument register on return, so the block's
     * offset lives in a one-word frame for the second call. */
    EMIT(f, iso_emit_rsp_alloc(e, 16));
    EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RDI, 1, ISO_S32)));
    EMIT(f, iso_emit_runtime_call(e, 16 + (unsigned)f->grow_import));            /* old pages in rax */
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RAX, -1, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_E, no));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RDI, ISO_RAX, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_shift(ISO_RDI, 4, 16, ISO_S64)));               /* buf = old size in bytes */
    EMIT(f, iso_emit_insn(e, iso_mov_mr(iso_mem_m3(0), ISO_RDI, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_mov_ri(ISO_RSI, 65536, ISO_S32)));
    EMIT(f, iso_emit_runtime_call(e, 16 + (unsigned)f->args_import));
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_CMP, ISO_RAX, 0, ISO_S32)));
    EMIT(f, emit_jcc(f, ISO_CC_L, no));
    /* argc = [buf], argv = buf + 4 */
    EMIT(f, iso_emit_insn(e, iso_mov_rm(ISO_RDX, iso_mem_m3(0), ISO_S64)));
    if (emit_m2(f, iso_mov_rr(ISO_R11, ISO_RDX, ISO_S32), iso_mov_rm(ISO_RAX, iso_mem_m2(ISO_R11, (int32_t)ISO_W_HEAP_OFF), ISO_S32))) return 1;
    EMIT(f, iso_emit_insn(e, iso_alu_ri(ISO_ADD, ISO_RDX, 4, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RSI, ISO_RDX, ISO_S64)));
    EMIT(f, iso_emit_insn(e, iso_mov_rr(ISO_RDI, ISO_RAX, ISO_S32)));
    EMIT(f, emit_jmp(f, done));
    if (bind_label(f, no)) return err_msg(f, "label");
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RDI, ISO_RDI, ISO_S32)));
    EMIT(f, iso_emit_insn(e, iso_alu_rr(ISO_XOR, ISO_RSI, ISO_RSI, ISO_S32)));
    if (bind_label(f, done)) return err_msg(f, "label");
    EMIT(f, iso_emit_rsp_free(e, 16));
    EMIT(f, iso_emit_call(e, f->flabel[main_func - m->nimported_funcs]));
    return 1;
}

/* ---- signature strings --------------------------------------------------- */
static void sig_string(const wasm_functype *ft, char *out, size_t n)
{
    size_t k = 0;
    k += (size_t)snprintf(out + k, n - k, "%c:", ft->result == WT_VOID ? 'v' : ft->result == WT_I32 ? 'i' : ft->result == WT_I64 ? 'l'
                             : ft->result == WT_F32 ? 'f' : 'd');
    for (uint32_t i = 0; i < ft->nparams && k < n; i++)
        k += (size_t)snprintf(out + k, n - k, "%c", ft->params[i] == WT_I32 ? 'i' : ft->params[i] == WT_I64 ? 'l'
                               : ft->params[i] == WT_F32 ? 'f' : 'd');
}

/* ---- module -------------------------------------------------------------- */
int iso_wasm_compile(const uint8_t *wasm, size_t size, const iso_wasm_options *opt, uint8_t **kxe, size_t *kxe_size,
                     char *err, size_t errsize)
{
    wasm_module m;
    size_t off;
    iso_emitter *e = NULL;
    kxe_image *im = NULL;
    int *flabels = NULL;
    uint32_t *fcode = NULL, *seg_src = NULL, *seg_dst = NULL, *seg_len = NULL;
    fnctx f;
    uint8_t *rodata = NULL, *data = NULL, *table = NULL;
    int rc = 1;
    *kxe = NULL;
    *kxe_size = 0;
    if (err && errsize) err[0] = 0;
    iso_wasm_options defaults_opt = { 0, NULL, 0, NULL };
    if (!opt) opt = &defaults_opt;

    if (wasm_parse(wasm, size, &m, err, errsize, &off)) return 1;
    if (wasm_validate(&m, err, errsize, &off)) goto out;
    for (uint32_t i = 0; i < m.nimports; i++) {
        if (m.imports[i].kind != WASM_EXT_FUNC) {
            snprintf(err, errsize, "import %s.%s: only imported functions are supported (no imported memories, tables or globals)",
                     m.imports[i].module, m.imports[i].name);
            goto out;
        }
    }
    if (m.nimports > 8000) { snprintf(err, errsize, "too many imports (%u)", m.nimports); goto out; }
    uint32_t pages = m.has_memory ? m.memory.initial : 0;
    uint32_t max_pages = m.has_memory && m.memory.has_max ? m.memory.max : (ISO_W_HEAP_MAX / 65536);
    if ((uint64_t)max_pages * 65536 > ISO_W_HEAP_MAX) {
        snprintf(err, errsize, "memory.max of %u pages exceeds the %u MiB the isolator supports", m.memory.max, ISO_W_HEAP_MAX >> 20);
        goto out;
    }
    if (m.nglobals > MAX_GLOBALS) { snprintf(err, errsize, "too many globals (%u, limit %u)", m.nglobals, MAX_GLOBALS); goto out; }
    uint64_t rodata_bytes = 0;
    for (uint32_t i = 0; i < m.ndatas; i++) rodata_bytes += m.datas[i].size;
    if (rodata_bytes > 16u * 1024 * 1024) { snprintf(err, errsize, "data segments total %llu bytes (limit 16 MiB)", (unsigned long long)rodata_bytes); goto out; }
    if (m.ntables && m.tables[0].initial > 0x1000000) { snprintf(err, errsize, "table too large (%u entries)", m.tables[0].initial); goto out; }
    for (uint32_t i = 0; i < m.nelems; i++) {
        if ((uint64_t)m.elems[i].offset + m.elems[i].nfuncs > m.tables[0].initial) {
            snprintf(err, errsize, "element segment %u: %u entries at %u exceed the table size %u", i, m.elems[i].nfuncs, m.elems[i].offset,
                     m.tables[0].initial);
            goto out;
        }
        for (uint32_t j = 0; j < m.elems[i].nfuncs; j++)
            if (m.elems[i].funcs[j] < m.nimported_funcs) {
                snprintf(err, errsize, "element segment %u: imported function %u cannot be placed in a table", i, m.elems[i].funcs[j]);
                goto out;
            }
    }

    /* ---- code ---- */
    e = iso_emit_new();
    im = kxe_image_new();
    if (!e || !im) { snprintf(err, errsize, "out of memory"); goto out; }
    if (iso_emit_bundle0(e)) { snprintf(err, errsize, "emitter failure"); goto out; }
    flabels = calloc(m.nfuncs ? m.nfuncs : 1, sizeof(int));
    if (!flabels) { snprintf(err, errsize, "out of memory"); goto out; }
    for (uint32_t i = 0; i < m.nfuncs; i++) flabels[i] = iso_label_new(e);
    fcode = calloc(m.nfuncs ? m.nfuncs : 1, sizeof(uint32_t));
    if (!fcode) { snprintf(err, errsize, "out of memory"); goto out; }
    int grow_import = -1;
    if (m.has_memory) {
        grow_import = (int)m.nimports; /* first synthetic import */
    }
    uint32_t table_size = m.ntables ? m.tables[0].initial : 0;
    /* entry function, data segments and the synthetic imports: grow, copy,
     * fill, [args], [wait32, wait64, notify] */
    int main_func = -1;
    for (uint32_t i = 0; i < m.nexports && main_func < 0; i++) {
        if (m.exports[i].kind != WASM_EXT_FUNC || (strcmp(m.exports[i].name, "_start") && strcmp(m.exports[i].name, "main"))) continue;
        wasm_functype *ft = &m.types[func_type_index(&m, m.exports[i].index)];
        if (ft->nparams == 0 || (ft->nparams == 2 && ft->params[0] == WT_I32 && ft->params[1] == WT_I32)) main_func = (int)m.exports[i].index;
    }
    bool main_args = main_func >= 0 && m.types[func_type_index(&m, (uint32_t)main_func)].nparams == 2;
    int args_import = main_args && m.has_memory ? grow_import + 3 : -1;
    if (main_args && !m.has_memory) { snprintf(err, errsize, "main(argc, argv) needs a memory"); goto out; }
    bool threads = m.has_memory && m.memory.shared;
    int thread_import = threads ? grow_import + 3 + (args_import >= 0) : -1; /* wait32, wait64, notify */
    int thread_start = -1;
    for (uint32_t i = 0; threads && i < m.nexports; i++) {
        if (m.exports[i].kind != WASM_EXT_FUNC || strcmp(m.exports[i].name, "wasi_thread_start") || m.exports[i].index < m.nimported_funcs)
            continue;
        wasm_functype *ft = &m.types[func_type_index(&m, m.exports[i].index)];
        if (ft->nparams == 2 && ft->params[0] == WT_I32 && ft->params[1] == WT_I32 && ft->result == WT_VOID)
            thread_start = (int)m.exports[i].index;
    }
    if (m.ndatas > MAX_DATAS) { snprintf(err, errsize, "too many data segments (%u, limit %u)", m.ndatas, MAX_DATAS); goto out; }
    seg_src = calloc(m.ndatas ? m.ndatas : 1, 4);
    seg_dst = calloc(m.ndatas ? m.ndatas : 1, 4);
    seg_len = calloc(m.ndatas ? m.ndatas : 1, 4);
    if (!seg_src || !seg_dst || !seg_len) { snprintf(err, errsize, "out of memory"); goto out; }
    uint32_t roff = 0;
    for (uint32_t i = 0; i < m.ndatas; i++) {
        seg_src[i] = roff;
        seg_dst[i] = m.datas[i].offset;
        seg_len[i] = m.datas[i].passive ? 0 : m.datas[i].size; /* passive: only memory.init copies it */
        roff += m.datas[i].size;
    }

    for (uint32_t i = 0; i < m.nfuncs; i++) {
        if (init_fnctx(&f, &m, e, flabels, err, errsize)) { snprintf(err, errsize, "out of memory"); goto out; }
        f.table_size = table_size;
        f.grow_import = grow_import;
        f.copy_import = grow_import >= 0 ? grow_import + 1 : -1;
        f.fill_import = grow_import >= 0 ? grow_import + 2 : -1;
        f.threads = threads;
        f.native_casts = opt->native_casts;
        f.seg_src = seg_src;
        if (threads) { f.wait32_import = thread_import; f.wait64_import = thread_import + 1; f.notify_import = thread_import + 2; }
        int r = compile_function(&f, i);
        fcode[i] = f.code_off;
        if (r) {
            char tmp[512];
            snprintf(tmp, sizeof tmp, "function %u: %s", i, err);
            snprintf(err, errsize, "%s", tmp);
            goto out;
        }
    }
    /* entry */
    if (init_fnctx(&f, &m, e, flabels, err, errsize)) { snprintf(err, errsize, "out of memory"); goto out; }
    f.grow_import = grow_import;
    f.args_import = args_import;
    f.threads = threads;
    f.native_casts = opt->native_casts;
    uint32_t entry_off, thread_off = 0;
    if (compile_entry(&f, &entry_off, main_func, m.has_start, m.start, seg_src, seg_dst, seg_len, m.ndatas)) goto out;
    free_fnctx(&f);
    if (thread_start >= 0) {
        if (init_fnctx(&f, &m, e, flabels, err, errsize)) { snprintf(err, errsize, "out of memory"); goto out; }
        f.threads = threads;
        f.native_casts = opt->native_casts;
        if (compile_thread_entry(&f, &thread_off, thread_start)) goto out;
        free_fnctx(&f);
    }

    if (iso_emit_align(e) || iso_emit_finish(e)) { snprintf(err, errsize, "emitter failure (unbound label)"); goto out; }
    size_t code_size;
    const uint8_t *code = iso_emit_code(e, &code_size);
    if (ISO_W_CODE_OFF + code_size > ISO_W_RODATA_OFF) { snprintf(err, errsize, "code too large (%zu bytes)", code_size); goto out; }
    if (kxe_set_code(im, code, code_size)) { snprintf(err, errsize, "out of memory"); goto out; }

    /* ---- rodata: constants + data segments ---- */
    rodata = calloc(C_RODATA_SIZE + (size_t)rodata_bytes, 1);
    if (!rodata) { snprintf(err, errsize, "out of memory"); goto out; }
    static const uint32_t sign32 = 0x80000000u, abs32 = 0x7fffffffu;
    static const uint64_t sign64 = 0x8000000000000000ull, abs64 = 0x7fffffffffffffffull;
    for (int i = 0; i < 4; i++) memcpy(rodata + C_SIGN32 + 4 * i, &sign32, 4);
    for (int i = 0; i < 4; i++) memcpy(rodata + C_ABS32 + 4 * i, &abs32, 4);
    for (int i = 0; i < 2; i++) memcpy(rodata + C_SIGN64 + 8 * i, &sign64, 8);
    for (int i = 0; i < 2; i++) memcpy(rodata + C_ABS64 + 8 * i, &abs64, 8);
    static const uint32_t f32c[7] = { 0xcf000000u, 0x4f000000u, 0xbf800000u, 0x4f800000u, 0xdf000000u, 0x5f000000u, 0x5f800000u };
    for (int i = 0; i < 7; i++) memcpy(rodata + C_F32_M2P31 + 4 * i, &f32c[i], 4);
    static const uint64_t f64c[7] = { 0xc1e0000001000000ull, 0x41e0000000000000ull, 0xbff0000000000000ull, 0x41f0000000000000ull,
                                      0xc3e0000000000000ull, 0x43e0000000000000ull, 0x43f0000000000000ull };
    for (int i = 0; i < 7; i++) memcpy(rodata + C_F64_M2P31M1 + 8 * i, &f64c[i], 8);
    static const uint32_t f32_2p23 = 0x4b000000u;            /* 2^23: every f32 above is whole */
    static const uint64_t f64_2p52 = 0x4330000000000000ull;  /* 2^52: every f64 above is whole */
    memcpy(rodata + C_F32_2P23, &f32_2p23, 4);
    memcpy(rodata + C_F64_2P52, &f64_2p52, 8);
    for (uint32_t i = 0; i < m.ndatas; i++) memcpy(rodata + C_RODATA_SIZE + seg_src[i], m.datas[i].bytes, m.datas[i].size);
    if (kxe_add_section(im, KXE_RODATA, KXE_FLAG_R, ISO_W_RODATA_OFF, 0, rodata, C_RODATA_SIZE + (size_t)rodata_bytes) < 0) goto oom;

    /* ---- data: globals + memory size ---- */
    size_t data_size = (size_t)(SEGLEN_OFF - ISO_W_DATA_OFF) + 4 * (size_t)m.ndatas;
    data = calloc(data_size, 1);
    if (!data) goto oom;
    for (uint32_t i = 0; i < m.nglobals; i++) memcpy(data + 8 * i, m.globals[i].init, 8);
    uint32_t memsz = pages * 65536;
    memcpy(data + (MEMSZ_OFF - ISO_W_DATA_OFF), &memsz, 4);
    for (uint32_t i = 0; i < m.ndatas; i++) memcpy(data + (SEGLEN_OFF - ISO_W_DATA_OFF) + 4 * i, &m.datas[i].size, 4);
    if (kxe_add_section(im, KXE_DATA, KXE_FLAG_R | KXE_FLAG_W, ISO_W_DATA_OFF, 0, data, data_size) < 0) goto oom;

    /* ---- function table ---- */
    if (m.ntables) {
        table = calloc((size_t)table_size * 8 + 1, 1);
        if (!table) goto oom;
        for (uint32_t i = 0; i < table_size; i++) { uint32_t nul = 0xffffffffu; memcpy(table + 8 * i, &nul, 4); }
        for (uint32_t i = 0; i < m.nelems; i++)
            for (uint32_t j = 0; j < m.elems[i].nfuncs; j++) {
                uint32_t fi = m.elems[i].funcs[j] - m.nimported_funcs;
                uint32_t tid = func_type_index(&m, m.elems[i].funcs[j]) + 1;
                memcpy(table + 8 * (m.elems[i].offset + j), &fcode[fi], 4);
                memcpy(table + 8 * (m.elems[i].offset + j) + 4, &tid, 4);
            }
        if (kxe_add_section(im, KXE_FUNCTABLE, KXE_FLAG_R, ISO_W_TABLE_OFF, 0, table, (size_t)table_size * 8) < 0) goto oom;
    }

    /* ---- imports ---- */
    for (uint32_t i = 0; i < m.nimports; i++) {
        char sig[64];
        sig_string(&m.types[m.imports[i].type], sig, sizeof sig);
        if (kxe_add_import(im, m.imports[i].module, m.imports[i].name, sig, 0) < 0) goto oom;
    }
    if (grow_import >= 0 && kxe_add_import(im, "kestrel.mem", "grow", "i:i", 0) < 0) goto oom;
    if (grow_import >= 0 && (kxe_add_import(im, "kestrel.mem", "copy", "i:iii", 0) < 0 ||
                             kxe_add_import(im, "kestrel.mem", "fill", "i:iii", 0) < 0)) goto oom;
    if (args_import >= 0 && kxe_add_import(im, "kestrel.args", "load", "i:iii", 0) < 0) goto oom;
    if (threads && (kxe_add_import(im, "kestrel.thread", "wait32", "i:lil", 0) < 0 ||
                    kxe_add_import(im, "kestrel.thread", "wait64", "i:lll", 0) < 0 ||
                    kxe_add_import(im, "kestrel.thread", "notify", "i:li", 0) < 0)) goto oom;

    /* ---- exports ---- */
    for (uint32_t i = 0; i < m.nexports; i++) {
        if (m.exports[i].kind != WASM_EXT_FUNC || m.exports[i].index < m.nimported_funcs) continue;
        char sig[64];
        sig_string(&m.types[func_type_index(&m, m.exports[i].index)], sig, sizeof sig);
        if (kxe_add_export(im, m.exports[i].name, sig, fcode[m.exports[i].index - m.nimported_funcs], 0) < 0) goto oom;
    }
    if (kxe_add_export(im, "$entry", "i:", entry_off, KXE_EXP_ENTRY) < 0) goto oom;
    im->entry_export = (int)im->nexports - 1;
    if (thread_start >= 0 && kxe_add_export(im, "$thread", "v:l", thread_off, KXE_EXP_THREAD_START) < 0) goto oom;

    /* ---- manifest, memory ---- */
    {
        const char *nm = opt->name ? opt->name : "wasm-module";
        if (kxe_add_manifest(im, 2, 0, "name", nm) < 0 || kxe_add_manifest(im, 2, 0, "version", "0") < 0) goto oom;
        char mem[32];
        snprintf(mem, sizeof mem, "%u", pages * 64);
        if (kxe_add_manifest(im, 2, 0, "wasm.memory_kib", mem) < 0) goto oom;
        if (threads) { /* bytes the runtime reserves for each task's globals, at its thread pointer */
            snprintf(mem, sizeof mem, "%u", (m.nglobals * 8u + 15u) & ~15u);
            if (kxe_add_manifest(im, 2, 0, "wasm.thread_block", mem) < 0) goto oom;
        }
    }
    im->mem.heap_off = ISO_W_HEAP_OFF;
    im->mem.heap_initial = pages * 65536;
    im->mem.heap_max = (uint32_t)((uint64_t)max_pages * 65536);
    im->mem.stack_area_off = ISO_W_STACK_OFF;
    im->mem.stack_area_size = ISO_W_STACK_SIZE;
    im->mem.stack_size = ISO_W_STACK_DEFAULT;
    im->mem.stack_guard = ISO_W_STACK_GUARD;
    im->mem.max_tasks = 0;
    im->mem.dyncode_off = 0;
    im->mem.dyncode_size = 0;

    uint8_t *out = kxe_write(im, kxe_size, err, errsize);
    if (!out) goto out;
    if (opt->map) { /* where each function's code is: for traps (the loader reports code+offset) */
        FILE *mf = fopen(opt->map, "w");
        if (!mf) { snprintf(err, errsize, "cannot write %s", opt->map); free(out); goto out; }
        uint32_t nd = m.nfuncs - m.nimported_funcs;
        for (uint32_t i = 0; i < nd; i++) {
            uint32_t idx = i + m.nimported_funcs;
            uint32_t end = i + 1 < nd ? fcode[i + 1] : (uint32_t)code_size;
            const char *fn = idx < m.nfunc_names && m.func_names[idx] ? m.func_names[idx] : "";
            fprintf(mf, "%08x %8u %u %s\n", fcode[i], end - fcode[i], idx, fn);
        }
        fclose(mf);
    }
    if (opt->verbose)
        fprintf(stderr, "isolator: %u functions, code %zu bytes, %u globals, %u data segments (%llu bytes), table %u, memory %u pages; entry at 0x%x\n",
                m.nfuncs, code_size, m.nglobals, m.ndatas, (unsigned long long)rodata_bytes, table_size, pages, entry_off);
    *kxe = out;
    rc = 0;
    goto out;
oom:
    snprintf(err, errsize, "out of memory");
out:
    free(flabels);
    free(fcode);
    free(rodata);
    free(data);
    free(table);
    free(seg_src);
    free(seg_dst);
    free(seg_len);
    iso_emit_free(e);
    kxe_image_free(im);
    wasm_module_free(&m);
    return rc;
}
