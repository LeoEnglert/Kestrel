/* Kestrel verifier: table-driven x86-64 instruction decoder (KST-15).
 *
 * TRUSTED CODE. Read verifier/verifier.h first.
 *
 * Structure
 *   1. prefixes   legacy prefixes (66 67 F0 F2 F3, segments), then optional REX
 *   2. opcode     one byte, or 0F xx, 0F 38 xx, 0F 3A xx  -> table entry
 *   3. resolve    an entry may redirect by mandatory prefix (PFX), by
 *                 modrm.reg (GRP) or by modrm.mod == 3 (SPLIT)
 *   4. validate   prefixes against the final entry (allowlist rules below)
 *   5. operands   modrm / SIB / displacement / immediate, then register masks
 *
 * Every table entry with mn == NULL (and no redirect flag) is "unsupported".
 * The decoder reads bytes only through get(), which enforces both the
 * caller's `avail` and the architectural 15-byte limit.
 *
 * Prefix rules (stricter than the CPU, on purpose):
 *   - REX must be the last prefix (a legacy prefix after REX is rejected).
 *   - F2 and F3 together, or two different segment prefixes: rejected.
 *   - F2/F3 only where the entry requires one (SSE mandatory prefix, popcnt,
 *     lzcnt, tzcnt, pause, endbr64); never as REP/REPNE/XACQUIRE/BND.
 *   - 66 on SSE entries is a mandatory prefix; on integer entries it selects
 *     16-bit operands, except where the entry forbids it (branches, push/pop).
 *   - LOCK only on lockable entries with a memory destination.
 *   - Segment and 67 prefixes only on instructions with a memory operand.
 *     They are reported, not judged: the verifier decides (ADR-0007). */
#include "verifier/verifier.h"

#include <string.h>

/* ---- operand descriptors: kind << 4 | size ------------------------------ */
enum {
    K_NONE, K_E, K_G, K_Z, K_I, K_J, K_A, K_C, K_ONE, K_V, K_W, K_M, K_R, K_U,
};
/* Sizes: b w d q = 1 2 4 8; v = operand size; z = imm of v (max 4);
 * x = 16; y = 4 or 8 by REX.W; c = 8 or 16 by REX.W (cmpxchg8b/16b). */
enum { S_0, S_B, S_W, S_D, S_Q, S_V, S_Z, S_X, S_Y, S_C };

#define OD(k, s) (uint8_t)((k) << 4 | (s))
#define Eb OD(K_E, S_B)
#define Ew OD(K_E, S_W)
#define Ed OD(K_E, S_D)
#define Eq OD(K_E, S_Q)
#define Ev OD(K_E, S_V)
#define Ey OD(K_E, S_Y)
#define Gb OD(K_G, S_B)
#define Gv OD(K_G, S_V)
#define Gy OD(K_G, S_Y)
#define Zb OD(K_Z, S_B)
#define Zv OD(K_Z, S_V)
#define Zq OD(K_Z, S_Q)
#define Ib OD(K_I, S_B)
#define Iz OD(K_I, S_Z)
#define Iv OD(K_I, S_V)
#define Jb OD(K_J, S_B)
#define Jz OD(K_J, S_Z)
#define AL OD(K_A, S_B)
#define rAX OD(K_A, S_V)
#define CL OD(K_C, S_B)
#define ONE OD(K_ONE, S_B)
#define Vx OD(K_V, S_X)
#define Wx OD(K_W, S_X)
#define Wq OD(K_W, S_Q)
#define Wd OD(K_W, S_D)
#define Ww OD(K_W, S_W)
#define Ux OD(K_U, S_X)
#define Mx OD(K_M, S_X)
#define Mq OD(K_M, S_Q)
#define Mb OD(K_M, S_B)
#define My OD(K_M, S_Y)
#define Mc OD(K_M, S_C)
#define Mv OD(K_M, S_V)
#define Rv OD(K_R, S_V)

/* access: 2 bits per operand */
#define R  1
#define W  2
#define RW 3
#define A(a, b, c) (uint8_t)((a) | (b) << 2 | (c) << 4)

/* entry flags */
#define F_MODRM  (1u << 0)
#define F_GRP    (1u << 1)  /* redirect: grp[x][modrm.reg] */
#define F_PFX    (1u << 2)  /* redirect: pfx[x][none,66,F3,F2] */
#define F_SPLIT  (1u << 3)  /* redirect: split[x][mod==3] */
#define F_EXACT  (1u << 4)  /* modrm byte must equal x */
#define F_D64    (1u << 5)  /* operand size is always 64; 66 rejected */
#define F_NO66   (1u << 6)  /* 66 prefix rejected */
#define F_LOCK   (1u << 7)  /* LOCK allowed with memory destination */
#define F_ZX     (1u << 8)  /* full write of operand 0 (32-bit GPR => zero-extend) */
#define F_FR     (1u << 9)  /* reads flags */
#define F_FW     (1u << 10) /* writes flags */
#define F_NOACC  (1u << 11) /* memory operand not accessed */
#define F_STACK  (1u << 12) /* implicit push/pop through rsp */
#define F_CC     (1u << 13) /* condition code in low opcode nibble */
#define F_NP     (1u << 14) /* mandatory: no 66/F2/F3 */
#define F_66     (1u << 15) /* mandatory 66 */
#define F_F3     (1u << 16) /* mandatory F3 */
#define F_F2     (1u << 17) /* mandatory F2 */
#define F_REQW   (1u << 18) /* REX.W required */
#define F_REDIR  (F_GRP | F_PFX | F_SPLIT)
#define F_MAND   (F_NP | F_66 | F_F3 | F_F2)

/* implicit register profiles */
enum { IMP_NONE, IMP_MULDIV, IMP_CBW, IMP_CWD, IMP_CMPXCHG, IMP_CX8B, IMP_XMM0 };

typedef struct ent {
    const char *mn;  /* objdump -M intel mnemonic; "a|b" = variants (see kv_mnemonic) */
    uint8_t op;      /* kv_op */
    uint8_t o[3];    /* operand descriptors */
    uint8_t acc;     /* A(...) */
    uint8_t x;       /* redirect index or exact modrm byte */
    uint8_t imp;     /* IMP_* */
    uint32_t f;      /* F_* */
} ent;

#define E_(mn, op, a, b, c, acc, f)        { mn, op, { a, b, c }, acc, 0, 0, f }
#define EI(mn, op, a, b, c, acc, f, imp)   { mn, op, { a, b, c }, acc, 0, imp, f }
#define EX(mn, op, a, b, c, acc, f, x)     { mn, op, { a, b, c }, acc, x, 0, f }
#define GRP(n)   { NULL, 0, { 0, 0, 0 }, 0, n, 0, F_GRP | F_MODRM }
#define PFX(n)   { NULL, 0, { 0, 0, 0 }, 0, n, 0, F_PFX }
#define SPLIT(n) { NULL, 0, { 0, 0, 0 }, 0, n, 0, F_SPLIT | F_MODRM }

/* Short forms */
#define M_ F_MODRM
#define O_ KV_OP_OTHER
#define X_ KV_OP_SSE

/* ---- redirect table indices -------------------------------------------- */
enum {
    G_80, G_81, G_83, G_8F, G_C0, G_C1, G_C6, G_C7, G_D0, G_D1, G_D2, G_D3,
    G_F6, G_F7, G_FE, G_FF, G_0F18, G_0F1F, G_0F71, G_0F72, G_0F73, G_0FAE,
    G_0FBA, G_0FC7, G__N
};
enum {
    P_10, P_11, P_12, P_13, P_14, P_15, P_16, P_17, P_1E, P_28, P_29, P_2A,
    P_2B, P_2C, P_2D, P_2E, P_2F, P_50, P_51, P_52, P_53, P_54, P_55, P_56,
    P_57, P_58, P_59, P_5A, P_5B, P_5C, P_5D, P_5E, P_5F, P_6F, P_70, P_7C,
    P_7D, P_7E, P_7F, P_B8, P_BC, P_BD, P_C2, P_C6, P_D0, P_E6, P_F0, P_38F0,
    P_38F1, P__N
};
enum { S_12, S_16, S__N };

