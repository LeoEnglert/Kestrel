/* Encoder test cases for the isolator emitter (KST-87), in the same order as
 * CASES in gen_emit_oracle.py; the generated emit_oracle.inc holds the
 * instruction text each case must decode to (GNU as/objdump oracle). */
#ifndef EMIT_CASES_INC
#define EMIT_CASES_INC
#define EMIT_NCASES 131

static iso_insn raw4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    iso_insn in;
    memset(&in, 0, sizeof in);
    in.raw[0] = a; in.raw[1] = b; in.raw[2] = c; in.raw[3] = d;
    in.nraw = 4;
    return in;
}

static iso_insn emit_case_insn(unsigned i)
{
    const iso_mem r14_0 = { ISO_R14, ISO_NONE, 0, 0, false };
    const iso_mem r14_32 = { ISO_R14, ISO_NONE, 0, 32, false };
    switch (i) {
    /* ALU */
    case 0: return iso_alu_rr(ISO_ADD, ISO_R11, ISO_RAX, ISO_S32);
    case 1: return iso_alu_ri(ISO_SUB, ISO_RSP, 0x40, ISO_S32);
    case 2: return iso_alu_ri(ISO_AND, ISO_R11, -32, ISO_S32);
    case 3: return iso_alu_rr(ISO_ADD, ISO_R11, ISO_R15, ISO_S64);
    case 4: return iso_alu_ri(ISO_OR, ISO_RAX, 0x12345678, ISO_S64);
    case 5: return iso_alu_rr(ISO_XOR, ISO_R12, ISO_RDI, ISO_S8);
    case 6: return iso_alu_rr(ISO_CMP, ISO_R13, ISO_R12, ISO_S64);
    case 7: return iso_alu_rr(ISO_SBB, ISO_RAX, ISO_RCX, ISO_S16);
    case 8: return iso_alu_ri(ISO_ADC, ISO_R9, -1, ISO_S64);
    case 9: return iso_alu_ri(ISO_AND, ISO_RAX, 0x7fffffff, ISO_S64);
    /* moves between registers and immediates */
    case 10: return iso_mov_rr(ISO_R11, ISO_RAX, ISO_S32);
    case 11: return iso_mov_rr(ISO_RAX, ISO_R15, ISO_S64);
    case 12: return iso_mov_ri(ISO_RDI, 0x7f, ISO_S8);
    case 13: return iso_mov_ri(ISO_R12, 0x80, ISO_S8);
    case 14: return iso_mov_ri(ISO_RAX, 0x1234567890, ISO_S64);
    case 15: return iso_mov_ri(ISO_RAX, -1, ISO_S64);
    case 16: return iso_mov_ri(ISO_RDX, 0x11223344, ISO_S32);
    case 17: return iso_mov_ri(ISO_R11, -2147483648ll, ISO_S64);
    case 18: return iso_mov_ri(ISO_RCX, 0x1234, ISO_S16);
    /* memory operands M1, M2, M3 */
    case 19: return iso_mov_rm(ISO_RDX, iso_mem_m2(ISO_R11, 8), ISO_S64);
    case 20: return iso_mov_rm(ISO_RDX, iso_mem_m2(ISO_R11, 0x1234), ISO_S64);
    case 21: return iso_mov_rm(ISO_RAX, iso_mem_m1(0x1000), ISO_S64);
    case 22: return iso_mov_rm(ISO_RAX, iso_mem_m1(0x1000), ISO_S32);
    case 23: return iso_mov_mr(iso_mem_m1(0x80), ISO_RDX, ISO_S64);
    case 24: return iso_mov_mr(iso_mem_m1(0x80), ISO_RDX, ISO_S8);
    case 25: return iso_op0f_mem(0xb6, ISO_RCX, 0, iso_mem_m1(0x80), ISO_S32, 1, 0);
    case 26: return iso_mov_rm(ISO_RAX, iso_mem_m3(0x10), ISO_S64);
    case 27: return iso_mov_mr(iso_mem_m3(0x18), ISO_RAX, ISO_S64);
    case 28: return iso_op0f_mem(0x10, 1, 0, iso_mem_m2(ISO_R11, 0x20), ISO_S32, 1, 0xf3);
    case 29: return iso_op0f_mem(0x11, 0, 2, iso_mem_m3(0x20), ISO_S32, 0, 0xf2);
    case 30: return iso_lea(ISO_RSP, iso_mem_m3(0x40), ISO_S32);
    case 31: return iso_lea(ISO_RAX, iso_mem_m2(ISO_R11, 8), ISO_S64);
    case 32: return iso_mov_mr(iso_mem_m1(0x10000), ISO_R15, ISO_S64);
    case 33: return iso_grp1_mem(ISO_CMP, iso_mem_m1(0x1234), 0x10, ISO_S64);
    case 34: return iso_mov_rm(ISO_RAX, r14_32, ISO_S64);
    case 35: return iso_mov_rm(ISO_RAX, r14_0, ISO_S64);
    case 36: return iso_grp1_mem(ISO_ADD, r14_0, 1, ISO_S64);
    /* zero / sign extension */
    case 37: return iso_movzx(ISO_RAX, ISO_RAX, ISO_S8);
    case 38: return iso_movzx(ISO_R11, ISO_R12, ISO_S8);
    case 39: return iso_movzx(ISO_RAX, ISO_RDX, ISO_S16);
    case 40: return iso_movsx(ISO_R11, ISO_R12, ISO_S8, ISO_S64);
    case 41: return iso_movsxd(ISO_RAX, ISO_RCX);
    case 42: return iso_movsx(ISO_RCX, ISO_RDX, ISO_S16, ISO_S32);
    case 43: return iso_op0f_mem(0xb6, ISO_RAX, 0, iso_mem_m1(0x80), ISO_S64, 1, 0);
    case 44: return iso_op0f_mem(0xbe, ISO_RAX, 0, iso_mem_m2(ISO_R11, 8), ISO_S64, 1, 0);
    /* shifts and rotates */
    case 45: return iso_shift(ISO_R11, 4, 1, ISO_S32);
    case 46: return iso_shift(ISO_R11, 4, 4, ISO_S32);
    case 47: return iso_shift(ISO_RAX, 5, 1, ISO_S64);
    case 48: return iso_shift(ISO_R12, 7, 3, ISO_S64);
    case 49: return iso_shift_cl(ISO_RAX, 4, ISO_S64);
    case 50: return iso_shift_cl(ISO_R11, 5, ISO_S32);
    case 51: return iso_shift(ISO_RAX, 0, 1, ISO_S32);
    case 52: return iso_shift(ISO_RAX, 1, 7, ISO_S64);
    case 53: return iso_shift(ISO_RAX, 4, 31, ISO_S64);
    case 54: return iso_shift(ISO_RAX, 4, 1, ISO_S64);
    /* setcc / cmovcc */
    case 55: return iso_setcc(ISO_RAX, ISO_CC_E);
    case 56: return iso_setcc(ISO_R12, ISO_CC_B);
    case 57: return iso_setcc(ISO_RDI, ISO_CC_NE);
    case 58: return iso_cmov(ISO_CC_L, ISO_RAX, ISO_RDX, ISO_S64);
    case 59: return iso_cmov(ISO_CC_E, ISO_R11, ISO_RAX, ISO_S32);
    /* multiply, divide, sign extension */
    case 60: return iso_imul_ri(ISO_R11, 16, ISO_S32);
    case 61: return iso_imul_ri(ISO_RAX, 0x1234, ISO_S64);
    case 62: return iso_op0f(0xaf, ISO_R11, ISO_RAX, ISO_S32, 1, 0);
    case 63: return iso_grp3(4, ISO_RCX, ISO_S32);
    case 64: return iso_grp3(6, ISO_RCX, ISO_S32);
    case 65: return iso_grp3(7, ISO_RCX, ISO_S64);
    case 66: return iso_grp3(3, ISO_RAX, ISO_S64);
    case 67: return iso_grp3(2, ISO_R12, ISO_S32);
    case 68: return iso_grp3_imm(0, ISO_RAX, 0x1234, ISO_S64);
    case 69: return iso_cdq(ISO_S32);
    case 70: return iso_cdq(ISO_S64);
    /* stack and control */
    case 71: return iso_push(ISO_R11);
    case 72: return iso_pop(ISO_R11);
    case 73: return iso_push_imm(0x12345678);
    case 74: return iso_push_imm(-1);
    case 75: return iso_push_imm(0x7f);
    case 76: return iso_ff_reg(2, ISO_R11);
    case 77: return iso_ff_reg(4, ISO_R11);
    case 78: return raw4(0x41, 0xff, 0x57, 0x10);
    case 79: return raw4(0x41, 0xff, 0x56, 0x08);
    /* SSE scalar floating point */
    case 80: return iso_op0f_mem(0x10, 0, 0, iso_mem_m3(0x10), ISO_S32, 1, 0xf3);
    case 81: return iso_op0f_mem(0x11, 0, 0, iso_mem_m3(0x10), ISO_S32, 0, 0xf3);
    case 82: return iso_op0f(0x10, 3, 4, ISO_S32, 1, 0xf2);
    case 83: return iso_op0f(0x58, 0, 1, ISO_S32, 1, 0xf3);
    case 84: return iso_op0f(0x5c, 0, 1, ISO_S32, 1, 0xf3);
    case 85: return iso_op0f(0x59, 0, 1, ISO_S32, 1, 0xf3);
    case 86: return iso_op0f(0x5e, 0, 1, ISO_S32, 1, 0xf3);
    case 87: return iso_op0f(0x51, 0, 1, ISO_S32, 1, 0xf3);
    case 88: return iso_op0f(0x5d, 0, 1, ISO_S32, 1, 0xf3);
    case 89: return iso_op0f(0x5f, 0, 1, ISO_S32, 1, 0xf3);
    case 90: return iso_op0f(0x58, 0, 1, ISO_S32, 1, 0xf2);
    case 91: return iso_op0f(0x5c, 0, 1, ISO_S32, 1, 0xf2);
    case 92: return iso_op0f(0x59, 0, 1, ISO_S32, 1, 0xf2);
    case 93: return iso_op0f(0x5e, 0, 1, ISO_S32, 1, 0xf2);
    case 94: return iso_op0f(0x51, 0, 1, ISO_S32, 1, 0xf2);
    case 95: return iso_op0f(0x5d, 0, 1, ISO_S32, 1, 0xf2);
    case 96: return iso_op0f(0x5f, 0, 1, ISO_S32, 1, 0xf2);
    case 97: return iso_op0f(0x5a, 0, 0, ISO_S32, 1, 0xf3);
    case 98: return iso_op0f(0x5a, 0, 0, ISO_S32, 1, 0xf2);
    case 99: return iso_op0f(0x2a, 0, ISO_RAX, ISO_S32, 1, 0xf3);
    case 100: return iso_op0f(0x2a, 0, ISO_RAX, ISO_S64, 1, 0xf3);
    case 101: return iso_op0f(0x2a, 0, ISO_RAX, ISO_S32, 1, 0xf2);
    case 102: return iso_op0f(0x2a, 0, ISO_RAX, ISO_S64, 1, 0xf2);
    case 103: return iso_op0f(0x2c, ISO_RAX, 0, ISO_S32, 1, 0xf3);
    case 104: return iso_op0f(0x2c, ISO_RAX, 0, ISO_S64, 1, 0xf3);
    case 105: return iso_op0f(0x2c, ISO_RAX, 1, ISO_S32, 1, 0xf2);
    case 106: return iso_op0f(0x2c, ISO_RAX, 1, ISO_S64, 1, 0xf2);
    case 107: return iso_op0f(0x2d, ISO_RAX, 0, ISO_S32, 1, 0xf3);
    case 108: return iso_op0f(0x2d, ISO_RAX, 1, ISO_S64, 1, 0xf2);
    case 109: return iso_op0f(0x2e, 0, 1, ISO_S32, 1, 0);
    case 110: return iso_op0f(0x2e, 0, 1, ISO_S32, 1, 0x66);
    case 111: return iso_op0f(0x2f, 0, 1, ISO_S32, 1, 0);
    case 112: return iso_op0f(0x2f, 0, 1, ISO_S32, 1, 0x66);
    case 113: return iso_op0f(0x7e, ISO_RAX, 0, ISO_S32, 1, 0x66);
    case 114: return iso_op0f(0x6e, 0, ISO_RAX, ISO_S32, 1, 0x66);
    case 115: return iso_op0f(0x7e, 0, 1, ISO_S32, 1, 0xf3);
    case 116: return iso_op0f(0x7e, ISO_RAX, 0, ISO_S64, 1, 0x66);
    case 117: return iso_op0f(0x6e, 0, ISO_RAX, ISO_S64, 1, 0x66);
    case 118: return iso_op0f(0xef, 0, 0, ISO_S32, 1, 0x66);
    case 119: return iso_op0f(0x57, 0, 1, ISO_S32, 1, 0);
    case 120: return iso_op0f(0x57, 0, 1, ISO_S32, 1, 0x66);
    case 121: return iso_op0f(0x54, 0, 1, ISO_S32, 1, 0x66);
    case 122: return iso_op0f(0x56, 0, 1, ISO_S32, 1, 0x66);
    case 123: return iso_op0f(0x28, 2, 3, ISO_S32, 1, 0);
    case 124: return iso_op0f(0x10, 2, 3, ISO_S32, 1, 0);
    case 125: return iso_op0f3a_imm(0x0a, 0, 1, 0x0b, 0x66);
    case 126: return iso_op0f3a_imm(0x0b, 0, 1, 0x0b, 0x66);
    case 127: return iso_op0f_mem(0x5a, 0, 0, iso_mem_m2(ISO_R11, 8), ISO_S32, 1, 0xf3);
    case 128: return iso_op0f_mem(0x2f, 0, 0, iso_mem_m2(ISO_R11, 8), ISO_S32, 1, 0x66);
    case 129: return iso_op0f_mem(0x58, 0, 0, iso_mem_m2(ISO_R11, 8), ISO_S32, 1, 0xf3);
    case 130: return iso_op0f_mem(0x2e, 0, 0, iso_mem_m2(ISO_R11, 8), ISO_S32, 1, 0);
    default: {
        iso_insn in;
        memset(&in, 0, sizeof in);
        return in;
    }
    }
}
#endif
