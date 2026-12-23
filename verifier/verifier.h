/* Kestrel verifier: public interface (KST-15, KST-16).
 *
 * The verifier is THE security boundary of Kestrel (ADR-0002, ADR-0007). This
 * header exposes the verifier proper (kv_verify_code: the rules of
 * isolation-abi.md sections 4-8 on top of the decoder), the x86-64
 * instruction decoder and the numeric constants of the Isolation ABI
 * (docs/spec/isolation-abi.md). Everything in verifier/ is trusted code: keep
 * it small, simple and exhaustively tested.
 *
 * Verification (isolation-abi.md section 11)
 * -------------------------------------------
 * One linear pass, bundle by bundle, with a look-back of at most four
 * instructions inside the current bundle (patterns are anchored on their last
 * instruction), recording per-byte flags (instruction start, interior of a
 * pattern, fuel-check head, yield call); then one pass over the direct
 * branches. Time and memory are O(code size). The verifier fails closed: any
 * decode error, unsupported instruction or rule violation rejects the image
 * with the offset of the offending instruction and a rule id (kv_rule).
 *
 * Tests (tests/verifier/)
 * ------------------------
 * test_x86_decode.c / x86_cases.inc   decoder against GNU as + objdump
 * test_verify.c / verify_cases.inc    rules against the corpus written in
 *                                     gen_verify_cases.py (assembled, tagged
 *                                     offsets, >= 2 attacks per rule)
 * test_verify_fuzz.c                  mutation fuzzer over the corpus and
 *                                     random images; KV_FUZZ_ITERS=<n> for a
 *                                     long run (make test runs ~20k mutants)
 *
 * Decoder design
 * --------------
 * The decoder is an ALLOWLIST: it recognises exactly the instruction forms a
 * Kestrel code generator is expected to emit (integer ALU, moves, branches,
 * stack ops, SSE..SSE4.1 basics, fences, nops, traps). Everything else --
 * including perfectly valid x86 instructions such as `syscall`, x87, MMX, AVX,
 * string instructions, far branches -- decodes as KV_DEC_UNSUPPORTED and must
 * be rejected by the verifier. The decoder never reads beyond `avail` bytes,
 * never more than 15 bytes, and never crashes on arbitrary input.
 *
 * The decoder does NOT decide what is safe; it only describes. In particular
 * it happily decodes `ret`, memory operands with arbitrary bases and segment
 * prefixes so that the verifier can produce precise error messages. */
#ifndef KESTREL_VERIFIER_H
#define KESTREL_VERIFIER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Isolation ABI constants (docs/spec/isolation-abi.md, ABI v1) ------- */
#define KV_ABI_VERSION        1u
#define KV_BUNDLE_SIZE        32u           /* bytes; code is split into bundles */
#define KV_BUNDLE_MASK        (~(uint32_t)(KV_BUNDLE_SIZE - 1)) /* 0xffffffe0 */
#define KV_WINDOW_SIZE        (1ull << 32)  /* per-domain sandbox window */
#define KV_WINDOW_ALIGN       (1ull << 32)  /* r15 is 4 GiB aligned */
#define KV_GUARD_BELOW        (1ull << 31)  /* min unmapped bytes below window */
#define KV_GUARD_ABOVE        ((1ull << 31) + (1ull << 16)) /* min unmapped above */
#define KV_WINDOW_STRIDE      (1ull << 33)  /* recommended spacing of windows */
#define KV_SLOT_TABLE_OFF     0x0u          /* runtime slot table (read-only) */
#define KV_SLOT_TABLE_SIZE    0x10000u      /* 64 KiB = 8192 slots */
#define KV_CODE_OFF           0x10000u      /* code section is mapped here */
#define KV_CODE_MAX           0x3fff0000u   /* code ends below 1 GiB */
#define KV_SLOT_RETURN        0u            /* return from a runtime-initiated call */
#define KV_SLOT_TRAP          1u            /* explicit trap, code in edi; no return */
#define KV_SLOT_FIRST_IMPORT  16u           /* import i lives in slot 16 + i */
#define KV_MAX_ACCESS         16u           /* widest memory access allowed */
/* Per-task control block addressed by r14 (must match runtime/sched/dcb.h). */
#define KV_TCB_FUEL           0             /* i64, `sub qword [r14+0], imm8` */
#define KV_TCB_FUEL_YIELD     8             /* code ptr, `call qword [r14+8]` */
#define KV_TCB_TP             32            /* u64 thread pointer, `mov r64, [r14+32]` */

