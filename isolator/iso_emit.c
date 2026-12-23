/* Kestrel isolator: emitter library (KST-87). See iso_emit.h. */
#include "isolator/iso_emit.h"

#include <stdlib.h>
#include <string.h>

/* ---- encoding ------------------------------------------------------------ */
size_t iso_encode(iso_insn in_, uint8_t out[15])
{
    const iso_insn *in = &in_;
    if (in->nraw) {
        if (in->nraw > 15) return 0;
        memcpy(out, in->raw, in->nraw);
        return in->nraw;
    }
    size_t n = 0;
    if (in->prefix) out[n++] = in->prefix;

    bool rm_high = !in->rm_is_mem && in->rm_reg >= 8;
    bool base_high = in->rm_is_mem && in->mem.base < 16 && in->mem.base >= 8;
    bool idx_high = in->rm_is_mem && in->mem.index < 16 && in->mem.index >= 8;
    bool byte_low = !in->rm_is_mem && in->rm_byte && (in->rm_reg & 7) >= 4; /* spl..dil need a REX */
    bool need_rex = in->w || (in->has_modrm && in->reg >= 8) || rm_high || base_high || idx_high || byte_low;
    if (need_rex) {
        uint8_t rex = 0x40;
        if (in->w) rex |= 8;
        if (in->has_modrm && in->reg >= 8) rex |= 4;
        if (idx_high) rex |= 2;
        if (rm_high || base_high) rex |= 1;
        out[n++] = rex;
    }
    if (in->nopcode > 3) return 0;
    for (uint8_t i = 0; i < in->nopcode; i++) out[n++] = in->opcode[i];

    if (in->has_modrm) {
        if (!in->rm_is_mem) {
            out[n++] = 0xc0 | ((in->reg & 7) << 3) | (in->rm_reg & 7);
        } else {
            const iso_mem *m = &in->mem;
            if (m->index == ISO_RSP || m->scale_log2 > 3 || m->base >= ISO_RIP) return 0;
            if (m->index == ISO_NONE && m->scale_log2 != 0) return 0;
            if (m->index != ISO_NONE && m->base == ISO_RIP) return 0;
            if (m->index != ISO_NONE && m->base == ISO_NONE) return 0;
            bool sib = m->index != ISO_NONE || (m->base & 7) == 4 || m->base == ISO_RIP || m->base == ISO_NONE;
            uint8_t mod, rm;
            if (m->base == ISO_RIP) {
                mod = 0;
                rm = 5;
            } else if (m->base == ISO_NONE) {
                mod = 0;
                rm = 4; /* SIB with base = none */
            } else if (m->force_disp32 || m->disp > 127 || m->disp < -128) {
                mod = 2;
                rm = m->base & 7;
            } else if (m->disp != 0) {
                mod = 1;
                rm = m->base & 7;
            } else if ((m->base & 7) == 5) {
                mod = 1; /* rbp/r13 base without displacement needs disp8 = 0 */
                rm = 5;
            } else {
                mod = 0;
                rm = m->base & 7;
            }
            if (sib) rm = 4; /* SIB follows */
            out[n++] = (mod << 6) | ((in->reg & 7) << 3) | rm;
            if (sib) {
                uint8_t idx = m->index == ISO_NONE ? 4 : (m->index & 7);
                uint8_t b = m->base == ISO_NONE ? 5 : (m->base & 7);
                out[n++] = (m->scale_log2 << 6) | (idx << 3) | b;
            }
            if (mod == 1) {
                out[n++] = (uint8_t)(int8_t)m->disp;
            } else if (mod == 2 || m->base == ISO_RIP) {
                memcpy(out + n, &m->disp, 4);
                n += 4;
            }
        }
    }
    if (in->imm_len == 1) {
        out[n++] = (uint8_t)in->imm;
    } else if (in->imm_len == 2) {
        uint16_t v = (uint16_t)in->imm;
        memcpy(out + n, &v, 2);
        n += 2;
    } else if (in->imm_len == 4) {
        uint32_t v = (uint32_t)in->imm;
        memcpy(out + n, &v, 4);
        n += 4;
    } else if (in->imm_len == 8) {
        uint64_t v = (uint64_t)in->imm;
        memcpy(out + n, &v, 8);
        n += 8;
    } else if (in->imm_len) {
        return 0;
    }
    return n <= 15 ? n : 0;
}