/* ---- one-byte map ------------------------------------------------------- */
#define ALU(b, mn, op, fl, lk, zx, a0)                                     \
    [b + 0] = E_(mn, op, Eb, Gb, 0, A(a0, R, 0), M_ | lk | fl),            \
    [b + 1] = E_(mn, op, Ev, Gv, 0, A(a0, R, 0), M_ | lk | fl | zx),       \
    [b + 2] = E_(mn, op, Gb, Eb, 0, A(a0, R, 0), M_ | fl),                 \
    [b + 3] = E_(mn, op, Gv, Ev, 0, A(a0, R, 0), M_ | fl | zx),            \
    [b + 4] = E_(mn, op, AL, Ib, 0, A(a0, R, 0), fl),                      \
    [b + 5] = E_(mn, op, rAX, Iz, 0, A(a0, R, 0), fl | zx)

#define CC8(b, mn, op, a, f) \
    [b + 0] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), [b + 1] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), \
    [b + 2] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), [b + 3] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), \
    [b + 4] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), [b + 5] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), \
    [b + 6] = E_(mn, op, a, 0, 0, A(R, 0, 0), f), [b + 7] = E_(mn, op, a, 0, 0, A(R, 0, 0), f)

#define STK (F_D64 | F_STACK)

static const ent map0[256] = {
    ALU(0x00, "add", KV_OP_ADD, F_FW, F_LOCK, F_ZX, RW),
    ALU(0x08, "or",  KV_OP_OR,  F_FW, F_LOCK, F_ZX, RW),
    ALU(0x10, "adc", O_,        F_FR | F_FW, F_LOCK, F_ZX, RW),
    ALU(0x18, "sbb", O_,        F_FR | F_FW, F_LOCK, F_ZX, RW),
    ALU(0x20, "and", KV_OP_AND, F_FW, F_LOCK, F_ZX, RW),
    ALU(0x28, "sub", KV_OP_SUB, F_FW, F_LOCK, F_ZX, RW),
    ALU(0x30, "xor", KV_OP_XOR, F_FW, F_LOCK, F_ZX, RW),
    ALU(0x38, "cmp", KV_OP_CMP, F_FW, 0, 0, R),
    [0x50] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x51] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x52] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x53] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x54] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x55] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x56] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x57] = E_("push", KV_OP_PUSH, Zq, 0, 0, A(R, 0, 0), STK),
    [0x58] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x59] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5a] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5b] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5c] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5d] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5e] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x5f] = E_("pop", KV_OP_POP, Zq, 0, 0, A(W, 0, 0), STK),
    [0x63] = E_("movsxd", O_, Gv, Ed, 0, A(W, R, 0), M_ | F_REQW),
    [0x68] = E_("push", KV_OP_PUSH, Iz, 0, 0, 0, STK),
    [0x69] = E_("imul", O_, Gv, Ev, Iz, A(W, R, 0), M_ | F_ZX | F_FW),
    [0x6a] = E_("push", KV_OP_PUSH, Ib, 0, 0, 0, STK),
    [0x6b] = E_("imul", O_, Gv, Ev, Ib, A(W, R, 0), M_ | F_ZX | F_FW),
    CC8(0x70, "j", KV_OP_JCC, Jb, F_D64 | F_FR | F_CC),
    CC8(0x78, "j", KV_OP_JCC, Jb, F_D64 | F_FR | F_CC),
    [0x80] = GRP(G_80), [0x81] = GRP(G_81), [0x83] = GRP(G_83),
    [0x84] = E_("test", KV_OP_TEST, Eb, Gb, 0, A(R, R, 0), M_ | F_FW),
    [0x85] = E_("test", KV_OP_TEST, Ev, Gv, 0, A(R, R, 0), M_ | F_FW),
    [0x86] = E_("xchg", KV_OP_XCHG, Eb, Gb, 0, A(RW, RW, 0), M_ | F_LOCK),
    [0x87] = E_("xchg", KV_OP_XCHG, Ev, Gv, 0, A(RW, RW, 0), M_ | F_LOCK),
    [0x88] = E_("mov", KV_OP_MOV, Eb, Gb, 0, A(W, R, 0), M_),
    [0x89] = E_("mov", KV_OP_MOV, Ev, Gv, 0, A(W, R, 0), M_ | F_ZX),
    [0x8a] = E_("mov", KV_OP_MOV, Gb, Eb, 0, A(W, R, 0), M_),
    [0x8b] = E_("mov", KV_OP_MOV, Gv, Ev, 0, A(W, R, 0), M_ | F_ZX),
    [0x8d] = E_("lea", KV_OP_LEA, Gv, Mv, 0, A(W, 0, 0), M_ | F_ZX | F_NOACC),
    [0x8f] = GRP(G_8F),
    /* 0x90 is special-cased in kv_decode (nop / pause / xchg r8). */
    [0x90] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x91] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x92] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x93] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x94] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x95] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x96] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x97] = E_("xchg", KV_OP_XCHG, Zv, rAX, 0, A(RW, RW, 0), 0),
    [0x98] = EI("cbw|cwde|cdqe", O_, 0, 0, 0, 0, 0, IMP_CBW),
    [0x99] = EI("cwd|cdq|cqo", O_, 0, 0, 0, 0, 0, IMP_CWD),
    [0xa8] = E_("test", KV_OP_TEST, AL, Ib, 0, A(R, R, 0), F_FW),
    [0xa9] = E_("test", KV_OP_TEST, rAX, Iz, 0, A(R, R, 0), F_FW),
    [0xb0] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb1] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb2] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb3] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb4] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb5] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb6] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb7] = E_("mov", KV_OP_MOV, Zb, Ib, 0, A(W, 0, 0), 0),
    [0xb8] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xb9] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xba] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xbb] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xbc] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xbd] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xbe] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xbf] = E_("mov|movabs", KV_OP_MOV, Zv, Iv, 0, A(W, 0, 0), F_ZX),
    [0xc0] = GRP(G_C0), [0xc1] = GRP(G_C1),
    [0xc3] = E_("ret", KV_OP_RET, 0, 0, 0, 0, STK),
    [0xc6] = GRP(G_C6), [0xc7] = GRP(G_C7),
    [0xcc] = E_("int3", KV_OP_TRAP, 0, 0, 0, 0, 0),
    [0xd0] = GRP(G_D0), [0xd1] = GRP(G_D1), [0xd2] = GRP(G_D2), [0xd3] = GRP(G_D3),
    [0xe8] = E_("call", KV_OP_CALL, Jz, 0, 0, A(R, 0, 0), STK),
    [0xe9] = E_("jmp", KV_OP_JMP, Jz, 0, 0, A(R, 0, 0), F_D64),
    [0xeb] = E_("jmp", KV_OP_JMP, Jb, 0, 0, A(R, 0, 0), F_D64),
    [0xf5] = E_("cmc", O_, 0, 0, 0, 0, F_FR | F_FW),
    [0xf6] = GRP(G_F6), [0xf7] = GRP(G_F7),
    [0xf8] = E_("clc", O_, 0, 0, 0, 0, F_FW),
    [0xf9] = E_("stc", O_, 0, 0, 0, 0, F_FW),
    [0xfe] = GRP(G_FE), [0xff] = GRP(G_FF),
};

/* ---- 0F map ------------------------------------------------------------- */
#define P66(mn)  E_(mn, X_, Vx, Wx, 0, A(RW, R, 0), M_ | F_66)
#define P66I(mn) E_(mn, X_, Vx, Wx, Ib, A(RW, R, 0), M_ | F_66)