/* ---- Registers --------------------------------------------------------- */
/* GPR numbers follow the hardware encoding. */
enum {
    KV_RAX, KV_RCX, KV_RDX, KV_RBX, KV_RSP, KV_RBP, KV_RSI, KV_RDI,
    KV_R8, KV_R9, KV_R10, KV_R11, KV_R12, KV_R13, KV_R14, KV_R15,
    KV_REG_RIP  = 16,   /* only as a memory base (RIP-relative) */
    KV_REG_NONE = 0xff, /* absent base / index */
};

/* ---- Decoder output ---------------------------------------------------- */
typedef enum {
    KV_DEC_OK = 0,
    KV_DEC_TRUNCATED,    /* the instruction needs more than `avail` bytes */
    KV_DEC_UNSUPPORTED,  /* not in the allowlist (or invalid, or > 15 bytes) */
} kv_dec_status;

/* Coarse instruction identity. Exact identity is (map, opcode, mandatory
 * prefix, modrm.reg for groups), see kv_insn; the mnemonic is for humans. */
typedef enum {
    KV_OP_INVALID = 0,
    KV_OP_OTHER,     /* integer instruction without special meaning to the verifier */
    KV_OP_SSE,       /* SSE..SSE4.2 instruction (xmm registers) */
    KV_OP_NOP,       /* nop, multi-byte nop, pause, endbr64 */
    KV_OP_TRAP,      /* ud2, int3 */
    KV_OP_FENCE,     /* lfence, mfence, sfence */
    KV_OP_MOV,
    KV_OP_LEA,
    KV_OP_ADD,
    KV_OP_SUB,
    KV_OP_AND,
    KV_OP_OR,
    KV_OP_XOR,
    KV_OP_CMP,
    KV_OP_TEST,
    KV_OP_XCHG,
    KV_OP_PUSH,
    KV_OP_POP,
    KV_OP_JMP,       /* direct (rel) or indirect (KV_A_INDIRECT) */
    KV_OP_JCC,       /* cond in kv_insn.cond */
    KV_OP_CALL,      /* direct (rel) or indirect (KV_A_INDIRECT) */
    KV_OP_RET,
} kv_op;

typedef enum {
    KV_OPK_NONE = 0,
    KV_OPK_REG,      /* reg + rclass */
    KV_OPK_MEM,      /* see kv_insn.mem */
    KV_OPK_IMM,      /* see kv_insn.imm */
    KV_OPK_REL,      /* see kv_insn.rel / target */
} kv_opkind;

typedef enum { KV_RC_GPR = 0, KV_RC_GPR8H, KV_RC_XMM } kv_rclass; /* GPR8H = ah,ch,dh,bh */

#define KV_ACC_R 1u
#define KV_ACC_W 2u

typedef struct kv_operand {
    uint8_t kind;    /* kv_opkind */
    uint8_t size;    /* bytes accessed (registers: width used; imm: encoded width) */
    uint8_t access;  /* KV_ACC_R | KV_ACC_W */
    uint8_t reg;     /* REG: register number (GPR8H: 0..3 = ah..bh) */
    uint8_t rclass;  /* REG: kv_rclass */
} kv_operand;

typedef struct kv_mem {
    uint8_t base;    /* GPR number, KV_REG_RIP or KV_REG_NONE */
    uint8_t index;   /* GPR number or KV_REG_NONE */
    uint8_t scale;   /* 1, 2, 4, 8 */
    uint8_t size;    /* bytes accessed, 0 if no access (lea/nop) */
    int32_t disp;    /* sign-extended displacement */
} kv_mem;