/* ---- constructors ----------------------------------------------------- */
static iso_insn base(void)
{
    iso_insn in;
    memset(&in, 0, sizeof in);
    return in;
}

static void set_size(iso_insn *in, unsigned size)
{
    if (size == ISO_S16) in->prefix = 0x66;
    else if (size == ISO_S64) in->w = true;
}

/* ALU r/m forms: `form` 0 = "r/m, r" (rm = dst), 1 = "r, r/m" (reg = dst). */
static iso_insn alu_form(unsigned aluop, unsigned size, unsigned form)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = (uint8_t)((aluop & 7) << 3) | (size == ISO_S8 ? 0 : 1) | (form ? 2 : 0);
    set_size(&in, size);
    in.has_modrm = true;
    return in;
}

iso_insn iso_alu_rr(unsigned aluop, uint8_t dst, uint8_t src, unsigned size)
{
    iso_insn in = alu_form(aluop, size, 0);
    in.reg = src;
    in.rm_reg = dst;
    return in;
}

iso_insn iso_alu_rm(unsigned aluop, uint8_t dst, iso_mem src, unsigned size)
{
    iso_insn in = alu_form(aluop, size, 1);
    in.reg = dst;
    in.rm_is_mem = true;
    in.mem = src;
    return in;
}

iso_insn iso_alu_mr(unsigned aluop, iso_mem dst, uint8_t src, unsigned size)
{
    iso_insn in = alu_form(aluop, size, 0);
    in.reg = src;
    in.rm_is_mem = true;
    in.mem = dst;
    return in;
}

iso_insn iso_alu_ri(unsigned aluop, uint8_t dst, int64_t imm, unsigned size)
{
    iso_insn in = base();
    bool short_imm = imm >= -128 && imm <= 127;
    in.nopcode = 1;
    in.opcode[0] = size == ISO_S8 ? 0x80 : short_imm ? 0x83 : 0x81;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = (uint8_t)(aluop & 7);
    in.rm_reg = dst;
    in.imm = imm;
    in.imm_len = size == ISO_S8 || short_imm ? 1 : size == ISO_S16 ? 2 : 4;
    return in;
}

iso_insn iso_mov_rr(uint8_t dst, uint8_t src, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = size == ISO_S8 ? 0x88 : 0x89;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = src;
    in.rm_reg = dst;
    if (size == ISO_S8) in.rm_byte = true;
    return in;
}

iso_insn iso_mov_rm(uint8_t dst, iso_mem src, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = size == ISO_S8 ? 0x8a : 0x8b;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = dst;
    in.rm_is_mem = true;
    in.mem = src;
    if (size == ISO_S8) in.rm_byte = true;
    return in;
}

iso_insn iso_mov_mr(iso_mem dst, uint8_t src, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = size == ISO_S8 ? 0x88 : 0x89;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = src;
    in.rm_is_mem = true;
    in.mem = dst;
    return in;
}

iso_insn iso_mov_ri(uint8_t dst, int64_t imm, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    if (size == ISO_S8) {
        in.opcode[0] = 0xb0; /* mov r8, imm8 */
        in.rm_reg = dst;
        in.rm_byte = true;
        in.opcode[0] |= dst & 7;
        in.rm_reg = dst; /* rm_reg only drives the REX.B decision */
        in.nopcode = 1;
        in.imm = imm;
        in.imm_len = 1;
        return in;
    }
    if (size == ISO_S64 && (imm < INT32_MIN || imm > INT32_MAX)) {
        /* movabs: REX.W B8+r io */
        in.w = true;
        in.opcode[0] = (uint8_t)(0xb8 | (dst & 7));
        in.rm_reg = dst; /* REX.B */
        in.imm = imm;
        in.imm_len = 8;
        return in;
    }
    if (size == ISO_S64) {
        /* mov r64, imm32 (sign-extended): REX.W C7 /0 id */
        in.w = true;
        in.opcode[0] = 0xc7;
        in.has_modrm = true;
        in.reg = 0;
        in.rm_reg = dst;
        in.imm = imm;
        in.imm_len = 4;
        return in;
    }
    /* B8+r id/iw */
    set_size(&in, size);
    in.opcode[0] = (uint8_t)(0xb8 | (dst & 7));
    in.rm_reg = dst;
    in.imm = imm;
    in.imm_len = size == ISO_S16 ? 2 : 4;
    return in;
}