static const ent map1[256] = {
    [0x0b] = E_("ud2", KV_OP_TRAP, 0, 0, 0, 0, 0),
    [0x10] = PFX(P_10), [0x11] = PFX(P_11), [0x12] = PFX(P_12), [0x13] = PFX(P_13),
    [0x14] = PFX(P_14), [0x15] = PFX(P_15), [0x16] = PFX(P_16), [0x17] = PFX(P_17),
    [0x18] = GRP(G_0F18),
    [0x1e] = PFX(P_1E),
    [0x1f] = GRP(G_0F1F),
    [0x28] = PFX(P_28), [0x29] = PFX(P_29), [0x2a] = PFX(P_2A), [0x2b] = PFX(P_2B),
    [0x2c] = PFX(P_2C), [0x2d] = PFX(P_2D), [0x2e] = PFX(P_2E), [0x2f] = PFX(P_2F),
    CC8(0x40, "cmov", O_, 0, 0), /* operands fixed up below via cmov_ent */
    CC8(0x48, "cmov", O_, 0, 0),
    [0x50] = PFX(P_50), [0x51] = PFX(P_51), [0x52] = PFX(P_52), [0x53] = PFX(P_53),
    [0x54] = PFX(P_54), [0x55] = PFX(P_55), [0x56] = PFX(P_56), [0x57] = PFX(P_57),
    [0x58] = PFX(P_58), [0x59] = PFX(P_59), [0x5a] = PFX(P_5A), [0x5b] = PFX(P_5B),
    [0x5c] = PFX(P_5C), [0x5d] = PFX(P_5D), [0x5e] = PFX(P_5E), [0x5f] = PFX(P_5F),
    [0x60] = P66("punpcklbw"), [0x61] = P66("punpcklwd"), [0x62] = P66("punpckldq"),
    [0x63] = P66("packsswb"),  [0x64] = P66("pcmpgtb"),   [0x65] = P66("pcmpgtw"),
    [0x66] = P66("pcmpgtd"),   [0x67] = P66("packuswb"),  [0x68] = P66("punpckhbw"),
    [0x69] = P66("punpckhwd"), [0x6a] = P66("punpckhdq"), [0x6b] = P66("packssdw"),
    [0x6c] = P66("punpcklqdq"), [0x6d] = P66("punpckhqdq"),
    [0x6e] = E_("movd|movq", X_, Vx, Ey, 0, A(W, R, 0), M_ | F_66),
    [0x6f] = PFX(P_6F), [0x70] = PFX(P_70),
    [0x71] = GRP(G_0F71), [0x72] = GRP(G_0F72), [0x73] = GRP(G_0F73),
    [0x74] = P66("pcmpeqb"), [0x75] = P66("pcmpeqw"), [0x76] = P66("pcmpeqd"),
    [0x7c] = PFX(P_7C), [0x7d] = PFX(P_7D), [0x7e] = PFX(P_7E), [0x7f] = PFX(P_7F),
    CC8(0x80, "j", KV_OP_JCC, Jz, F_D64 | F_FR | F_CC),
    CC8(0x88, "j", KV_OP_JCC, Jz, F_D64 | F_FR | F_CC),
    CC8(0x90, "set", O_, 0, 0), /* operands fixed up below via setcc_ent */
    CC8(0x98, "set", O_, 0, 0),
    /* bt/bts/btr/btc with a REGISTER bit offset address memory far outside
     * the operand (up to +-2^60 bytes): the memory forms are accepted only as
     * pattern BT (verify.c bit_offset_masked, spec §4.2). */
    [0xa3] = E_("bt", O_, Ev, Gv, 0, A(R, R, 0), M_ | F_FW),
    [0xa4] = E_("shld", O_, Ev, Gv, Ib, A(RW, R, 0), M_ | F_FW),
    [0xa5] = E_("shld", O_, Ev, Gv, CL, A(RW, R, R), M_ | F_FW),
    [0xab] = E_("bts", O_, Ev, Gv, 0, A(RW, R, 0), M_ | F_FW | F_LOCK),
    [0xac] = E_("shrd", O_, Ev, Gv, Ib, A(RW, R, 0), M_ | F_FW),
    [0xad] = E_("shrd", O_, Ev, Gv, CL, A(RW, R, R), M_ | F_FW),
    [0xae] = GRP(G_0FAE),
    [0xaf] = E_("imul", O_, Gv, Ev, 0, A(RW, R, 0), M_ | F_ZX | F_FW),
    [0xb0] = EI("cmpxchg", O_, Eb, Gb, 0, A(RW, R, 0), M_ | F_LOCK | F_FW, IMP_CMPXCHG),
    [0xb1] = EI("cmpxchg", O_, Ev, Gv, 0, A(RW, R, 0), M_ | F_LOCK | F_FW, IMP_CMPXCHG),
    [0xb3] = E_("btr", O_, Ev, Gv, 0, A(RW, R, 0), M_ | F_FW | F_LOCK),
    [0xb6] = E_("movzx", O_, Gv, Eb, 0, A(W, R, 0), M_ | F_ZX),
    [0xb7] = E_("movzx", O_, Gv, Ew, 0, A(W, R, 0), M_ | F_ZX),
    [0xb8] = PFX(P_B8),
    [0xba] = GRP(G_0FBA),
    [0xbb] = E_("btc", O_, Ev, Gv, 0, A(RW, R, 0), M_ | F_FW | F_LOCK),
    [0xbc] = PFX(P_BC), [0xbd] = PFX(P_BD),
    [0xbe] = E_("movsx", O_, Gv, Eb, 0, A(W, R, 0), M_ | F_ZX),
    [0xbf] = E_("movsx", O_, Gv, Ew, 0, A(W, R, 0), M_ | F_ZX),
    [0xc0] = E_("xadd", O_, Eb, Gb, 0, A(RW, RW, 0), M_ | F_LOCK | F_FW),
    [0xc1] = E_("xadd", O_, Ev, Gv, 0, A(RW, RW, 0), M_ | F_LOCK | F_FW),
    [0xc2] = PFX(P_C2),
    [0xc3] = E_("movnti", O_, My, Gy, 0, A(W, R, 0), M_ | F_NP),
    [0xc4] = E_("pinsrw", X_, Vx, Ew, Ib, A(RW, R, 0), M_ | F_66),
    [0xc5] = E_("pextrw", X_, Gy, Ux, Ib, A(W, R, 0), M_ | F_66),
    [0xc6] = PFX(P_C6),
    [0xc7] = GRP(G_0FC7),
    [0xc8] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xc9] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xca] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xcb] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xcc] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xcd] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xce] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xcf] = E_("bswap", O_, Zv, 0, 0, A(RW, 0, 0), F_NO66 | F_ZX),
    [0xd0] = PFX(P_D0),
    [0xd1] = P66("psrlw"), [0xd2] = P66("psrld"), [0xd3] = P66("psrlq"),
    [0xd4] = P66("paddq"), [0xd5] = P66("pmullw"),
    [0xd6] = E_("movq", X_, Wq, Vx, 0, A(W, R, 0), M_ | F_66),
    [0xd7] = E_("pmovmskb", X_, Gy, Ux, 0, A(W, R, 0), M_ | F_66),
    [0xd8] = P66("psubusb"), [0xd9] = P66("psubusw"), [0xda] = P66("pminub"),
    [0xdb] = P66("pand"),    [0xdc] = P66("paddusb"), [0xdd] = P66("paddusw"),
    [0xde] = P66("pmaxub"),  [0xdf] = P66("pandn"),   [0xe0] = P66("pavgb"),
    [0xe1] = P66("psraw"),   [0xe2] = P66("psrad"),   [0xe3] = P66("pavgw"),
    [0xe4] = P66("pmulhuw"), [0xe5] = P66("pmulhw"),  [0xe6] = PFX(P_E6),
    [0xe7] = E_("movntdq", X_, Mx, Vx, 0, A(W, R, 0), M_ | F_66),
    [0xe8] = P66("psubsb"),  [0xe9] = P66("psubsw"),  [0xea] = P66("pminsw"),
    [0xeb] = P66("por"),     [0xec] = P66("paddsb"),  [0xed] = P66("paddsw"),
    [0xee] = P66("pmaxsw"),  [0xef] = P66("pxor"),    [0xf0] = PFX(P_F0),
    [0xf1] = P66("psllw"),   [0xf2] = P66("pslld"),   [0xf3] = P66("psllq"),
    [0xf4] = P66("pmuludq"), [0xf5] = P66("pmaddwd"), [0xf6] = P66("psadbw"),
    /* 0xf7 maskmovdqu stores through implicit rdi: deliberately absent. */
    [0xf8] = P66("psubb"),   [0xf9] = P66("psubw"),   [0xfa] = P66("psubd"),
    [0xfb] = P66("psubq"),   [0xfc] = P66("paddb"),   [0xfd] = P66("paddw"),
    [0xfe] = P66("paddd"),
};