/* Legacy prefixes seen (kv_insn.prefixes). */
#define KV_PFX_LOCK   0x01u
#define KV_PFX_REP    0x02u  /* F3 (mandatory prefix or pause/endbr64) */
#define KV_PFX_REPNE  0x04u  /* F2 */
#define KV_PFX_OPSIZE 0x08u  /* 66 */
#define KV_PFX_ADDR32 0x10u  /* 67 */
#define KV_PFX_REX    0x20u  /* any REX byte present (see kv_insn.rex) */

enum { KV_SEG_NONE = 0, KV_SEG_ES, KV_SEG_CS, KV_SEG_SS, KV_SEG_DS, KV_SEG_FS, KV_SEG_GS };

/* Attributes (kv_insn.attr). */
#define KV_A_MEM         0x0001u /* has an explicit memory operand (kv_insn.mem) */
#define KV_A_MEM_NOACC   0x0002u /* ... which is not accessed (lea, nop) */
#define KV_A_STACK       0x0004u /* implicit stack access via rsp (push/pop/call/ret) */
#define KV_A_INDIRECT    0x0008u /* indirect branch (register or memory target) */
#define KV_A_REL         0x0010u /* direct branch: kv_insn.rel/target valid */
#define KV_A_ZEXT32      0x0020u /* writes a 32-bit GPR in full: upper 32 bits zeroed;
                                    the register is kv_insn.ops[0].reg */
#define KV_A_FLAGS_R     0x0040u /* reads arithmetic flags */
#define KV_A_FLAGS_W     0x0080u /* writes arithmetic flags */
#define KV_A_IMM         0x0100u /* kv_insn.imm valid */
#define KV_A_COND        0x0200u /* jcc/setcc/cmovcc: kv_insn.cond valid */

typedef struct kv_insn {
    uint8_t  len;        /* total length in bytes, 1..15 */
    uint8_t  op;         /* kv_op */
    uint8_t  map;        /* 0 = one-byte, 1 = 0F, 2 = 0F38, 3 = 0F3A */
    uint8_t  opcode;     /* last opcode byte */
    uint8_t  modrm;      /* valid if has_modrm */
    bool     has_modrm;
    uint8_t  prefixes;   /* KV_PFX_* */
    uint8_t  rex;        /* REX byte or 0 */
    uint8_t  seg;        /* KV_SEG_* */
    uint8_t  opsize;     /* operand size of the integer operation: 1,2,4,8 (0: n/a) */
    uint8_t  cond;       /* condition code 0..15 for jcc/setcc/cmovcc */
    uint8_t  nops;       /* number of explicit operands */
    kv_operand ops[4];
    kv_mem   mem;        /* valid if attr & KV_A_MEM */
    int64_t  imm;        /* valid if attr & KV_A_IMM (sign-extended) */
    int64_t  rel;        /* valid if attr & KV_A_REL */
    uint64_t target;     /* addr + len + rel (wrapping), valid if KV_A_REL */
    uint16_t gpr_read;   /* bit n = GPR n read (explicit + implicit, incl. address regs) */
    uint16_t gpr_write;  /* bit n = GPR n written, in whole or in part */
    uint16_t xmm_read;
    uint16_t xmm_write;
    uint32_t attr;       /* KV_A_* */
    const char *mn;      /* mnemonic table string; use kv_mnemonic() */
} kv_insn;

/* Decode one instruction from buf[0..avail). `addr` is the address (or image
 * offset) of buf[0]; it is only used to compute branch targets. On KV_DEC_OK
 * *out is fully initialised and 1 <= out->len <= min(15, avail). On error
 * *out is zeroed except out->len = 0. Reads at most min(avail, 15) bytes. */
kv_dec_status kv_decode(const uint8_t *buf, size_t avail, uint64_t addr, kv_insn *out);

/* ---- verifier (KST-16) --------------------------------------------------- */
/* Bumped whenever a rule changes what is accepted; the verify-once cache
 * (ADR-0011) keys records on it so that a changed verifier re-verifies. */
#define KV_VERIFIER_VERSION 1u