iso_insn iso_lea(uint8_t dst, iso_mem src, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = 0x8d;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = dst;
    in.rm_is_mem = true;
    in.mem = src;
    return in;
}

/* 0F-map two-operand forms. dir 1: "dst, src" with dst = reg, src = r/m;
 * dir 0: dst = r/m, src = reg. */
iso_insn iso_op0f(uint8_t opcode, uint8_t dst, uint8_t src, unsigned size, int dir, uint8_t prefix)
{
    iso_insn in = base();
    in.prefix = prefix;
    in.nopcode = 2;
    in.opcode[0] = 0x0f;
    in.opcode[1] = opcode;
    set_size(&in, size);
    in.has_modrm = true;
    if (dir) {
        in.reg = dst;
        in.rm_reg = src;
    } else {
        in.reg = src;
        in.rm_reg = dst;
    }
    if (size == ISO_S8) in.rm_byte = true;
    return in;
}

/* Same with a memory operand: dir 1 loads into dst (reg), dir 0 stores src
 * (reg) into dst (memory). */
iso_insn iso_op0f_mem(uint8_t opcode, uint8_t dst, uint8_t src, iso_mem mem, unsigned size, int dir, uint8_t prefix)
{
    iso_insn in = base();
    in.prefix = prefix;
    in.nopcode = 2;
    in.opcode[0] = 0x0f;
    in.opcode[1] = opcode;
    set_size(&in, size);
    in.has_modrm = true;
    in.rm_is_mem = true;
    in.mem = mem;
    if (dir) {
        in.reg = dst;
    } else {
        in.reg = src;
    }
    return in;
}

/* 0F xx /r ib (cmpps, shufps, pinsrw ...). */
iso_insn iso_op0f_imm(uint8_t opcode, uint8_t dst, uint8_t src, uint8_t imm8, uint8_t prefix)
{
    iso_insn in = iso_op0f(opcode, dst, src, ISO_S32, 1, prefix);
    in.imm = imm8;
    in.imm_len = 1;
    return in;
}

/* 0F 3A xx /r ib (roundss, pextrd ...). */
iso_insn iso_op0f3a_imm(uint8_t opcode, uint8_t dst, uint8_t src, uint8_t imm8, uint8_t prefix)
{
    iso_insn in = base();
    in.prefix = prefix;
    in.nopcode = 3;
    in.opcode[0] = 0x0f;
    in.opcode[1] = 0x3a;
    in.opcode[2] = opcode;
    in.has_modrm = true;
    in.reg = dst;
    in.rm_reg = src;
    in.imm = imm8;
    in.imm_len = 1;
    return in;
}

/* 0F 71/72/73 /digit ib with an xmm register operand (psrlw ..., pslldq). */
iso_insn iso_op0f_u_imm(uint8_t opcode, unsigned digit, uint8_t xmm, uint8_t imm8, uint8_t prefix)
{
    iso_insn in = base();
    in.prefix = prefix;
    in.nopcode = 2;
    in.opcode[0] = 0x0f;
    in.opcode[1] = opcode;
    in.has_modrm = true;
    in.reg = (uint8_t)digit;
    in.rm_reg = xmm;
    in.imm = imm8;
    in.imm_len = 1;
    return in;
}

iso_insn iso_shift(uint8_t dst, unsigned kind, uint8_t amount, unsigned size)
{
    iso_insn in = base();
    set_size(&in, size);
    in.nopcode = 1;
    if (amount == 1) {
        in.opcode[0] = 0xd1;
    } else {
        in.opcode[0] = 0xc1;
        in.imm = amount & (size == ISO_S64 ? 63 : 31); /* 64-bit shifts reach 63 */
        in.imm_len = 1;
    }
    in.has_modrm = true;
    in.reg = (uint8_t)kind;
    in.rm_reg = dst;
    return in;
}

iso_insn iso_shift_cl(uint8_t dst, unsigned kind, unsigned size)
{
    iso_insn in = base();
    set_size(&in, size);
    in.nopcode = 1;
    in.opcode[0] = 0xd3;
    in.has_modrm = true;
    in.reg = (uint8_t)kind;
    in.rm_reg = dst;
    return in;
}

/* 81/83 /digit r/m, imm: groups 1 (immediate ALU) and the immediate forms
 * of groups 2 (shifts) and 3 (test). */
