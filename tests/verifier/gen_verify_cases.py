#!/bin/env python3
"""Generate tests/verifier/verify_cases.inc for the verifier (KST-16, KST-17).

Every case is a small "isolated program" written as a list of 32-byte bundles
(Intel syntax, assembled by GNU as). The script assembles each program,
checks that no instruction crosses a bundle boundary (the generator itself
lays out one bundle after another with `.p2align 5`), extracts the bytes with
objcopy and resolves `@tag` labels to code offsets with nm. A case expects
either KV_OK or (rule, tag): the verifier must reject the image with exactly
that rule at exactly the offset of the tagged instruction.

  PASSING images cover every allowed pattern of isolation-abi.md section 4-8.
  ATTACK variants: at least two per verifier rule; each is a valid image with
  one instruction (or byte) changed so that exactly one rule is violated.
    ("replace", tag, new_instruction) replaces the tagged instruction,
     ("drop", tag) removes it, ("patch", offset_in_tagged_insn, byte) patches
     a byte of the tagged instruction, ("bytes", tag) treats the tagged line
     as raw bytes (db)).

Usage: python3 tests/verifier/gen_verify_cases.py   (writes verify_cases.inc)
Deterministic; committed. Requires binutils (as, objcopy, nm)."""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "verify_cases.inc")

# ------------------------------------------------------------------ bundles
# Reusable bundles (lists of instruction strings, Intel syntax). "@tag" after
# an instruction tags it: the generator emits a label L_<tag> and records its
# offset, so tests name the instruction that must be rejected. Branch targets
# are written as L_<tag> or as explicit labels of the same program.
B = {}

def bnd(name, *lines):
    B[name] = [x for l in lines for x in (l if isinstance(l, list) else [l])]

BUNDLE0 = ["call qword ptr [r15]", "db 29 x 0xcc"]  # RETURN landing pad
N = "nop"  # 1-byte filler

def fill(n):  # n bytes of nop filler
    return [f"db {n} x 0x90"] if n else []

bnd("entry",
    "sub qword ptr [r14], 1 @fc1", "js L_yield",
    "mov r11d, eax @prod", "mov rdx, qword ptr [r15 + r11*1 + 8] @m2",
    "mov qword ptr [rsp + 8], rbp @m3s",
    "mov rax, qword ptr [r14 + 32] @tp")
bnd("entry2",
    "mov byte ptr [r15 + 0x7fff0000], 5 @m1b",
    "mov dword ptr [r15 - 0x80000000], 0x12345678 @m1d",
    "movzx eax, byte ptr [rsp - 8]",
    "mov qword ptr [rsp - 8], rax")
bnd("forms_a",  # M4, rip-relative SSE, lea with any addressing
    "movsxd rax, dword ptr [rip + 0x100] @m4",
    "movaps xmm2, xmmword ptr [rip - 0x80]",
    "lea r9, [rax + rbx*4 - 0x10] @lea",
    "lea r10d, [rcx + rdx*8 + 0x12345678]")
bnd("forms_b",  # lock atomics, push/pop
    "lock add qword ptr [r15 + 0x1000], 1 @lock",
    "lock cmpxchg16b [r15 + 0x2000]",
    "push rbp @push", "pop rbp", "push 0x7fffffff", "pop rcx")
bnd("forms_c",
    "push qword ptr [r15 + 8]", "pop r12", "xchg qword ptr [rsp], rax",
    "pause", "endbr64", "lfence", "mfence", "sfence")
# M2 with each kind of ZEXT32 producer (isolation-abi 4.1)
bnd("m2a",
    "mov eax, 1", "mov ecx, dword ptr [r15 + rax*1] @m2mov",
    "movzx edx, byte ptr [rsp]", "mov esi, dword ptr [r15 + rdx*1 + 4]",
    "mov r8d, dword ptr [rsp]", "mov edi, dword ptr [r15 + r8*1]")
bnd("m2b",
    "lea r9d, [rbp + 8]", "mov r10d, dword ptr [r15 + r9*1 + 0x1000]",
    "add r11d, 5", "mov ebx, dword ptr [r15 + r11*1]",
    "or ebp, 7", "mov r12d, dword ptr [r15 + rbp*1]")
