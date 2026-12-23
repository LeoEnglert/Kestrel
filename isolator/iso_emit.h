/* Kestrel isolator: emitter library (KST-87) -- bundle-aware x86-64 encoder and
 * the Software Fault Isolation patterns of docs/spec/isolation-abi.md.
 *
 * Shared by every backend (Wasm, later the assembly rewriter). The emitter
 * owns a code buffer organised in 32-byte bundles: no instruction crosses a
 * bundle boundary (ABI §7.2), patterns are locked into one bundle (§7.3–7.5),
 * runtime calls and yield calls end on bundle boundaries, direct branches
 * only target instruction starts. The output is exactly what the verifier
 * (verifier/verify.c) checks; nothing here is trusted.
 *
 * Window layout constants used by the patterns follow verifier/verifier.h
 * (r15 = window base, r14 = task control block). */
#ifndef KESTREL_ISOLATOR_ISO_EMIT_H
#define KESTREL_ISOLATOR_ISO_EMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- registers (hardware numbers) -------------------------------------- */
enum {
    ISO_RAX = 0, ISO_RCX, ISO_RDX, ISO_RBX, ISO_RSP, ISO_RBP, ISO_RSI, ISO_RDI,
    ISO_R8, ISO_R9, ISO_R10, ISO_R11, ISO_R12, ISO_R13, ISO_R14, ISO_R15,
    ISO_RIP = 16,     /* memory base only */
    ISO_NONE = 0xff,  /* absent base / index */
};

/* Condition codes (jcc / setcc / cmovcc order). */
enum {
    ISO_CC_O = 0, ISO_CC_NO, ISO_CC_B, ISO_CC_AE, ISO_CC_E, ISO_CC_NE, ISO_CC_BE, ISO_CC_A, ISO_CC_S,
    ISO_CC_NS, ISO_CC_P, ISO_CC_NP, ISO_CC_L, ISO_CC_GE, ISO_CC_LE, ISO_CC_G,
};

#define ISO_BUNDLE 32 /* bytes; a bundle is the unit of control-flow masking */

/* Operand sizes in bytes. */
enum { ISO_S8 = 1, ISO_S16 = 2, ISO_S32 = 4, ISO_S64 = 8 };

/* ALU operations for the r/m forms (opcode family index). */
enum { ISO_ADD = 0, ISO_OR, ISO_ADC, ISO_SBB, ISO_AND, ISO_SUB, ISO_XOR, ISO_CMP };

/* ---- memory operand --------------------------------------------------- */
typedef struct iso_mem {
    uint8_t base;       /* register, ISO_RIP or ISO_NONE */
    uint8_t index;      /* register or ISO_NONE (never rsp) */
    uint8_t scale_log2; /* 0..3 */
    int32_t disp;
    bool force_disp32;  /* encode disp32 even when 0 or disp8 would do */
} iso_mem;

/* ---- instruction descriptor -------------------------------------------- */
/* An instruction is described independently of its encoding; iso_encode()
 * turns it into bytes. `raw` bytes take precedence (patterns with fixed
 * encodings). */
typedef struct iso_insn {
    uint8_t prefix;      /* 0, 0x66, 0xf2 or 0xf3 (single legacy prefix, mandatory for SSE) */
    uint8_t opcode[3];   /* one-byte map, 0F xx, 0F 38 xx, 0F 3A xx */
    uint8_t nopcode;
    bool w;              /* REX.W */
    bool has_modrm;
    uint8_t reg;         /* modrm.reg: register operand or /digit */
    bool rm_is_mem;
    uint8_t rm_reg;      /* register form: r/m register */
    bool rm_byte;        /* r/m register is a byte register */
    iso_mem mem;
    int64_t imm;
    uint8_t imm_len;     /* 0, 1, 2, 4 */
    uint8_t raw[15];
    uint8_t nraw;
} iso_insn;

/* Encode `in` into `out` (15 bytes); returns the length or 0 if the
 * descriptor cannot be encoded (absolute addressing, rsp as index...). */
size_t iso_encode(iso_insn in, uint8_t out[15]);

/* ---- constructors ---------------------------------------------------- */
iso_insn iso_alu_rr(unsigned alu, uint8_t dst, uint8_t src, unsigned size);     /* op dst, src (both registers) */
iso_insn iso_alu_rm(unsigned alu, uint8_t dst, iso_mem src, unsigned size);      /* op dst, [src] */
iso_insn iso_alu_mr(unsigned alu, iso_mem dst, uint8_t src, unsigned size);      /* op [dst], src */
iso_insn iso_alu_ri(unsigned alu, uint8_t dst, int64_t imm, unsigned size);       /* op dst, imm */
iso_insn iso_mov_rr(uint8_t dst, uint8_t src, unsigned size);
iso_insn iso_mov_rm(uint8_t dst, iso_mem src, unsigned size);                    /* mov dst, [src] */
iso_insn iso_mov_mr(iso_mem dst, uint8_t src, unsigned size);                     /* mov [dst], src */
iso_insn iso_mov_ri(uint8_t dst, int64_t imm, unsigned size);                     /* mov dst, imm (movabs for 64-bit) */
iso_insn iso_lea(uint8_t dst, iso_mem src, unsigned size);
/* Generic 0F-map two-operand instruction: direction 0 = "r/m, r" (dst is
 * r/m), 1 = "r, r/m" (dst is reg). rm_reg == ISO_NONE selects the memory
 * operand. Used for movzx/movsx/movsxd/imul/setcc-less ops and SSE. */