iso_insn iso_grp1_reg(unsigned digit, uint8_t dst, int64_t imm, unsigned size)
{
    iso_insn in = base();
    bool short_imm = imm >= -128 && imm <= 127;
    set_size(&in, size);
    in.nopcode = 1;
    in.opcode[0] = short_imm ? 0x83 : 0x81;
    in.has_modrm = true;
    in.reg = (uint8_t)digit;
    in.rm_reg = dst;
    in.imm = imm;
    in.imm_len = short_imm ? 1 : size == ISO_S16 ? 2 : 4;
    return in;
}

iso_insn iso_grp1_mem(unsigned digit, iso_mem dst, int64_t imm, unsigned size)
{
    iso_insn in = iso_grp1_reg(digit, 0, imm, size);
    in.rm_reg = 0;
    in.rm_is_mem = true;
    in.mem = dst;
    return in;
}

iso_insn iso_setcc(uint8_t dst, unsigned cc)
{
    iso_insn in = base();
    in.nopcode = 2;
    in.opcode[0] = 0x0f;
    in.opcode[1] = (uint8_t)(0x90 | (cc & 15));
    in.has_modrm = true;
    in.reg = 0;
    in.rm_reg = dst;
    in.rm_byte = true;
    return in;
}

iso_insn iso_cmov(unsigned cc, uint8_t dst, uint8_t src, unsigned size)
{
    return iso_op0f((uint8_t)(0x40 | (cc & 15)), dst, src, size, 1, 0);
}

iso_insn iso_grp3(unsigned digit, uint8_t dst, unsigned size)
{
    iso_insn in = base();
    set_size(&in, size);
    in.nopcode = 1;
    in.opcode[0] = 0xf7;
    in.has_modrm = true;
    in.reg = (uint8_t)digit;
    in.rm_reg = dst;
    return in;
}

iso_insn iso_cdq(unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = 0x99;
    if (size == ISO_S64) in.w = true;
    else if (size == ISO_S16) in.prefix = 0x66;
    return in;
}

iso_insn iso_push(uint8_t reg)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = (uint8_t)(0x50 | (reg & 7));
    in.rm_reg = reg; /* REX.B */
    return in;
}

iso_insn iso_pop(uint8_t reg)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = (uint8_t)(0x58 | (reg & 7));
    in.rm_reg = reg;
    return in;
}

iso_insn iso_push_imm(int64_t imm)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.imm = imm;
    if (imm >= -128 && imm <= 127) {
        in.opcode[0] = 0x6a;
        in.imm_len = 1;
    } else {
        in.opcode[0] = 0x68;
        in.imm_len = 4;
    }
    return in;
}

iso_insn iso_xchg_rr(uint8_t a, uint8_t b, unsigned size)
{
    iso_insn in = base();
    set_size(&in, size);
    in.nopcode = 1;
    in.opcode[0] = 0x87;
    in.has_modrm = true;
    in.reg = a;
    in.rm_reg = b;
    return in;
}

/* imul dst, dst, imm (69 /r iz or 6B /r ib). */
iso_insn iso_imul_ri(uint8_t dst, int64_t imm, unsigned size)
{
    iso_insn in = base();
    bool short_imm = imm >= -128 && imm <= 127;
    set_size(&in, size);
    in.nopcode = 1;
    in.opcode[0] = short_imm ? 0x6b : 0x69;
    in.has_modrm = true;
    in.reg = dst;
    in.rm_reg = dst;
    in.imm = imm;
    in.imm_len = short_imm ? 1 : size == ISO_S16 ? 2 : 4;
    return in;
}

/* FF /digit reg (inc, call, jmp ...): digit 2 = call, 4 = jmp. */
iso_insn iso_ff_reg(unsigned digit, uint8_t reg)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = 0xff;
    in.has_modrm = true;
    in.reg = (uint8_t)digit;
    in.rm_reg = reg;
    return in;
}

/* movzx/movsx helpers: src is a byte or word register. */
iso_insn iso_movzx(uint8_t dst, uint8_t src, unsigned src_size)
{
    return iso_op0f(src_size == ISO_S8 ? 0xb6 : 0xb7, dst, src, ISO_S32, 1, 0);
}
iso_insn iso_movsx(uint8_t dst, uint8_t src, unsigned src_size, unsigned dst_size)
{
    uint8_t op = src_size == ISO_S8 ? 0xbe : 0xbf;
    return iso_op0f(op, dst, src, dst_size, 1, 0);
}