bnd("m2c",
    "and esi, 3", "mov eax, dword ptr [r15 + rsi*1]",
    "sub edi, 9", "mov edx, dword ptr [r15 + rdi*1]",
    "xor r8d, r8d", "mov ecx, dword ptr [r15 + r8*1]",
    "inc r9d", "mov eax, dword ptr [r15 + r9*1]")
bnd("m2d",
    "imul r10d, r10d, 3", "mov eax, dword ptr [r15 + r10*1]",
    "not r11d", "mov ecx, dword ptr [r15 + r11*1]",
    "neg ebx", "mov eax, dword ptr [r15 + rbx*1]",
    "popcnt ebp, ebp", "mov eax, dword ptr [r15 + rbp*1]")
bnd("m2e",
    "lzcnt r12d, eax", "mov edx, dword ptr [r15 + r12*1]",
    "tzcnt r13d, eax", "mov esi, dword ptr [r15 + r13*1]",
    "bswap ecx", "mov ecx, dword ptr [r15 + rcx*1]",
    "mov dword ptr [r15 + rcx*1], 5")
bnd("m2f",
    "mov ecx, 1", "test qword ptr [r15 + rcx*1], 1",
    "mov ecx, 1", "cmpxchg qword ptr [r15 + rcx*1], rdx")
bnd("m2g",
    "mov ecx, 1", "bts qword ptr [r15 + rcx*1], 64",
    "mov ecx, 1", "xchg qword [r15 + rcx*1], rax",
    "mov ecx, 1", "lock inc qword ptr [r15 + rcx*1]")

bnd("bt1",  # pattern BT (isolation-abi 4.2): register bit offset masked in the bundle
    "and eax, 31 @btand", "mov r11d, ebx", "lock bts dword ptr [r15 + r11*1], eax @btm",
    "and rcx, 63", "mov r11d, ebx", "bt qword ptr [r15 + r11*1 + 8], rcx")

bnd("psp1",  # P-SP with mov / sub / lea / and
    "mov esp, ebp @psp1", "add rsp, r15 @psp1b",
    "sub esp, 0x40 @psp2", "add rsp, r15 @psp2b",
    "lea esp, [rax + 0x30] @psp3", "add rsp, r15 @psp3b",
    "and esp, 0xfffff000 @psp4", "add rsp, r15 @psp4b",
    "pop rbp @pop", "push rsp")

bnd("pib_r11",  # indirect jump pattern on r11
    "sub qword ptr [r14], 1 @pib1", "js L_yield @pibjs",
    "and r11d, -32 @piband", "add r11, r15 @pibadd", "jmp r11 @pibjmp")
bnd("pib_call_rcx",  # indirect call pattern on rcx
    "pop rcx @pibpop", "sub qword ptr [r14], 2 @pib2", "js L_yield @pibjs2",
    "and ecx, -32", "add rcx, r15", "call rcx @pibcall")
bnd("pib_ret_rax",  # return = pop + P-IB with jmp, R = rax, k = 127
    "pop rax", "sub qword ptr [r14], 127 @pib3", "js L_yield @pibjs3",
    "and eax, -32", "add rax, r15", "jmp rax @pibretr")
bnd("pib_ret_r13",  # return on a callee-saved register
    "pop r13", "sub qword ptr [r14], 3", "js L_yield",
    "and r13d, -32", "add r13, r15", "jmp r13")
bnd("pib_jmp_r9",
    "sub qword ptr [r14], 1", "js L_yield",
    "and r9d, -32", "add r9, r15", "jmp r9")
bnd("pib_jmp_rdx",
    "pop rdx", "sub qword ptr [r14], 7", "js L_yield",
    "and edx, -32", "add rdx, r15", "jmp rdx")
bnd("pib_jmp_rbx",
    "pop rbx", "sub qword ptr [r14], 7", "js L_yield",
    "and ebx, -32", "add rbx, r15", "jmp rbx")
bnd("pib_jmp_rsi",
    "pop rsi", "sub qword ptr [r14], 7", "js L_yield",
    "and esi, -32", "add rsi, r15", "jmp rsi")
bnd("pib_jmp_rdi",
    "pop rdi", "sub qword ptr [r14], 7", "js L_yield",
    "and edi, -32", "add rdi, r15", "jmp rdi")
bnd("pib_jmp_rbp",
    "pop rbp", "sub qword ptr [r14], 7", "js L_yield",
    "and ebp, -32", "add rbp, r15", "jmp rbp")