iso_insn iso_op0f(uint8_t opcode, uint8_t dst, uint8_t src, unsigned size, int dir, uint8_t prefix);
iso_insn iso_op0f_mem(uint8_t opcode, uint8_t dst, uint8_t src, iso_mem mem, unsigned size, int dir, uint8_t prefix); /* one side is memory */
iso_insn iso_op0f3a_imm(uint8_t opcode, uint8_t dst, uint8_t src, uint8_t imm8, uint8_t prefix); /* 0F 3A xx imm8 forms (roundss) */
iso_insn iso_op0f_imm(uint8_t opcode, uint8_t dst, uint8_t src, uint8_t imm8, uint8_t prefix); /* 0F xx /r ib (cmpps, shufps, pinsrw) */
iso_insn iso_op0f_u_imm(uint8_t opcode, unsigned digit, uint8_t xmm, uint8_t imm8, uint8_t prefix); /* 0F 71..73 /digit ib (psrlw, pslldq) */
iso_insn iso_shift(uint8_t dst, unsigned kind, uint8_t amount, unsigned size);  /* kind = hardware /digit: 4 = shl, 5 = shr, 7 = sar (6 is not accepted) */
iso_insn iso_shift_cl(uint8_t dst, unsigned kind, unsigned size);
iso_insn iso_grp1_reg(unsigned digit, uint8_t dst, int64_t imm, unsigned size);    /* 81/83 /digit r, imm (0 = test, ALU digits for shifts...) */
iso_insn iso_grp1_mem(unsigned digit, iso_mem dst, int64_t imm, unsigned size);  /* 81/83 /digit [mem], imm */
iso_insn iso_setcc(uint8_t dst, unsigned cc);
iso_insn iso_cmov(unsigned cc, uint8_t dst, uint8_t src, unsigned size);
iso_insn iso_cdq(unsigned size);   /* cdq / cqo */
iso_insn iso_grp3(unsigned digit, uint8_t dst, unsigned size);                   /* F7 /digit dst: 4 mul, 5 imul, 6 div, 7 idiv, 3 neg, 2 not */
iso_insn iso_push(uint8_t reg);
iso_insn iso_pop(uint8_t reg);
iso_insn iso_push_imm(int64_t imm);
iso_insn iso_xchg_rr(uint8_t a, uint8_t b, unsigned size);
iso_insn iso_imul_ri(uint8_t dst, int64_t imm, unsigned size);                   /* imul dst, dst, imm (69/6B) */
iso_insn iso_imul_rri(uint8_t dst, uint8_t src, int64_t imm, unsigned size);     /* imul dst, src, imm */
iso_insn iso_ff_reg(unsigned digit, uint8_t reg);                                  /* FF /digit reg: 2 = call r, 4 = jmp r */
iso_insn iso_test_rr(uint8_t dst, uint8_t src, unsigned size);                  /* test r/m, r */
iso_insn iso_movzx(uint8_t dst, uint8_t src, unsigned src_size);                   /* movzx r32, r8/r16 (zero-extends to 64) */
iso_insn iso_movsx(uint8_t dst, uint8_t src, unsigned src_size, unsigned dst_size); /* movsx r, r8/r16 */
iso_insn iso_movsxd(uint8_t dst, uint8_t src);                   /* movsxd r64, r/m32 */
iso_insn iso_movsxd_rm(uint8_t dst, iso_mem src);              /* movsxd r64, [mem] */
iso_insn iso_grp3_imm(unsigned digit, uint8_t dst, int64_t imm, unsigned size); /* F7 /digit r, imm (0 = test) */

/* ---- emitter --------------------------------------------------------------- */
typedef struct iso_emitter iso_emitter;

iso_emitter *iso_emit_new(void);
void iso_emit_free(iso_emitter *e);

/* Current code size (bytes emitted so far). Bytes left in the current bundle. */
size_t iso_emit_pos(const iso_emitter *e);
size_t iso_emit_room(const iso_emitter *e);

/* Emit one instruction; pads the rest of the bundle with int3 when it does
 * not fit. Raw bytes must be exactly one instruction. Returns 0 or -1 (OOM /
 * undecodable). */