/* ---- emitter core ------------------------------------------------------ */
enum { FIXUP_REL32 = 0, FIXUP_IMM32 = 1 };

struct iso_emitter {
    uint8_t *code;
    size_t size, cap;
    int32_t *labels;   /* code offset, -1 = unbound */
    size_t nlabels, lcap;
    struct fixup {
        size_t pos;  /* offset of the 4-byte field */
        int label;
        uint8_t kind;
    } *fixups;
    size_t nfixups, fcap;
};

iso_emitter *iso_emit_new(void)
{
    iso_emitter *e = calloc(1, sizeof *e);
    return e;
}

void iso_emit_free(iso_emitter *e)
{
    if (!e) return;
    free(e->code);
    free(e->labels);
    free(e->fixups);
    free(e);
}

size_t iso_emit_pos(const iso_emitter *e) { return e->size; }
size_t iso_emit_room(const iso_emitter *e) { return ISO_BUNDLE - (e->size % ISO_BUNDLE); }

static int reserve(iso_emitter *e, size_t n)
{
    if (e->size + n <= e->cap) return 0;
    size_t ncap = (e->size + n + 1023) & ~(size_t)1023;
    uint8_t *c = realloc(e->code, ncap);
    if (!c) return -1;
    e->code = c;
    e->cap = ncap;
    return 0;
}

static int append(iso_emitter *e, const uint8_t *b, size_t n)
{
    if (reserve(e, n)) return -1;
    memcpy(e->code + e->size, b, n);
    e->size += n;
    return 0;
}

/* Padding between instructions is single-byte `nop` (0x90): sequential code
 * may fall through it (the verifier's allowlist has nop; bundle 0 alone is
 * filled with int3, and the stubs after a function's ud2/return are never
 * reached sequentially). */
static int pad(iso_emitter *e, size_t n)
{
    if (reserve(e, n)) return -1;
    memset(e->code + e->size, 0x90, n);
    e->size += n;
    return 0;
}

int iso_emit_align(iso_emitter *e)
{
    size_t room = iso_emit_room(e);
    return room == ISO_BUNDLE ? 0 : pad(e, room);
}

int iso_emit_align_for(iso_emitter *e, size_t n)
{
    /* pad so that n more bytes end exactly at a bundle boundary */
    size_t room = iso_emit_room(e);
    if (n == 0 || n > ISO_BUNDLE) return -1;
    if (room == n) return 0;
    if (room > n) return pad(e, room - n); /* fits in this bundle (at its end) */
    return pad(e, room + (ISO_BUNDLE - n)); /* the end of the next one */
}

int iso_emit_raw(iso_emitter *e, const uint8_t *bytes, size_t n)
{
    if (n == 0 || n > 15) return -1;
    if (n > iso_emit_room(e) && iso_emit_align(e)) return -1;
    return append(e, bytes, n);
}

int iso_emit_insn(iso_emitter *e, iso_insn in)
{
    uint8_t b[15];
    size_t n = iso_encode(in, b);
    if (!n) return -1;
    return iso_emit_raw(e, b, n);
}

int iso_emit_group(iso_emitter *e, const uint8_t *bytes, size_t n)
{
    if (n == 0 || n > ISO_BUNDLE) return -1;
    if (n > iso_emit_room(e) && iso_emit_align(e)) return -1;
    return append(e, bytes, n);
}

/* ---- labels and fixups -------------------------------------------------- */
int iso_label_new(iso_emitter *e)
{
    if (e->nlabels == e->lcap) {
        size_t ncap = e->lcap * 2 + 64;
        int32_t *l = realloc(e->labels, ncap * sizeof *l);
        if (!l) return -1;
        e->labels = l;
        e->lcap = ncap;
    }
    e->labels[e->nlabels] = -1;
    return (int)e->nlabels++;
}

int iso_label_bind(iso_emitter *e, int label)
{
    if (label < 0 || (size_t)label >= e->nlabels) return -1;
    e->labels[label] = (int32_t)e->size;
    return 0;
}

bool iso_label_bound(const iso_emitter *e, int label)
{
    return label >= 0 && (size_t)label < e->nlabels && e->labels[label] >= 0;
}

size_t iso_label_pos(const iso_emitter *e, int label)
{
    return (label >= 0 && (size_t)label < e->nlabels && e->labels[label] >= 0) ? (size_t)e->labels[label] : 0;
}