/* cmovcc and setcc share one entry each; CC8 above only marks validity. */
static const ent cmov_ent  = E_("cmov", O_, Gv, Ev, 0, A(RW, R, 0), M_ | F_FR | F_CC);
static const ent setcc_ent = E_("set", O_, Eb, 0, 0, A(W, 0, 0), M_ | F_FR | F_CC);

/* ---- 0F 38 map (all 66-prefixed except crc32) --------------------------- */
#define PMOV(mn, w) E_(mn, X_, Vx, w, 0, A(W, R, 0), M_ | F_66)
static const ent map2[256] = {
    [0x00] = P66("pshufb"),   [0x01] = P66("phaddw"),  [0x02] = P66("phaddd"),
    [0x03] = P66("phaddsw"),  [0x04] = P66("pmaddubsw"), [0x05] = P66("phsubw"),
    [0x06] = P66("phsubd"),   [0x07] = P66("phsubsw"), [0x08] = P66("psignb"),
    [0x09] = P66("psignw"),   [0x0a] = P66("psignd"),  [0x0b] = P66("pmulhrsw"),
    [0x10] = EI("pblendvb", X_, Vx, Wx, 0, A(RW, R, 0), M_ | F_66, IMP_XMM0),
    [0x14] = EI("blendvps", X_, Vx, Wx, 0, A(RW, R, 0), M_ | F_66, IMP_XMM0),
    [0x15] = EI("blendvpd", X_, Vx, Wx, 0, A(RW, R, 0), M_ | F_66, IMP_XMM0),
    [0x17] = E_("ptest", X_, Vx, Wx, 0, A(R, R, 0), M_ | F_66 | F_FW),
    [0x1c] = P66("pabsb"), [0x1d] = P66("pabsw"), [0x1e] = P66("pabsd"),
    [0x20] = PMOV("pmovsxbw", Wq), [0x21] = PMOV("pmovsxbd", Wd),
    [0x22] = PMOV("pmovsxbq", Ww), [0x23] = PMOV("pmovsxwd", Wq),
    [0x24] = PMOV("pmovsxwq", Wd), [0x25] = PMOV("pmovsxdq", Wq),
    [0x28] = P66("pmuldq"), [0x29] = P66("pcmpeqq"),
    [0x2a] = E_("movntdqa", X_, Vx, Mx, 0, A(W, R, 0), M_ | F_66),
    [0x2b] = P66("packusdw"),
    [0x30] = PMOV("pmovzxbw", Wq), [0x31] = PMOV("pmovzxbd", Wd),
    [0x32] = PMOV("pmovzxbq", Ww), [0x33] = PMOV("pmovzxwd", Wq),
    [0x34] = PMOV("pmovzxwq", Wd), [0x35] = PMOV("pmovzxdq", Wq),
    [0x37] = P66("pcmpgtq"),
    [0x38] = P66("pminsb"), [0x39] = P66("pminsd"), [0x3a] = P66("pminuw"),
    [0x3b] = P66("pminud"), [0x3c] = P66("pmaxsb"), [0x3d] = P66("pmaxsd"),
    [0x3e] = P66("pmaxuw"), [0x3f] = P66("pmaxud"),
    [0x40] = P66("pmulld"), [0x41] = E_("phminposuw", X_, Vx, Wx, 0, A(W, R, 0), M_ | F_66),
    [0xf0] = PFX(P_38F0), [0xf1] = PFX(P_38F1),
};

/* ---- 0F 3A map (all 66-prefixed, imm8) ---------------------------------- */
static const ent map3[256] = {
    [0x08] = P66I("roundps"), [0x09] = P66I("roundpd"),
    [0x0a] = E_("roundss", X_, Vx, Wd, Ib, A(RW, R, 0), M_ | F_66),
    [0x0b] = E_("roundsd", X_, Vx, Wq, Ib, A(RW, R, 0), M_ | F_66),
    [0x0c] = P66I("blendps"), [0x0d] = P66I("blendpd"), [0x0e] = P66I("pblendw"),
    [0x0f] = P66I("palignr"),
    [0x14] = E_("pextrb", X_, Eb, Vx, Ib, A(W, R, 0), M_ | F_66),
    [0x15] = E_("pextrw", X_, Ew, Vx, Ib, A(W, R, 0), M_ | F_66),
    [0x16] = E_("pextrd|pextrq", X_, Ey, Vx, Ib, A(W, R, 0), M_ | F_66),
    [0x17] = E_("extractps", X_, Ed, Vx, Ib, A(W, R, 0), M_ | F_66),
    [0x20] = E_("pinsrb", X_, Vx, Eb, Ib, A(RW, R, 0), M_ | F_66),
    [0x21] = E_("insertps", X_, Vx, Wd, Ib, A(RW, R, 0), M_ | F_66),
    [0x22] = E_("pinsrd|pinsrq", X_, Vx, Ey, Ib, A(RW, R, 0), M_ | F_66),
    [0x40] = P66I("dpps"), [0x41] = P66I("dppd"), [0x42] = P66I("mpsadbw"),
    [0x44] = P66I("pclmulqdq"),
};

/* ---- groups: indexed by modrm.reg -------------------------------------- */
#define G1(a, b, zx) {                                                            \
    E_("add", KV_OP_ADD, a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FW | zx),           \
    E_("or",  KV_OP_OR,  a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FW | zx),           \
    E_("adc", O_,        a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FR | F_FW | zx),    \
    E_("sbb", O_,        a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FR | F_FW | zx),    \
    E_("and", KV_OP_AND, a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FW | zx),           \
    E_("sub", KV_OP_SUB, a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FW | zx),           \
    E_("xor", KV_OP_XOR, a, b, 0, A(RW, R, 0), M_ | F_LOCK | F_FW | zx),           \
    E_("cmp", KV_OP_CMP, a, b, 0, A(R, R, 0),  M_ | F_FW) }
/* Shifts/rotates: never F_ZX (keep the zero-extension set minimal). /6 (sal
 * alias) is not accepted. */
#define G2(a, b) {                                                     \
    E_("rol", O_, a, b, 0, A(RW, R, 0), M_ | F_FW),                    \
    E_("ror", O_, a, b, 0, A(RW, R, 0), M_ | F_FW),                    \
    E_("rcl", O_, a, b, 0, A(RW, R, 0), M_ | F_FR | F_FW),             \
    E_("rcr", O_, a, b, 0, A(RW, R, 0), M_ | F_FR | F_FW),             \
    E_("shl", O_, a, b, 0, A(RW, R, 0), M_ | F_FW),                    \
    E_("shr", O_, a, b, 0, A(RW, R, 0), M_ | F_FW),                    \
    { 0 },                                                             \
    E_("sar", O_, a, b, 0, A(RW, R, 0), M_ | F_FW) }
#define G3(a, imm, zx) {                                                        \
    E_("test", KV_OP_TEST, a, imm, 0, A(R, R, 0), M_ | F_FW),                   \
    { 0 },                                                                      \
    E_("not", O_, a, 0, 0, A(RW, 0, 0), M_ | F_LOCK | zx),                      \
    E_("neg", O_, a, 0, 0, A(RW, 0, 0), M_ | F_LOCK | F_FW | zx),               \
    EI("mul", O_, a, 0, 0, A(R, 0, 0), M_ | F_FW, IMP_MULDIV),                  \
    EI("imul", O_, a, 0, 0, A(R, 0, 0), M_ | F_FW, IMP_MULDIV),                 \
    EI("div", O_, a, 0, 0, A(R, 0, 0), M_ | F_FW, IMP_MULDIV),                  \
    EI("idiv", O_, a, 0, 0, A(R, 0, 0), M_ | F_FW, IMP_MULDIV) }