int iso_emit_raw(iso_emitter *e, const uint8_t *bytes, size_t n);
int iso_emit_insn(iso_emitter *e, iso_insn in); /* one instruction from a descriptor */

/* Emit a pattern (several instructions that MUST lie in one bundle). */
int iso_emit_group(iso_emitter *e, const uint8_t *bytes, size_t n);

/* Pad with int3 to the next bundle start; pad so that `n` further bytes end
 * exactly at a bundle boundary. */
int iso_emit_align(iso_emitter *e);
int iso_emit_align_for(iso_emitter *e, size_t n);

/* Labels: branch targets. A label is bound once; binding is idempotent for
 * the same position. */
int iso_label_new(iso_emitter *e);
int iso_label_bind(iso_emitter *e, int label);
bool iso_label_bound(const iso_emitter *e, int label);
size_t iso_label_pos(const iso_emitter *e, int label);

/* Direct branches to a label: rel8 when the label is already bound within
 * reach, rel32 with a fixup otherwise. iso_emit_call pads so that the
 * return address (the next instruction) is a bundle start. */
int iso_emit_jcc(iso_emitter *e, unsigned cc, int label);
int iso_emit_jmp(iso_emitter *e, int label);
int iso_emit_call(iso_emitter *e, int label);
int iso_emit_push_label(iso_emitter *e, int label, uint32_t addend); /* push imm32 = label position + addend (window offset) */

/* Resolve all fixups. -1 if a label is unbound. */
int iso_emit_finish(iso_emitter *e);

/* The code (size multiple of 32 after finish). Owned by the emitter. */
const uint8_t *iso_emit_code(const iso_emitter *e, size_t *size);

/* ---- SFI patterns (isolation-abi.md §4–§8) --------------------------------- */
/* Bundle 0: `call qword [r15]` then 29 int3. */
int iso_emit_bundle0(iso_emitter *e);
/* FC: `sub qword [r14], k ; js yield` in one bundle, k in 1..127. The FC
 * head (the sub) is a legal branch target; *head_label receives a label
 * bound to it (may be NULL). */
int iso_emit_fuel_check(iso_emitter *e, uint8_t k, int yield_label, int *head_label);
/* Y: pads so that `call qword [r14+8]` ends at a bundle boundary; binds
 * `label` at the call. */
int iso_emit_yield_call(iso_emitter *e, int label);
/* P-IB: `sub [r14],k ; js yield ; and reg32,-32 ; add reg,r15 ; jmp reg` in
 * one bundle. `reg` not rsp/r14/r15. `yield_label` is the shared stub: after
 * the yield the code at the stub continues with another P-IB on `reg`
 * (iso_emit_yield_call then iso_emit_pib_resume) whose own js leads back
 * into the stub while fuel stays negative. */
int iso_emit_pib(iso_emitter *e, uint8_t reg, int yield_label);
/* Continuation after a shared yield stub: another P-IB on `reg` (it
 * re-checks fuel, then jumps). */
int iso_emit_pib_resume(iso_emitter *e, uint8_t reg, int yield_label);
/* Return: `pop reg` then P-IB on `reg`. */
int iso_emit_return(iso_emitter *e, int yield_label);
/* Runtime call: pads so that `call qword [r15 + 8*slot]` ends at a bundle
 * boundary. */
int iso_emit_runtime_call(iso_emitter *e, unsigned slot);
/* P-SP frame allocation / release: `sub esp, n ; add rsp, r15` and
 * `lea esp, [rsp+n] ; add rsp, r15`. */
int iso_emit_rsp_alloc(iso_emitter *e, uint32_t n);
int iso_emit_rsp_free(iso_emitter *e, uint32_t n);
/* `mov r64, qword [r14+32]` (thread pointer). */
int iso_emit_thread_ptr(iso_emitter *e, uint8_t dst);
/* Zero-extending index load for M2: `mov r11d, r32` (reg = src 32-bit). */
int iso_emit_zext_index(iso_emitter *e, uint8_t dst, uint8_t src);
/* ud2. */
int iso_emit_ud2(iso_emitter *e);
/* Build an M2 memory operand [r15 + idx*1 + disp]. */
iso_mem iso_mem_m2(uint8_t idx, int32_t disp);
/* Build an M1 operand [r15 + disp]. */
iso_mem iso_mem_m1(int32_t disp);
/* Build an M3 operand [rsp + disp]. */
iso_mem iso_mem_m3(int32_t disp);
/* M4 [rip + disp] (rarely needed: constants live at fixed window offsets). */
iso_mem iso_mem_m4(int32_t disp);

/* Trap table helpers for backends: emit `mov edi, code ; call [r15+8*1]` is
 * NOT offered: v1 backends trap with ud2 (SIGILL, ABI §10.1). */

#endif