static int add_fixup(iso_emitter *e, size_t pos, int label, uint8_t kind)
{
    if (e->nfixups == e->fcap) {
        size_t ncap = e->fcap * 2 + 64;
        struct fixup *f = realloc(e->fixups, ncap * sizeof *f);
        if (!f) return -1;
        e->fixups = f;
        e->fcap = ncap;
    }
    e->fixups[e->nfixups++] = (struct fixup){ pos, label, kind };
    return 0;
}

int iso_emit_finish(iso_emitter *e)
{
    for (size_t i = 0; i < e->nfixups; i++) {
        struct fixup *f = &e->fixups[i];
        if (!iso_label_bound(e, f->label)) return -1;
        size_t target = (size_t)e->labels[f->label];
        uint32_t v;
        if (f->kind == FIXUP_REL32) {
            int64_t rel = (int64_t)target - (int64_t)(f->pos + 4);
            if (rel < INT32_MIN || rel > INT32_MAX) return -1;
            v = (uint32_t)(int32_t)rel;
        } else {
            memcpy(&v, e->code + f->pos, 4); /* the addend stored at emission */
            v += (uint32_t)target;
        }
        memcpy(e->code + f->pos, &v, 4);
    }
    return 0;
}

/* ---- branches ---------------------------------------------------------- */
int iso_emit_jcc(iso_emitter *e, unsigned cc, int label)
{
    if (iso_label_bound(e, label)) {
        /* the 2 bytes may not fit in this bundle: then they start at the
         * next one (iso_emit_raw pads), and rel8 is relative to that place */
        size_t at = iso_emit_room(e) >= 2 ? e->size : e->size + iso_emit_room(e);
        int64_t rel = (int64_t)e->labels[label] - (int64_t)(at + 2);
        if (rel >= -128 && rel <= 127) {
            uint8_t b[2] = { (uint8_t)(0x70 | (cc & 15)), (uint8_t)rel };
            return iso_emit_raw(e, b, 2);
        }
    }
    uint8_t b[6] = { 0x0f, (uint8_t)(0x80 | (cc & 15)), 0, 0, 0, 0 };
    int rc = iso_emit_raw(e, b, 6); /* may pad first: the field is the last 4 bytes */
    if (!rc && add_fixup(e, e->size - 4, label, FIXUP_REL32)) rc = -1;
    return rc;
}

int iso_emit_jmp(iso_emitter *e, int label)
{
    if (iso_label_bound(e, label)) {
        /* the 2 bytes may not fit in this bundle: then they start at the
         * next one (iso_emit_raw pads), and rel8 is relative to that place */
        size_t at = iso_emit_room(e) >= 2 ? e->size : e->size + iso_emit_room(e);
        int64_t rel = (int64_t)e->labels[label] - (int64_t)(at + 2);
        if (rel >= -128 && rel <= 127) {
            uint8_t b[2] = { 0xeb, (uint8_t)rel };
            return iso_emit_raw(e, b, 2);
        }
    }
    uint8_t b[5] = { 0xe9, 0, 0, 0, 0 };
    int rc = iso_emit_raw(e, b, 5);
    if (!rc && add_fixup(e, e->size - 4, label, FIXUP_REL32)) rc = -1;
    return rc;
}

int iso_emit_call(iso_emitter *e, int label)
{
    if (iso_emit_align_for(e, 5)) return -1;
    uint8_t b[5] = { 0xe8, 0, 0, 0, 0 };
    int rc = iso_emit_raw(e, b, 5);
    if (!rc && add_fixup(e, e->size - 4, label, FIXUP_REL32)) rc = -1;
    return rc;
}

int iso_emit_push_label(iso_emitter *e, int label, uint32_t addend)
{
    uint8_t b[5] = { 0x68, 0, 0, 0, 0 };
    int rc = iso_emit_raw(e, b, 5);
    if (!rc && add_fixup(e, e->size - 4, label, FIXUP_IMM32)) rc = -1;
    if (!rc) {
        /* the addend is stored now; the fixup adds the label position */
        uint32_t v = addend;
        memcpy(e->code + e->size - 4, &v, 4);
    }
    return rc;
}

const uint8_t *iso_emit_code(const iso_emitter *e, size_t *size)
{
    if (size) *size = e->size;
    return e->code;
}