bnd("pib_jmp_r8",
    "pop r8", "sub qword ptr [r14], 7", "js L_yield",
    "and r8d, -32", "add r8, r15", "jmp r8")
bnd("pib_jmp_r10",
    "pop r10", "sub qword ptr [r14], 7", "js L_yield",
    "and r10d, -32", "add r10, r15", "jmp r10")
bnd("pib_jmp_r12",
    "pop r12", "sub qword ptr [r14], 7", "js L_yield",
    "and r12d, -32", "add r12, r15", "jmp r12")
bnd("loop",  # loop header FC, backward edge to it, forward branch to a later FC
    "sub qword ptr [r14], 4 @loopfc", "js L_yield @loopjs",
    "add eax, 1", "cmp eax, 10", "jl L_loopfc @backjl", "jge L_fc2 @fwdjge",
    "jmp L_fc2 @jmpfwd32", "jae L_loopfc")
bnd("yield",  # the yield call ends the bundle; the next bundle continues with P-IB
    fill(28), ["call qword ptr [r14 + 8] @yield"])
bnd("after_yield",  # continuation after a yield: P-IB on r11 (shared stub for one register)
    "sub qword ptr [r14], 1", "js L_yield", "and r11d, -32", "add r11, r15", "jmp r11 @pibcont")
bnd("loop2", "sub qword ptr [r14], 1 @fc2", "js L_yield", "inc eax", "jmp L_fc2 @back2",
    "call L_far @callrel")
bnd("slotrel8", fill(25) + ["call qword ptr [r15 + 0x80] @slot1"])
bnd("slotrel32", fill(25) + ["call qword ptr [r15 + 0xfff8] @slot2"])
bnd("slot_trap", fill(28) + ["call qword ptr [r15 + 8] @slot3"])
bnd("slot_return", fill(29) + ["call qword ptr [r15] @slot0"])
bnd("calls", "call L_far @callfwd", "jmp L_next @jmpr32", "L_far: nop", "L_next: cmp eax, 0",
    "je L_next3 @jccfwd", "L_next3: nop")
bnd("traps", "int3", "ud2 @ud2", "pause", "endbr64")
bnd("sse_a", "mov eax, 1", "movaps xmm0, xmmword ptr [r15 + rax] @ssem2", "addps xmm1, xmm2",
     "movss dword ptr [rsp], xmm3", "pshufb xmm4, xmm5", "crc32 eax, dword ptr [r15 + 8]")
bnd("sse_b", "pmulld xmm1, xmm2", "roundss xmm0, xmm1, 2", "pextrd eax, xmm2, 1", "pclmulqdq xmm1, xmm2, 0")
bnd("div", "cqo @cqo", "idiv dword ptr [r15 + 16]", "imul rax, rbx, 100",
     "cdqe", "div ecx", "mov eax, 2", "mul dword ptr [r15 + 8]")
bnd("imm64", "mov rax, 0x1122334455667788 @imm64", "mov r8d, -1", "movabs r9, 1")
bnd("misc", "mov r15d, 1", "xchg r15, rax", "rdrand eax", "1: nop")
bnd("cross", fill(23) + ["mov rax, 0x1122334455667788 @cross"])
bnd("nops", ["nop", "db 0x0f,0x1f,0x80,0x00,0x01,0x00,0x00 @nopw", "db 8 x 0x90", "db 0x2e,0x66,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00 @nopcs"])

# valid full program: bundles in order; labels resolve across bundles
VALID = [BUNDLE0, B["entry"], B["entry2"], B["forms_a"], B["forms_b"], B["forms_c"], B["m2a"],
         B["m2b"], B["m2c"], B["m2d"], B["m2e"], B["m2f"], B["m2g"], B["bt1"], B["psp1"],
         B["pib_r11"], B["pib_call_rcx"], B["pib_ret_rax"], B["pib_ret_r13"], B["pib_jmp_r9"],
         B["pib_jmp_rdx"], B["pib_jmp_rbx"], B["pib_jmp_rsi"], B["pib_jmp_rdi"], B["pib_jmp_rbp"],
         B["pib_jmp_r8"], B["pib_jmp_r10"], B["pib_jmp_r12"], B["loop"], B["yield"], B["after_yield"],
         B["loop2"], B["slotrel8"], B["slotrel32"], B["slot_trap"], B["slot_return"], B["calls"],
         B["traps"], B["sse_a"], B["sse_b"], B["div"], B["imm64"]]