static const ent grp[G__N][8] = {
    [G_80] = G1(Eb, Ib, 0),
    [G_81] = G1(Ev, Iz, F_ZX),
    [G_83] = G1(Ev, Ib, F_ZX),
    [G_8F] = { E_("pop", KV_OP_POP, Eq, 0, 0, A(W, 0, 0), M_ | STK) },
    [G_C0] = G2(Eb, Ib), [G_C1] = G2(Ev, Ib),
    [G_D0] = G2(Eb, ONE), [G_D1] = G2(Ev, ONE),
    [G_D2] = G2(Eb, CL), [G_D3] = G2(Ev, CL),
    [G_C6] = { E_("mov", KV_OP_MOV, Eb, Ib, 0, A(W, 0, 0), M_) },
    [G_C7] = { E_("mov", KV_OP_MOV, Ev, Iz, 0, A(W, 0, 0), M_ | F_ZX) },
    [G_F6] = G3(Eb, Ib, 0),
    [G_F7] = G3(Ev, Iz, F_ZX),
    [G_FE] = {
        E_("inc", O_, Eb, 0, 0, A(RW, 0, 0), M_ | F_LOCK | F_FW),
        E_("dec", O_, Eb, 0, 0, A(RW, 0, 0), M_ | F_LOCK | F_FW) },
    [G_FF] = {
        E_("inc", O_, Ev, 0, 0, A(RW, 0, 0), M_ | F_LOCK | F_FW | F_ZX),
        E_("dec", O_, Ev, 0, 0, A(RW, 0, 0), M_ | F_LOCK | F_FW | F_ZX),
        E_("call", KV_OP_CALL, Eq, 0, 0, A(R, 0, 0), M_ | STK),
        { 0 },
        E_("jmp", KV_OP_JMP, Eq, 0, 0, A(R, 0, 0), M_ | F_D64),
        { 0 },
        E_("push", KV_OP_PUSH, Eq, 0, 0, A(R, 0, 0), M_ | STK) },
    [G_0F18] = {
        E_("prefetchnta", O_, Mb, 0, 0, A(R, 0, 0), M_ | F_NO66),
        E_("prefetcht0", O_, Mb, 0, 0, A(R, 0, 0), M_ | F_NO66),
        E_("prefetcht1", O_, Mb, 0, 0, A(R, 0, 0), M_ | F_NO66),
        E_("prefetcht2", O_, Mb, 0, 0, A(R, 0, 0), M_ | F_NO66) },
    [G_0F1F] = { E_("nop", KV_OP_NOP, Ev, 0, 0, 0, M_ | F_NOACC) },
    [G_0F71] = {
        [2] = E_("psrlw", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [4] = E_("psraw", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [6] = E_("psllw", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66) },
    [G_0F72] = {
        [2] = E_("psrld", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [4] = E_("psrad", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [6] = E_("pslld", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66) },
    [G_0F73] = {
        [2] = E_("psrlq", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [3] = E_("psrldq", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [6] = E_("psllq", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66),
        [7] = E_("pslldq", X_, Ux, Ib, 0, A(RW, 0, 0), M_ | F_66) },
    /* 0F AE: only the fences (register form, rm = 0). fxsave/fxrstor,
     * ldmxcsr/stmxcsr, xsave*, clflush, rd/wr{fs,gs}base are excluded. */
    [G_0FAE] = {
        [5] = EX("lfence", KV_OP_FENCE, 0, 0, 0, 0, M_ | F_EXACT | F_NO66, 0xe8),
        [6] = EX("mfence", KV_OP_FENCE, 0, 0, 0, 0, M_ | F_EXACT | F_NO66, 0xf0),
        [7] = EX("sfence", KV_OP_FENCE, 0, 0, 0, 0, M_ | F_EXACT | F_NO66, 0xf8) },
    [G_0FBA] = {
        [4] = E_("bt",  O_, Ev, Ib, 0, A(R, R, 0),  M_ | F_FW),
        [5] = E_("bts", O_, Ev, Ib, 0, A(RW, R, 0), M_ | F_FW | F_LOCK),
        [6] = E_("btr", O_, Ev, Ib, 0, A(RW, R, 0), M_ | F_FW | F_LOCK),
        [7] = E_("btc", O_, Ev, Ib, 0, A(RW, R, 0), M_ | F_FW | F_LOCK) },
    [G_0FC7] = {
        [1] = EI("cmpxchg8b|cmpxchg16b", O_, Mc, 0, 0, A(RW, 0, 0),
                 M_ | F_LOCK | F_FW | F_NO66, IMP_CX8B) },
};

/* ---- mandatory-prefix tables: [none, 66, F3, F2] ------------------------ */
#define NP_(mn, a, b, c, acc)  E_(mn, X_, a, b, c, acc, M_ | F_NP)
#define P6_(mn, a, b, c, acc)  E_(mn, X_, a, b, c, acc, M_ | F_66)
#define F3_(mn, a, b, c, acc)  E_(mn, X_, a, b, c, acc, M_ | F_F3)
#define F2_(mn, a, b, c, acc)  E_(mn, X_, a, b, c, acc, M_ | F_F2)
#define ARITH4(ps, pd, ss, sd) {                         \
    NP_(ps, Vx, Wx, 0, A(RW, R, 0)), P6_(pd, Vx, Wx, 0, A(RW, R, 0)), \
    F3_(ss, Vx, Wd, 0, A(RW, R, 0)), F2_(sd, Vx, Wq, 0, A(RW, R, 0)) }
#define LOGIC2(ps, pd) { NP_(ps, Vx, Wx, 0, A(RW, R, 0)), P6_(pd, Vx, Wx, 0, A(RW, R, 0)) }

static const ent pfx[P__N][4] = {
    [P_10] = { NP_("movups", Vx, Wx, 0, A(W, R, 0)), P6_("movupd", Vx, Wx, 0, A(W, R, 0)),
               F3_("movss", Vx, Wd, 0, A(RW, R, 0)), F2_("movsd", Vx, Wq, 0, A(RW, R, 0)) },
    [P_11] = { NP_("movups", Wx, Vx, 0, A(W, R, 0)), P6_("movupd", Wx, Vx, 0, A(W, R, 0)),
               F3_("movss", Wd, Vx, 0, A(W, R, 0)), F2_("movsd", Wq, Vx, 0, A(W, R, 0)) },
    [P_12] = { SPLIT(S_12), P6_("movlpd", Vx, Mq, 0, A(RW, R, 0)),
               F3_("movsldup", Vx, Wx, 0, A(W, R, 0)), F2_("movddup", Vx, Wq, 0, A(W, R, 0)) },
    [P_13] = { NP_("movlps", Mq, Vx, 0, A(W, R, 0)), P6_("movlpd", Mq, Vx, 0, A(W, R, 0)) },
    [P_14] = LOGIC2("unpcklps", "unpcklpd"),
    [P_15] = LOGIC2("unpckhps", "unpckhpd"),
    [P_16] = { SPLIT(S_16), P6_("movhpd", Vx, Mq, 0, A(RW, R, 0)),
               F3_("movshdup", Vx, Wx, 0, A(W, R, 0)) },
    [P_17] = { NP_("movhps", Mq, Vx, 0, A(W, R, 0)), P6_("movhpd", Mq, Vx, 0, A(W, R, 0)) },
    [P_1E] = { [2] = EX("endbr64", KV_OP_NOP, 0, 0, 0, 0, M_ | F_F3 | F_EXACT, 0xfa) },
    [P_28] = { NP_("movaps", Vx, Wx, 0, A(W, R, 0)), P6_("movapd", Vx, Wx, 0, A(W, R, 0)) },
    [P_29] = { NP_("movaps", Wx, Vx, 0, A(W, R, 0)), P6_("movapd", Wx, Vx, 0, A(W, R, 0)) },
    [P_2A] = { [2] = F3_("cvtsi2ss", Vx, Ey, 0, A(RW, R, 0)),
               [3] = F2_("cvtsi2sd", Vx, Ey, 0, A(RW, R, 0)) },
    [P_2B] = { NP_("movntps", Mx, Vx, 0, A(W, R, 0)), P6_("movntpd", Mx, Vx, 0, A(W, R, 0)) },
    [P_2C] = { [2] = F3_("cvttss2si", Gy, Wd, 0, A(W, R, 0)),
               [3] = F2_("cvttsd2si", Gy, Wq, 0, A(W, R, 0)) },
    [P_2D] = { [2] = F3_("cvtss2si", Gy, Wd, 0, A(W, R, 0)),
               [3] = F2_("cvtsd2si", Gy, Wq, 0, A(W, R, 0)) },
    [P_2E] = { E_("ucomiss", X_, Vx, Wd, 0, A(R, R, 0), M_ | F_NP | F_FW),
               E_("ucomisd", X_, Vx, Wq, 0, A(R, R, 0), M_ | F_66 | F_FW) },
    [P_2F] = { E_("comiss", X_, Vx, Wd, 0, A(R, R, 0), M_ | F_NP | F_FW),
               E_("comisd", X_, Vx, Wq, 0, A(R, R, 0), M_ | F_66 | F_FW) },
    [P_50] = { NP_("movmskps", Gy, Ux, 0, A(W, R, 0)), P6_("movmskpd", Gy, Ux, 0, A(W, R, 0)) },
    [P_51] = ARITH4("sqrtps", "sqrtpd", "sqrtss", "sqrtsd"),
    [P_52] = { NP_("rsqrtps", Vx, Wx, 0, A(W, R, 0)), { 0 }, F3_("rsqrtss", Vx, Wd, 0, A(RW, R, 0)) },
    [P_53] = { NP_("rcpps", Vx, Wx, 0, A(W, R, 0)), { 0 }, F3_("rcpss", Vx, Wd, 0, A(RW, R, 0)) },
    [P_54] = LOGIC2("andps", "andpd"),
    [P_55] = LOGIC2("andnps", "andnpd"),
    [P_56] = LOGIC2("orps", "orpd"),
    [P_57] = LOGIC2("xorps", "xorpd"),
    [P_58] = ARITH4("addps", "addpd", "addss", "addsd"),
    [P_59] = ARITH4("mulps", "mulpd", "mulss", "mulsd"),
    [P_5A] = { NP_("cvtps2pd", Vx, Wq, 0, A(W, R, 0)), P6_("cvtpd2ps", Vx, Wx, 0, A(W, R, 0)),
               F3_("cvtss2sd", Vx, Wd, 0, A(RW, R, 0)), F2_("cvtsd2ss", Vx, Wq, 0, A(RW, R, 0)) },
    [P_5B] = { NP_("cvtdq2ps", Vx, Wx, 0, A(W, R, 0)), P6_("cvtps2dq", Vx, Wx, 0, A(W, R, 0)),
               F3_("cvttps2dq", Vx, Wx, 0, A(W, R, 0)) },
    [P_5C] = ARITH4("subps", "subpd", "subss", "subsd"),
    [P_5D] = ARITH4("minps", "minpd", "minss", "minsd"),
    [P_5E] = ARITH4("divps", "divpd", "divss", "divsd"),
    [P_5F] = ARITH4("maxps", "maxpd", "maxss", "maxsd"),
    [P_6F] = { [1] = P6_("movdqa", Vx, Wx, 0, A(W, R, 0)), [2] = F3_("movdqu", Vx, Wx, 0, A(W, R, 0)) },
    [P_70] = { [1] = P6_("pshufd", Vx, Wx, Ib, A(W, R, 0)),
               [2] = F3_("pshufhw", Vx, Wx, Ib, A(W, R, 0)),
               [3] = F2_("pshuflw", Vx, Wx, Ib, A(W, R, 0)) },
    [P_7C] = { [1] = P6_("haddpd", Vx, Wx, 0, A(RW, R, 0)), [3] = F2_("haddps", Vx, Wx, 0, A(RW, R, 0)) },
    [P_7D] = { [1] = P6_("hsubpd", Vx, Wx, 0, A(RW, R, 0)), [3] = F2_("hsubps", Vx, Wx, 0, A(RW, R, 0)) },
    [P_7E] = { [1] = P6_("movd|movq", Ey, Vx, 0, A(W, R, 0)), [2] = F3_("movq", Vx, Wq, 0, A(W, R, 0)) },
    [P_7F] = { [1] = P6_("movdqa", Wx, Vx, 0, A(W, R, 0)), [2] = F3_("movdqu", Wx, Vx, 0, A(W, R, 0)) },
    [P_B8] = { [2] = E_("popcnt", O_, Gv, Ev, 0, A(W, R, 0), M_ | F_F3 | F_FW | F_ZX) },
    [P_BC] = { E_("bsf", O_, Gv, Ev, 0, A(RW, R, 0), M_ | F_NP | F_FW), { 0 },
               E_("tzcnt", O_, Gv, Ev, 0, A(W, R, 0), M_ | F_F3 | F_FW | F_ZX) },
    [P_BD] = { E_("bsr", O_, Gv, Ev, 0, A(RW, R, 0), M_ | F_NP | F_FW), { 0 },
               E_("lzcnt", O_, Gv, Ev, 0, A(W, R, 0), M_ | F_F3 | F_FW | F_ZX) },
    [P_C2] = { NP_("cmpps", Vx, Wx, Ib, A(RW, R, 0)), P6_("cmppd", Vx, Wx, Ib, A(RW, R, 0)),
               F3_("cmpss", Vx, Wd, Ib, A(RW, R, 0)), F2_("cmpsd", Vx, Wq, Ib, A(RW, R, 0)) },
    [P_C6] = { NP_("shufps", Vx, Wx, Ib, A(RW, R, 0)), P6_("shufpd", Vx, Wx, Ib, A(RW, R, 0)) },
    [P_D0] = { [1] = P6_("addsubpd", Vx, Wx, 0, A(RW, R, 0)), [3] = F2_("addsubps", Vx, Wx, 0, A(RW, R, 0)) },
    [P_E6] = { [1] = P6_("cvttpd2dq", Vx, Wx, 0, A(W, R, 0)),
               [2] = F3_("cvtdq2pd", Vx, Wq, 0, A(W, R, 0)),
               [3] = F2_("cvtpd2dq", Vx, Wx, 0, A(W, R, 0)) },
    [P_F0] = { [3] = F2_("lddqu", Vx, Mx, 0, A(W, R, 0)) },
    [P_38F0] = { [3] = E_("crc32", O_, Gy, Eb, 0, A(RW, R, 0), M_ | F_F2) },
    [P_38F1] = { [3] = E_("crc32", O_, Gy, Ey, 0, A(RW, R, 0), M_ | F_F2) },
};

/* ---- mod split tables: [memory, register] ------------------------------- */
static const ent split[S__N][2] = {
    [S_12] = { NP_("movlps", Vx, Mq, 0, A(RW, R, 0)), NP_("movhlps", Vx, Ux, 0, A(RW, R, 0)) },
    [S_16] = { NP_("movhps", Vx, Mq, 0, A(RW, R, 0)), NP_("movlhps", Vx, Ux, 0, A(RW, R, 0)) },
};

/* Special entries for opcode 0x90 without REX.B. */
static const ent e_nop   = E_("nop", KV_OP_NOP, 0, 0, 0, 0, 0);
static const ent e_nop66 = E_("xchg", KV_OP_NOP, 0, 0, 0, 0, 0);   /* 66 90 = xchg ax,ax */
static const ent e_pause = E_("pause", KV_OP_NOP, 0, 0, 0, 0, F_F3);

/* ---- byte reader -------------------------------------------------------- */
typedef struct rd {
    const uint8_t *buf;
    size_t avail, pos;
    kv_dec_status err;
} rd;

static bool get(rd *r, uint8_t *b)
{
    if (r->pos >= 15) { r->err = KV_DEC_UNSUPPORTED; return false; }
    if (r->pos >= r->avail) { r->err = KV_DEC_TRUNCATED; return false; }
    *b = r->buf[r->pos++];
    return true;
}

/* Read an n-byte little-endian value (n = 1, 2, 4, 8), sign-extended. */
static bool get_imm(rd *r, unsigned n, int64_t *v)
{
    uint64_t u = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t b;
        if (!get(r, &b)) return false;
        u |= (uint64_t)b << (8 * i);
    }
    if (n < 8) {
        uint64_t sign = 1ull << (8 * n - 1);
        u = (u ^ sign) - sign;
    }
    *v = (int64_t)u;
    return true;
}

static bool is_valid(const ent *e) { return e->mn != NULL || (e->f & F_REDIR); }

/* ---- the decoder -------------------------------------------------------- */
static kv_dec_status fail(kv_insn *out, kv_dec_status s)
{
    memset(out, 0, sizeof *out);
    return s;
}

kv_dec_status kv_decode(const uint8_t *buf, size_t avail, uint64_t addr, kv_insn *out)
{
    rd r = { buf, avail, 0, KV_DEC_OK };
    uint8_t b, pf = 0, seg = 0, rex = 0;
    memset(out, 0, sizeof *out);

    /* 1. legacy prefixes, then optional REX */
    for (;;) {
        if (!get(&r, &b)) return fail(out, r.err);
        uint8_t s = 0;
        switch (b) {
        case 0xf0: pf |= KV_PFX_LOCK; continue;
        case 0xf2: pf |= KV_PFX_REPNE; continue;
        case 0xf3: pf |= KV_PFX_REP; continue;
        case 0x66: pf |= KV_PFX_OPSIZE; continue;
        case 0x67: pf |= KV_PFX_ADDR32; continue;
        case 0x26: s = KV_SEG_ES; break;
        case 0x2e: s = KV_SEG_CS; break;
        case 0x36: s = KV_SEG_SS; break;
        case 0x3e: s = KV_SEG_DS; break;
        case 0x64: s = KV_SEG_FS; break;
        case 0x65: s = KV_SEG_GS; break;
        default: break;
        }
        if (!s) break;
        if (seg && seg != s) return fail(out, KV_DEC_UNSUPPORTED);
        seg = s;
    }
    if ((pf & KV_PFX_REP) && (pf & KV_PFX_REPNE)) return fail(out, KV_DEC_UNSUPPORTED);
    if ((b & 0xf0) == 0x40) {
        rex = b;
        pf |= KV_PFX_REX;
        if (!get(&r, &b)) return fail(out, r.err);
        if ((b & 0xf0) == 0x40) return fail(out, KV_DEC_UNSUPPORTED); /* REX REX */
        switch (b) { /* legacy prefix after REX: REX would be ignored */
        case 0xf0: case 0xf2: case 0xf3: case 0x66: case 0x67:
        case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65:
            return fail(out, KV_DEC_UNSUPPORTED);
        }
    }
    const bool rw = rex & 8, rr = rex & 4, rx = rex & 2, rb = rex & 1;

    /* 2. opcode */
    uint8_t map = 0, opc = b;
    const ent *e;
    if (b == 0x0f) {
        if (!get(&r, &opc)) return fail(out, r.err);
        map = 1;
        if (opc == 0x38 || opc == 0x3a) {
            map = opc == 0x38 ? 2 : 3;
            if (!get(&r, &opc)) return fail(out, r.err);
        }
    }
    switch (map) {
    case 0:  e = &map0[opc]; break;
    case 1:  e = &map1[opc]; break;
    case 2:  e = &map2[opc]; break;
    default: e = &map3[opc]; break;
    }
    if (map == 0 && opc == 0x90 && !rb) {
        if (rex) return fail(out, KV_DEC_UNSUPPORTED);
        e = (pf & KV_PFX_REP) ? &e_pause : (pf & KV_PFX_OPSIZE) ? &e_nop66 : &e_nop;
    }
    if (map == 1 && (opc & 0xf0) == 0x40) e = &cmov_ent;
    if (map == 1 && (opc & 0xf0) == 0x90) e = &setcc_ent;

    /* 3. resolve redirects (at most PFX -> SPLIT/GRP, i.e. 2 levels) */
    uint8_t modrm = 0;
    bool have_modrm = false;
    for (int depth = 0; is_valid(e) && (e->f & F_REDIR); depth++) {
        if (depth >= 3) return fail(out, KV_DEC_UNSUPPORTED);
        if (e->f & F_PFX) {
            unsigned i = (pf & KV_PFX_REPNE) ? 3 : (pf & KV_PFX_REP) ? 2 : (pf & KV_PFX_OPSIZE) ? 1 : 0;
            e = &pfx[e->x][i];
            continue;
        }
        if (!have_modrm) {
            if (!get(&r, &modrm)) return fail(out, r.err);
            have_modrm = true;
        }
        if (e->f & F_GRP) e = &grp[e->x][(modrm >> 3) & 7];
        else e = &split[e->x][(modrm >> 6) == 3];
    }
    if (!is_valid(e)) return fail(out, KV_DEC_UNSUPPORTED);
    if ((e->f & F_MODRM) && !have_modrm) {
        if (!get(&r, &modrm)) return fail(out, r.err);
        have_modrm = true;
    }
    const unsigned mod = modrm >> 6;
    const bool is_mem = have_modrm && mod != 3;

    /* 4. prefix validation */
    const bool p66 = pf & KV_PFX_OPSIZE, pf3 = pf & KV_PFX_REP, pf2 = pf & KV_PFX_REPNE;
    if (e->f & F_MAND) {
        bool ok = (e->f & F_NP) ? (!p66 && !pf3 && !pf2)
                : (e->f & F_66) ? (p66 && !pf3 && !pf2)
                : (e->f & F_F3) ? (!p66 && pf3)
                : (!p66 && pf2);
        if (!ok) return fail(out, KV_DEC_UNSUPPORTED);
    } else if (pf3 || pf2) {
        return fail(out, KV_DEC_UNSUPPORTED);
    }
    if (p66 && (e->f & (F_D64 | F_NO66))) return fail(out, KV_DEC_UNSUPPORTED);
    if ((e->f & F_REQW) && !rw) return fail(out, KV_DEC_UNSUPPORTED);
    if ((pf & KV_PFX_LOCK) && !((e->f & F_LOCK) && is_mem)) return fail(out, KV_DEC_UNSUPPORTED);
    if ((seg || (pf & KV_PFX_ADDR32)) && !is_mem) return fail(out, KV_DEC_UNSUPPORTED);
    if ((e->f & F_EXACT) && modrm != e->x) return fail(out, KV_DEC_UNSUPPORTED);

    /* operand size */
    uint8_t osz;
    if (e->f & F_D64) osz = 8;
    else if (e->f & F_MAND) osz = rw ? 8 : 4;
    else osz = rw ? 8 : p66 ? 2 : 4;

    /* 5a. memory operand (modrm/SIB/displacement) */
    kv_mem mem = { KV_REG_NONE, KV_REG_NONE, 1, 0, 0 };
    if (is_mem) {
        unsigned rm = modrm & 7;
        if (rm == 4) {
            uint8_t sib;
            if (!get(&r, &sib)) return fail(out, r.err);
            unsigned idx = ((sib >> 3) & 7) | (rx ? 8 : 0);
            mem.scale = (uint8_t)(1u << (sib >> 6));
            mem.index = idx == KV_RSP ? KV_REG_NONE : (uint8_t)idx;
            if ((sib & 7) == 5 && mod == 0) mem.base = KV_REG_NONE; /* disp32 follows */
            else mem.base = (uint8_t)((sib & 7) | (rb ? 8 : 0));
        } else if (rm == 5 && mod == 0) {
            mem.base = KV_REG_RIP;
        } else {
            mem.base = (uint8_t)(rm | (rb ? 8 : 0));
        }
        int64_t d = 0;
        if (mod == 1) { if (!get_imm(&r, 1, &d)) return fail(out, r.err); }
        else if (mod == 2 || mem.base == KV_REG_NONE || mem.base == KV_REG_RIP) {
            if (!get_imm(&r, 4, &d)) return fail(out, r.err);
        }
        mem.disp = (int32_t)d;
    }

    /* 5b. operands */
    kv_insn *o = out;
    o->attr = 0;
    for (int i = 0; i < 3 && e->o[i]; i++) {
        unsigned k = e->o[i] >> 4, s = e->o[i] & 15;
        unsigned acc = (e->acc >> (2 * i)) & 3;
        unsigned sz = s == S_B ? 1 : s == S_W ? 2 : s == S_D ? 4 : s == S_Q ? 8
                    : s == S_V ? osz : s == S_Z ? (osz == 2 ? 2 : 4) : s == S_X ? 16
                    : s == S_Y ? (rw ? 8 : 4) : s == S_C ? (rw ? 16 : 8) : 0;
        kv_operand *op = &o->ops[o->nops++];
        op->size = (uint8_t)sz;
        op->access = (uint8_t)acc;
        unsigned reg = 0;
        bool xmm = false;
        switch (k) {
        case K_E: case K_W: case K_M: case K_R: case K_U:
            if (is_mem) {
                if (k == K_R || k == K_U) return fail(out, KV_DEC_UNSUPPORTED);
                op->kind = KV_OPK_MEM;
                mem.size = (e->f & F_NOACC) ? 0 : (uint8_t)sz;
                o->attr |= KV_A_MEM | ((e->f & F_NOACC) ? KV_A_MEM_NOACC : 0);
                continue;
            }
            if (k == K_M) return fail(out, KV_DEC_UNSUPPORTED);
            reg = (modrm & 7) | (rb ? 8 : 0);
            xmm = k == K_W || k == K_U;
            break;
        case K_G: reg = ((modrm >> 3) & 7) | (rr ? 8 : 0); break;
        case K_V: reg = ((modrm >> 3) & 7) | (rr ? 8 : 0); xmm = true; break;
        case K_Z: reg = (opc & 7) | (rb ? 8 : 0); break;
        case K_A: reg = KV_RAX; break;
        case K_C: reg = KV_RCX; break;
        case K_ONE:
            op->kind = KV_OPK_IMM;
            o->imm = 1;
            o->attr |= KV_A_IMM;
            continue;
        case K_I: {
            unsigned n = s == S_V ? osz : sz;
            if (!get_imm(&r, n, &o->imm)) return fail(out, r.err);
            op->kind = KV_OPK_IMM;
            o->attr |= KV_A_IMM;
            continue;
        }
        case K_J:
            if (!get_imm(&r, sz, &o->rel)) return fail(out, r.err);
            op->kind = KV_OPK_REL;
            o->attr |= KV_A_REL;
            continue;
        default:
            return fail(out, KV_DEC_UNSUPPORTED);
        }
        op->kind = KV_OPK_REG;
        if (xmm) {
            op->rclass = KV_RC_XMM;
            op->reg = (uint8_t)reg;
            if (acc & R) o->xmm_read |= (uint16_t)(1u << reg);
            if (acc & W) o->xmm_write |= (uint16_t)(1u << reg);
            continue;
        }
        /* Without any REX prefix, byte registers 4..7 are ah, ch, dh, bh. */
        if (sz == 1 && !rex && reg >= 4 && reg < 8) {
            op->rclass = KV_RC_GPR8H;
            reg -= 4;
        } else {
            op->rclass = KV_RC_GPR;
        }
        op->reg = (uint8_t)reg;
        if (acc & R) o->gpr_read |= (uint16_t)(1u << reg);
        if (acc & W) o->gpr_write |= (uint16_t)(1u << reg);
    }
    if (o->attr & KV_A_MEM) {
        if (mem.base < 16) o->gpr_read |= (uint16_t)(1u << mem.base);
        if (mem.index < 16) o->gpr_read |= (uint16_t)(1u << mem.index);
        o->mem = mem;
    }

    /* implicit operands */
    const uint16_t AX = 1u << KV_RAX, CX = 1u << KV_RCX, DX = 1u << KV_RDX, BX = 1u << KV_RBX;
    switch (e->imp) {
    case IMP_MULDIV:
        o->gpr_read |= AX; o->gpr_write |= AX;
        if (e->o[0] != Eb) { o->gpr_read |= DX; o->gpr_write |= DX; }
        break;
    case IMP_CBW:     o->gpr_read |= AX; o->gpr_write |= AX; break;
    case IMP_CWD:     o->gpr_read |= AX; o->gpr_write |= DX; break;
    case IMP_CMPXCHG: o->gpr_read |= AX; o->gpr_write |= AX; break;
    case IMP_CX8B:
        o->gpr_read |= AX | DX | BX | CX; o->gpr_write |= AX | DX; break;
    case IMP_XMM0:    o->xmm_read |= 1; break;
    default: break;
    }
    if (e->f & F_STACK) {
        o->gpr_read |= 1u << KV_RSP;
        o->gpr_write |= 1u << KV_RSP;
        o->attr |= KV_A_STACK;
    }

    /* attributes */
    if ((e->f & F_ZX) && o->ops[0].kind == KV_OPK_REG && o->ops[0].rclass == KV_RC_GPR &&
        o->ops[0].size == 4 && (o->ops[0].access & W))
        o->attr |= KV_A_ZEXT32;
    if (e->f & F_FR) o->attr |= KV_A_FLAGS_R;
    if (e->f & F_FW) o->attr |= KV_A_FLAGS_W;
    if (e->f & F_CC) { o->attr |= KV_A_COND; o->cond = opc & 15; }
    if ((e->op == KV_OP_JMP || e->op == KV_OP_CALL) && !(o->attr & KV_A_REL))
        o->attr |= KV_A_INDIRECT;

    o->len = (uint8_t)r.pos;
    if (o->attr & KV_A_REL) o->target = addr + o->len + (uint64_t)o->rel;
    o->op = e->op;
    o->map = map;
    o->opcode = opc;
    o->modrm = modrm;
    o->has_modrm = have_modrm;
    o->prefixes = pf;
    o->rex = rex;
    o->seg = seg;
    o->opsize = (e->o[0] & 15) == S_B ? 1 : osz;
    o->mn = e->mn;
    return KV_DEC_OK;
}

/* ---- mnemonics ---------------------------------------------------------- */
static const char *const cc_names[16] = {
    "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g",
};

const char *kv_mnemonic(const kv_insn *in, char *buf, size_t bufsize)
{
    if (!buf || bufsize == 0) return "?";
    buf[0] = 0;
    if (!in->mn) return buf;
    /* "a|b" selects by REX.W, "a|b|c" by operand size 2/4/8. */
    const char *p = in->mn;
    unsigned nvar = 1;
    for (const char *q = p; *q; q++) nvar += *q == '|';
    unsigned want = nvar == 2 ? ((in->rex & 8) ? 1 : 0)
                  : nvar == 3 ? (in->opsize == 2 ? 0 : in->opsize == 4 ? 1 : 2) : 0;
    for (unsigned v = 0; v < want; v++) p = strchr(p, '|') + 1;
    size_t n = 0;
    while (p[n] && p[n] != '|') n++;
    if (n >= bufsize) n = bufsize - 1;
    memcpy(buf, p, n);
    buf[n] = 0;
    if ((in->attr & KV_A_COND) && n + 3 < bufsize) strcat(buf, cc_names[in->cond & 15]);
    return buf;
}