/* ---- SFI patterns (isolation-abi.md §4–§8) ------------------------------ */
static size_t enc(iso_insn in, uint8_t *out) { return iso_encode(in, out); }
static int emit(iso_emitter *e, iso_insn in) { return iso_emit_insn(e, in); }

static const uint8_t ADD_RSP_R15[3] = { 0x4c, 0x01, 0xfc }; /* add rsp, r15 */
static const uint8_t YIELD_CALL[4] = { 0x41, 0xff, 0x56, 0x08 }; /* call qword [r14+8] */

int iso_emit_bundle0(iso_emitter *e)
{
    uint8_t b[ISO_BUNDLE] = { 0x41, 0xff, 0x17 }; /* call qword [r15] (slot RETURN) */
    memset(b + 3, 0xcc, ISO_BUNDLE - 3);
    if (e->size != 0) return -1;
    return iso_emit_group(e, b, ISO_BUNDLE);
}

/* FC: `sub qword [r14], k ; js yield` (rel32). The js displacement is
   always rel32 so that the group has a fixed size and its bundle is known
   before emission. */
int iso_emit_fuel_check(iso_emitter *e, uint8_t k, int yield_label, int *head_label)
{
    if (k < 1 || k > 127) return -1;
    uint8_t b[10] = { 0x49, 0x83, 0x2e, k, 0x0f, 0x88, 0, 0, 0, 0 };
    size_t room = iso_emit_room(e);
    size_t start = room >= sizeof b ? e->size : e->size + room;
    int rc = iso_emit_group(e, b, sizeof b);
    if (rc) return rc;
    if (e->size - sizeof b != start) return -1;
    if (add_fixup(e, start + 6, yield_label, FIXUP_REL32)) return -1;
    if (head_label) {
        *head_label = iso_label_new(e);
        if (*head_label < 0) return -1;
        e->labels[*head_label] = (int32_t)start;
    }
    return 0;
}

/* P-IB tail: `and reg32, -32 ; add reg, reg15 ; jmp reg`. */
static size_t put_pib_tail(uint8_t *b, uint8_t reg)
{
    size_t n = 0, m;
    uint8_t tmp[15];
    m = enc(iso_alu_ri(ISO_AND, reg, -32, ISO_S32), tmp);
    if (!m) return 0;
    memcpy(b + n, tmp, m); n += m;
    m = enc(iso_alu_rr(ISO_ADD, reg, ISO_R15, ISO_S64), tmp);
    if (!m) return 0;
    memcpy(b + n, tmp, m); n += m;
    m = enc(iso_ff_reg(4, reg), tmp);
    if (!m) return 0;
    memcpy(b + n, tmp, m); n += m;
    return n;
}

int iso_emit_pib(iso_emitter *e, uint8_t reg, int yield_label)
{
    uint8_t b[ISO_BUNDLE];
    size_t n = 0, room;
    if (reg == ISO_RSP || reg >= ISO_R14) return -1;
    b[n++] = 0x49; b[n++] = 0x83; b[n++] = 0x2e; b[n++] = 1; /* sub qword [r14], 1 */
    b[n++] = 0x0f; b[n++] = 0x88; memset(b + n, 0, 4); n += 4; /* js rel32 */
    size_t tail = put_pib_tail(b + n, reg);
    if (!tail) return -1;
    n += tail;
    room = iso_emit_room(e);
    size_t start = room >= n ? e->size : e->size + room;
    int rc = iso_emit_group(e, b, n);
    if (rc) return rc;
    if (e->size - n != start) return -1;
    return add_fixup(e, start + 6, yield_label, FIXUP_REL32);
}

int iso_emit_pib_resume(iso_emitter *e, uint8_t reg, int yield_label)
{
    /* a complete P-IB: re-checks fuel (js back into the stub while fuel is
       still negative), then masks and jumps */
    return iso_emit_pib(e, reg, yield_label);
}

int iso_emit_yield_call(iso_emitter *e, int label)
{
    if (iso_emit_align_for(e, sizeof YIELD_CALL)) return -1;
    if (iso_label_bind(e, label)) return -1;
    return append(e, YIELD_CALL, sizeof YIELD_CALL);
}

int iso_emit_return(iso_emitter *e, int yield_label)
{
    if (emit(e, iso_pop(ISO_R11))) return -1;
    return iso_emit_pib(e, ISO_R11, yield_label);
}