# ------------------------------------------------------------------ cases
def C(name, bundles, expect=("KV_OK", None)):
    return dict(name=name, bundles=bundles, expect=expect)

def R(b, tag, new):  # copy of bundle b with the tagged instruction replaced
    c = list(b)
    for i, s in enumerate(c):
        if s.endswith("@" + tag):
            c[i] = new + " @" + tag
            return c
    raise KeyError(tag)

def D(b, tag):  # copy without the tagged instruction
    return [x for x in b if not x.endswith("@" + tag)]

def P(*tags):  # the tagged instructions of the reusable bundles, alone in one bundle
    out = []
    for name, bb in B.items():
        for s in bb:
            if any(s.endswith("@" + t) for t in tags):
                out.append(s)
    assert len(out) == len(tags), (tags, out)
    return out

def X(line, *more):  # an attack bundle: the offending line first, then context
    return [line] + list(more)

CASES = [
    C("ok_full_program", VALID),
    C("ok_minimal", [BUNDLE0, B["pib_r11"], B["yield"]]),
    C("ok_bundle0_only", [BUNDLE0]),
    C("ok_nops", [BUNDLE0, B["nops"]]),
    C("ok_js_to_yield_backward", [BUNDLE0, B["yield"], ["jmp L_yield @x1", "nop"]]),
    # ---- forward branch to any instruction start that is not interior ----
] + [C(f"ok_jmp_fwd_{t}", [BUNDLE0, X(f"jmp L_{t} @x1")] + VALID[1:])
     for t in ["fc1", "tp", "m1b", "m4", "lock", "push", "loopfc", "psp1", "pib1", "pibpop", "yield", "fc2",
              "slot1", "slot3", "callfwd", "ud2", "jccfwd", "cqo", "imm64", "nopw", "back2"]] + [
    # ---- decode / bundle ----
    C("bad_decode_syscall", [BUNDLE0, X("syscall @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_ret", [BUNDLE0, X("ret @x1")], ("KV_R_RET", "x1")),
    C("bad_decode_retf", [BUNDLE0, X("retf @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_avx", [BUNDLE0, X("vmovdqu ymm0, ymmword ptr [r15] @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_x87", [BUNDLE0, X("fld qword ptr [r15 + 8] @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_mmx", [BUNDLE0, X("movq mm0, qword ptr [r15 + 8] @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_string", [BUNDLE0, X("movsb @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_rep", [BUNDLE0, X("rep movsb @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_pushfq", [BUNDLE0, X("pushfq @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_int", [BUNDLE0, X("int 0x80 @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_hlt", [BUNDLE0, X("hlt @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_rdtsc", [BUNDLE0, X("rdtsc @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_cpuid", [BUNDLE0, X("cpuid @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_std", [BUNDLE0, X("std @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_stmxcsr", [BUNDLE0, X("stmxcsr dword ptr [rsp] @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_lfgs", [BUNDLE0, X("rdgsbase rax @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_leave", [BUNDLE0, X("leave @x1")], ("KV_R_DECODE", "x1")),
    C("bad_decode_vex", [BUNDLE0, X("vmovaps ymm0, ymmword ptr [r15 + 8] @x1")], ("KV_R_DECODE", "x1")),
    C("bad_cross", [BUNDLE0, B["cross"]], ("KV_R_BUNDLE_CROSS", "cross")),
    C("bad_bundle0_not_call", [["nop"] + ["db 31 x 0xcc"]], ("KV_R_BUNDLE0", 0)),
    C("bad_cross_push", [BUNDLE0, fill(30) + ["push 0x11223344 @x1"]], ("KV_R_BUNDLE_CROSS", "x1")),
    C("bad_ret_after_call", [BUNDLE0, X("call L_x2 @x1", "nop", "ret @x2", "nop")], ("KV_R_RET", "x2")),
    C("bad_yield_index", [BUNDLE0, fill(26) + ["call qword ptr [r14 + rax*1 + 8] @x1"]], ("KV_R_YIELD_FORM", "x1")),
    C("bad_yield_addr32", [BUNDLE0, fill(27) + ["db 0x67,0x41,0xff,0x56,0x08 @x1"]], ("KV_R_PREFIX", "x1")),
    C("bad_fuel_addr32", [BUNDLE0, X("db 0x67,0x49,0x83,0x2e,0x01 @x1", "db 0x78,0x02", "nop")],
      ("KV_R_PREFIX", "x1")),
    C("bad_tp_segment", [BUNDLE0, X("db 0x64,0x49,0x8b,0x46,0x20 @x1")], ("KV_R_PREFIX", "x1")),
    C("bad_decode_ret_imm", [BUNDLE0, X("ret 0x10 @x1")], ("KV_R_DECODE", "x1")),
    C("bad_bundle0_pad", [["call qword ptr [r15]", "nop"] + ["db 28 x 0xcc"]], ("KV_R_BUNDLE0", 3)),
    # ---- memory forms ----
    C("bad_mem_abs", [BUNDLE0, X("mov rax, qword ptr [0x10] @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_other_base", [BUNDLE0, X("mov rax, qword ptr [rbx] @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_scale", [BUNDLE0, X("mov eax, dword ptr [r15 + rax*2] @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_r14_read", [BUNDLE0, X("mov rax, qword ptr [r14] @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_r14_disp16", [BUNDLE0, X("mov rax, qword ptr [r14 + 16] @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_r14_store", [BUNDLE0, X("mov qword ptr [r14 + 8], rax @x1")], ("KV_R_MEM_FORM", "x1")),
    C("bad_mem_r15_r14_index", [BUNDLE0, X("mov rax, qword ptr [r15 + r14*1] @x1")], ("KV_R_M2_ZEXT", "x1")),
    C("bad_mem_r15_rsp_index", [BUNDLE0, X("mov rax, qword ptr [r15 + rbx*1] @x1")], ("KV_R_M2_ZEXT", "x1")),
    C("bad_prefix_fs", [BUNDLE0, X("mov al, byte ptr fs:[r15 + 8] @x1")], ("KV_R_PREFIX", "x1")),
    C("bad_prefix_addr32", [BUNDLE0, X("db 0x67,0x8b,0x44,0x24,0x08 @x2")], ("KV_R_PREFIX", "x2")),
    C("bad_m2_no_producer", [BUNDLE0, R(B["entry"], "prod", "nop")],
      ("KV_R_M2_ZEXT", "m2")),
    C("bad_m2_wrong_register", [BUNDLE0, R(B["entry"], "prod", "mov r12d, eax")],
      ("KV_R_M2_ZEXT", "m2")),
    C("bad_m2_64bit_producer", [BUNDLE0, R(B["entry"], "prod", "mov r11, rax")],
      ("KV_R_M2_ZEXT", "m2")),
    C("bad_m2_first_in_bundle", [BUNDLE0, X("mov rdx, qword ptr [r15 + r11*1 + 8] @x1")],
      ("KV_R_M2_ZEXT", "x1")),
    C("bad_bt_unmasked", [BUNDLE0, R(B["bt1"], "btand", "add eax, 31")], ("KV_R_MEM_FORM", "btm")),
    C("bad_bt_mask_too_wide", [BUNDLE0, R(B["bt1"], "btand", "and eax, 63")], ("KV_R_MEM_FORM", "btm")),
    C("bad_bt_mask_negative", [BUNDLE0, R(B["bt1"], "btand", "and eax, -1")], ("KV_R_MEM_FORM", "btm")),
    C("bad_bt_mask_narrower", [BUNDLE0, R(B["bt1"], "btand", "and ax, 15")], ("KV_R_MEM_FORM", "btm")),
    C("bad_bt_mask_other_reg", [BUNDLE0, R(B["bt1"], "btand", "and edx, 31")], ("KV_R_MEM_FORM", "btm")),
    C("bad_bt_index_is_offset", [BUNDLE0, X("and eax, 31", "mov eax, eax", "bts dword ptr [r15 + rax*1], eax @x1")],
      ("KV_R_MEM_FORM", "x1")),
    C("bad_bt_not_m2", [BUNDLE0, X("and eax, 31", "nop", "bt dword ptr [rsp + 8], eax @x1")], ("KV_R_MEM_FORM", "x1")),
    # ---- rsp / registers ----
    C("bad_rsp_mov", [BUNDLE0, X("mov rsp, rax @x1")], ("KV_R_RSP_WRITE", "x1")),
    C("bad_rsp_add_imm", [BUNDLE0, X("add rsp, 16 @x1")], ("KV_R_RSP_WRITE", "x1")),
    C("bad_rsp_pop_rsp", [BUNDLE0, X("pop rsp @x1")], ("KV_R_RSP_WRITE", "x1")),
    C("bad_rsp_xchg", [BUNDLE0, X("xchg rsp, rax @x1")], ("KV_R_RSP_WRITE", "x1")),
    C("bad_rsp_mov_esp", [BUNDLE0, X("mov esp, 5 @x1")], ("KV_R_PSP", "x1")),
    C("bad_psp_no_rebase", [BUNDLE0, D(B["psp1"], "psp1b")], ("KV_R_PSP", "psp1")),
    C("bad_psp_wrong_rebase", [BUNDLE0, R(B["psp1"], "psp1b", "add rsp, rax")], ("KV_R_PSP", "psp1")),
    C("bad_psp_add_alone", [BUNDLE0, D(B["psp1"], "psp1")], ("KV_R_RSP_WRITE", "psp1b")),
    C("bad_psp_bundle_end", [BUNDLE0, X("nop", "mov esp, ebp @x1")], ("KV_R_PSP", "x1")),
    C("bad_reg_r14", [BUNDLE0, X("mov r14, rax @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_r15d", [BUNDLE0, X("mov r15d, 1 @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_pop_r15", [BUNDLE0, X("pop r15 @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_xchg_r15", [BUNDLE0, X("xchg r15, rax @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_add_r15", [BUNDLE0, X("add r15, 8 @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_imul_r15", [BUNDLE0, X("imul r15, rax @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_bswap_r15", [BUNDLE0, X("bswap r15 @x1")], ("KV_R_REG_WRITE", "x1")),
    C("bad_reg_lea_r15", [BUNDLE0, X("lea r15, [rax + 8] @x1")], ("KV_R_REG_WRITE", "x1")),
    # ---- control flow ----
    C("bad_ind_jmp_reg", [BUNDLE0, X("jmp rax @x1")], ("KV_R_PIB", "x1")),
    C("bad_ind_call_reg_alone", [BUNDLE0, X("call rax @x1")], ("KV_R_PIB", "x1")),
    C("bad_ind_call_mem_other", [BUNDLE0, X("call qword ptr [rax] @x1")], ("KV_R_SLOT_CALL", "x1")),
    C("bad_ind_jmp_mem_slot", [BUNDLE0, X("jmp qword ptr [r15 + 0x80] @x1")], ("KV_R_INDIRECT", "x1")),
    C("bad_ind_jmp_mem_yield", [BUNDLE0, fill(28) + ["jmp qword ptr [r14 + 8] @x1"]], ("KV_R_INDIRECT", "x1")),
    C("bad_pib_no_fuel", [BUNDLE0, R(B["pib_r11"], "pib1", "nop")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_wrong_reg", [BUNDLE0, R(B["pib_r11"], "piband", "and r12d, -32")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_rsp", [BUNDLE0, R(B["pib_r11"], "pibjmp", "jmp rsp")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_missing_add", [BUNDLE0, D(B["pib_r11"], "pibadd")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_wrong_mask", [BUNDLE0, R(B["pib_r11"], "piband", "and r11d, -16")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_wrong_add", [BUNDLE0, R(B["pib_r11"], "pibadd", "add r11, rax")], ("KV_R_PIB", "pibjmp")),
    C("bad_pib_wrong_branch_reg", [BUNDLE0, R(B["pib_r11"], "pibjmp", "jmp r12")], ("KV_R_PIB", "pibjmp")),
    C("bad_fuel_no_js", [BUNDLE0, D(B["pib_r11"], "pibjs")], ("KV_R_FUEL", "pib1")),
    C("bad_fuel_wrong_jcc", [BUNDLE0, R(B["pib_r11"], "pibjs", "jns L_yield")], ("KV_R_FUEL", "pib1")),
    C("bad_fuel_k_zero", [BUNDLE0, R(B["pib_r11"], "pib1", "sub qword ptr [r14], 0")], ("KV_R_MEM_FORM", "pib1")),
    C("bad_fuel_k_128", [BUNDLE0, R(B["pib_r11"], "pib1", "sub qword ptr [r14], 128")], ("KV_R_MEM_FORM", "pib1")),
    C("bad_fuel_16bit", [BUNDLE0, R(B["pib_r11"], "pib1", "sub word ptr [r14], 1")], ("KV_R_MEM_FORM", "pib1")),
    C("bad_fuel_locked", [BUNDLE0, R(B["pib_r11"], "pib1", "lock sub qword ptr [r14], 1")], ("KV_R_MEM_FORM", "pib1")),
    C("bad_fuel_read", [BUNDLE0, R(B["pib_r11"], "pib1", "mov rax, qword ptr [r14]")], ("KV_R_MEM_FORM", "pib1")),
    C("bad_yield_not_end", [BUNDLE0, X("nop", "call qword ptr [r14 + 8] @x1")], ("KV_R_YIELD_FORM", "x1")),
    C("bad_yield_wrong_disp", [BUNDLE0, fill(28) + ["call qword ptr [r14 + 16] @x1"]], ("KV_R_MEM_FORM", "x1")),
    C("bad_yield_32bit", [BUNDLE0, fill(28) + ["call dword ptr [r14 + 8] @x1"]], ("KV_R_DECODE", "x1")),
    C("bad_slot_not_end", [BUNDLE0, X("nop", "call qword ptr [r15 + 0x80] @x1")], ("KV_R_SLOT_CALL", "x1")),
    C("bad_slot_unaligned", [BUNDLE0, fill(25) + ["call qword ptr [r15 + 0x84] @x1"]], ("KV_R_SLOT_CALL", "x1")),
    C("bad_slot_too_far", [BUNDLE0, fill(25) + ["call qword ptr [r15 + 0x10000] @x1"]], ("KV_R_SLOT_CALL", "x1")),
    C("bad_slot_jmp", [BUNDLE0, fill(28) + ["jmp qword ptr [r15 + 8] @x1"]], ("KV_R_INDIRECT", "x1")),
    C("bad_tp_32bit", [BUNDLE0, X("mov eax, dword ptr [r14 + 32] @x1")], ("KV_R_THREAD_PTR", "x1")),
    C("bad_tp_write", [BUNDLE0, X("mov qword ptr [r14 + 32], rax @x1")], ("KV_R_THREAD_PTR", "x1")),
    C("bad_tp_store_imm", [BUNDLE0, X("mov qword ptr [r14 + 32], 1 @x1")], ("KV_R_THREAD_PTR", "x1")),
    C("bad_tp_add", [BUNDLE0, X("add rax, qword ptr [r14 + 32] @x1")], ("KV_R_THREAD_PTR", "x1")),
    C("bad_branch_outside", [BUNDLE0, X("jmp L_end @x1")], ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_interior_js", [BUNDLE0, B["pib_r11"], B["yield"], ["jmp L_pibjs @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_interior_and", [BUNDLE0, B["pib_r11"], B["yield"], ["jmp L_piband @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_interior_m2", [BUNDLE0, B["entry"], B["yield"], ["jmp L_m2 @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_interior_psp", [BUNDLE0, B["psp1"], B["yield"], ["jmp L_psp1b @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_call_interior", [BUNDLE0, B["pib_r11"], B["yield"], ["call L_pibjmp @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_branch_mid_instruction", [BUNDLE0, B["yield"], ["jmp L_yield + 1 @x1", "nop"]],
      ("KV_R_BRANCH_TARGET", "x1")),
    C("bad_backward_plain", [BUNDLE0, X("nop @x1", "jmp L_x1 @x2")], ("KV_R_BACKWARD", "x2")),
    C("bad_backward_into_yield_bundle_nop", [BUNDLE0, B["yield"], ["nop @x1", "jmp L_x1 @x2"]],
      ("KV_R_BACKWARD", "x2")),
    C("bad_backward_call", [BUNDLE0, X("nop @x1", "call L_x1 @x2")], ("KV_R_BACKWARD", "x2")),
    C("bad_js_target_not_yield", [BUNDLE0, R(B["pib_r11"], "pibjs", "js L_noty"),
                                  B["yield"], ["nop @noty", "nop"]],
      ("KV_R_JS_TARGET", "pibjs")),
    C("bad_js_target_backward_nop", [BUNDLE0, R(B["pib_r11"], "pibjs", "js L_noty"), ["nop @noty", "nop"]],
      ("KV_R_JS_TARGET", "pibjs")),
]

# ------------------------------------------------------------------ assembler
def assemble(bundles, strict=True):
    """Return (bytes, labels). Bundles are laid out 32-byte aligned; the
    generator asserts that every bundle's instructions fit (as would otherwise
    insert padding that changes the layout)."""
    lines = [".text", ".intel_syntax noprefix", ".globl _start", "_start:"]
    labels = {}
    for bi, bundle in enumerate(bundles):
        lines.append(".p2align 5")
        lines.append(f"L__b{bi}:")
        for s in bundle:
            tag = None
            if "@" in s:
                s, tag = s.rsplit("@", 1)
                tag = tag.strip()
            if tag:
                lines.append(f"L_{tag}:")
                labels[tag] = None
            if s.strip().startswith("db "):
                spec = s.strip()[3:]
                if " x " in spec:
                    count, byte = spec.split(" x ")
                    lines.append(".byte " + ", ".join([byte.strip()] * int(count)))
                else:
                    lines.append(".byte " + spec)
            elif " /0 long nop" in s:
                continue  # documentation only
            else:
                lines.append(s.strip())
        lines.append(f"L__b{bi}_end:")
    lines.append(".p2align 5")
    lines.append("L_end:")
    src = "\n".join(lines) + "\n"
    with tempfile.TemporaryDirectory() as d:
        sp = os.path.join(d, "p.s"); op = os.path.join(d, "p.o"); bp = os.path.join(d, "p.bin")
        open(sp, "w").write(src)
        r = subprocess.run(["as", "--64", "-o", op, sp], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f"case {CASE_NAME}: {r.stderr}")
        subprocess.run(["objcopy", "-O", "binary", "--only-section=.text", op, bp], check=True)
        data = open(bp, "rb").read()
        syms = subprocess.run(["nm", "-n", op], capture_output=True, text=True, check=True).stdout
    end = None
    for line in syms.splitlines():
        parts = line.split()
        if len(parts) != 3 or parts[1] != "t":
            continue
        addr, _, name = parts
        if name == "L_end":
            end = int(addr, 16)
        elif name.startswith("L_"):
            labels[name[2:]] = int(addr, 16)
    assert end is not None and end % 32 == 0, "code must end on a bundle boundary"
    for bi in range(len(bundles)):
        if strict and labels[f"_b{bi}_end"] - labels[f"_b{bi}"] > 32:
            sizes = [labels[f"_b{i}_end"] - labels[f"_b{i}"] for i in range(len(bundles))]
            raise AssertionError(f"bundle {bi} overflows 32 bytes: {sizes}")
        assert labels[f"_b{bi}"] == 32 * bi, f"bundle {bi} not at offset {32 * bi}"
    return data[:end], {k: v for k, v in labels.items() if not k.startswith("_b")}

def esc(data):
    return ",".join(f"0x{b:02x}" for b in data)

def main():
    out = ["/* Generated by tests/verifier/gen_verify_cases.py; do not edit. */",
           "struct verify_case { const char *name; unsigned expect; unsigned off; unsigned len; const unsigned char *bytes; };",
           "/* { name, KV_rule or 0, expected offset, len, bytes } */",
           "static const struct verify_case verify_cases[] = {"]
    n_ok = n_bad = 0
    global CASE_NAME
    for c in CASES:
        CASE_NAME = c["name"]
        data, labels = assemble(c["bundles"], strict=(c["expect"][0] == "KV_OK"))
        rule, tag = c["expect"]
        off = 0 if tag is None else labels[tag] if isinstance(tag, str) else int(tag)
        e = "0" if rule == "KV_OK" else rule
        out.append(f'    {{ "{c["name"]}", {e}, {off}, {len(data)}, (const unsigned char[]){{ {esc(data)} }} }},')
        if rule == "KV_OK": n_ok += 1
        else: n_bad += 1
    out.append("};")
    out.append(f"#define VERIFY_CASES_OK {n_ok}")
    out.append(f"#define VERIFY_CASES_BAD {n_bad}")
    open(OUT, "w").write("\n".join(out) + "\n")
    print(f"wrote {OUT}: {n_ok} passing, {n_bad} attack variants", file=sys.stderr)

if __name__ == "__main__":
    main()