/* Rule ids: stable, reported to the loader and used by the tests. */
typedef enum {
    KV_OK = 0,
    KV_R_DECODE,         /* instruction not in the allowlist / undecodable */
    KV_R_BUNDLE_CROSS,   /* instruction crosses a 32-byte bundle boundary */
    KV_R_BUNDLE0,        /* bundle 0 is not the RETURN landing pad */
    KV_R_MEM_FORM,       /* accessed memory operand is not M1..M4, F, Y or T */
    KV_R_PREFIX,         /* segment or address-size prefix on an access */
    KV_R_M2_ZEXT,        /* [r15+rX] index not written by the preceding ZEXT32 */
    KV_R_RSP_WRITE,      /* rsp written outside push/pop/call and P-SP */
    KV_R_PSP,           /* P-SP: 32-bit esp write not rebased by add rsp, r15 */
    KV_R_REG_WRITE,      /* r14 or r15 written */
    KV_R_RET,           /* ret */
    KV_R_INDIRECT,       /* indirect branch outside P-IB, a slot or yield call */
    KV_R_PIB,           /* malformed indirect branch pattern P-IB */
    KV_R_FUEL,          /* sub [r14],k not followed by js in the bundle */
    KV_R_YIELD_FORM,    /* call [r14+8] malformed or not ending a bundle */
    KV_R_SLOT_CALL,     /* call [r15+d] malformed or not ending a bundle */
    KV_R_THREAD_PTR,     /* [r14+32] read with another form than mov r64, qword */
    KV_R_BRANCH_TARGET,  /* direct branch leaves the code or hits no start */
    KV_R_BACKWARD,       /* backward branch not to a fuel check or yield */
    KV_R_JS_TARGET,      /* js of a fuel check does not target a yield call */
    KV_R_CODE_SIZE,      /* code empty, not a bundle multiple or too large */
    KV_R_EXPORT,        /* export not bundle-aligned or outside the code */
    KV_R_NOMEM,         /* out of memory */
    KV_R_CONTAINER,     /* the .kxe container was rejected: index = kv_kxe_err,
                           offset = the parser's file offset (verifier/cache.h) */
} kv_rule;

typedef struct kv_result {
    kv_rule rule;      /* KV_OK when the code is accepted */
    uint32_t offset;   /* code offset of the offending instruction, byte, or export */
    uint32_t index;    /* KV_R_EXPORT: index of the export */
} kv_result;

/* Verify a code section (isolation-abi.md sections 3.2, 4-8). `code` is the
 * section at window offset KV_CODE_OFF; offsets in results are relative to
 * it. `exports` are export offsets relative to the code (may be NULL).
 * Never reads outside code[0..size). Fails closed. */
kv_result kv_verify_code(const uint8_t *code, size_t size, const uint32_t *exports, size_t nexports);
/* Verify a chunk of dynamic code (isolation-abi.md §12) that will be placed at
 * code offset `at` (bundle-aligned, not 0). Inside the chunk the rules of
 * kv_verify_code apply. A direct branch out of the chunk must target a bundle
 * start for which outside(ctx, target) returns that bundle's 32 bytes (the
 * caller answers only for verified code: the static code or chunks installed
 * before); a backward one (or a fuel check's js) must find a fuel check or a
 * yield call there. Offsets in results are code offsets. */
typedef const uint8_t *(*kv_outside_fn)(void *ctx, uint32_t code_off);
kv_result kv_verify_chunk(const uint8_t *chunk, size_t size, uint32_t at, kv_outside_fn outside, void *ctx);
/* Short name of a rule ("KV_R_PIB"); "?" never. */
const char *kv_rule_name(kv_rule r);
/* One-line explanation of a rule (what the code must look like). */
const char *kv_rule_text(kv_rule r);

/* Intel-syntax mnemonic of a decoded instruction (as printed by objdump -M
 * intel), e.g. "add", "movzx", "cdqe", "pextrq". Never NULL. */
const char *kv_mnemonic(const kv_insn *in, char *buf, size_t bufsize);

#endif