int iso_emit_runtime_call(iso_emitter *e, unsigned slot)
{
    if (slot >= 8192) return -1;
    uint8_t b[7];
    size_t n;
    uint32_t d = slot * 8;
    if (slot < 16) {
        b[0] = 0x41; b[1] = 0xff; b[2] = 0x57; b[3] = (uint8_t)d; /* call [r15+d8] */
        n = 4;
    } else {
        b[0] = 0x41; b[1] = 0xff; b[2] = 0x97; /* call [r15+d32] */
        memcpy(b + 3, &d, 4);
        n = 7;
    }
    if (iso_emit_align_for(e, n)) return -1;
    return append(e, b, n);
}

int iso_emit_rsp_alloc(iso_emitter *e, uint32_t bytes)
{
    uint8_t b[ISO_BUNDLE], tmp[15];
    size_t m = enc(iso_alu_ri(ISO_SUB, ISO_RSP, bytes, ISO_S32), tmp);
    if (!m) return -1;
    memcpy(b, tmp, m);
    memcpy(b + m, ADD_RSP_R15, 3);
    return iso_emit_group(e, b, m + 3);
}

int iso_emit_rsp_free(iso_emitter *e, uint32_t bytes)
{
    uint8_t b[ISO_BUNDLE], tmp[15];
    size_t m = enc(iso_lea(ISO_RSP, iso_mem_m3((int32_t)bytes), ISO_S32), tmp);
    if (!m) return -1;
    memcpy(b, tmp, m);
    memcpy(b + m, ADD_RSP_R15, 3);
    return iso_emit_group(e, b, m + 3);
}

int iso_emit_thread_ptr(iso_emitter *e, uint8_t dst)
{
    iso_insn in = iso_mov_rm(dst, iso_mem_m1(0), ISO_S64);
    in.mem.base = ISO_R14;
    in.mem.disp = 32;
    in.mem.force_disp32 = false;
    return iso_emit_insn(e, in);
}

int iso_emit_zext_index(iso_emitter *e, uint8_t dst, uint8_t src)
{
    return emit(e, iso_mov_rr(dst, src, ISO_S32));
}

int iso_emit_ud2(iso_emitter *e)
{
    static const uint8_t b[2] = { 0x0f, 0x0b };
    return iso_emit_raw(e, b, 2);
}

iso_mem iso_mem_m2(uint8_t idx, int32_t disp)
{
    iso_mem m = { ISO_R15, idx, 0, disp, false };
    return m;
}

iso_mem iso_mem_m1(int32_t disp)
{
    iso_mem m = { ISO_R15, ISO_NONE, 0, disp, false };
    return m;
}

iso_mem iso_mem_m3(int32_t disp)
{
    iso_mem m = { ISO_RSP, ISO_NONE, 0, disp, false };
    return m;
}

iso_mem iso_mem_m4(int32_t disp)
{
    iso_mem m = { ISO_RIP, ISO_NONE, 0, disp, false };
    return m;
}

iso_insn iso_movsxd(uint8_t dst, uint8_t src)
{
    iso_insn in = base();
    in.w = true;
    in.nopcode = 1;
    in.opcode[0] = 0x63;
    in.has_modrm = true;
    in.reg = dst;
    in.rm_reg = src;
    return in;
}

iso_insn iso_imul_rri(uint8_t dst, uint8_t src, int64_t imm, unsigned size)
{
    iso_insn in = iso_imul_ri(dst, imm, size);
    in.rm_reg = src;
    return in;
}

iso_insn iso_movsxd_rm(uint8_t dst, iso_mem src)
{
    iso_insn in = iso_movsxd(dst, 0);
    in.rm_reg = 0;
    in.rm_is_mem = true;
    in.mem = src;
    return in;
}

iso_insn iso_grp3_imm(unsigned digit, uint8_t dst, int64_t imm, unsigned size)
{
    iso_insn in = iso_grp3(digit, dst, size);
    in.imm = imm;
    in.imm_len = size == ISO_S16 ? 2 : 4;
    return in;
}

iso_insn iso_test_rr(uint8_t dst, uint8_t src, unsigned size)
{
    iso_insn in = base();
    in.nopcode = 1;
    in.opcode[0] = size == ISO_S8 ? 0x84 : 0x85;
    set_size(&in, size);
    in.has_modrm = true;
    in.reg = src;
    in.rm_reg = dst;
    return in;
}
