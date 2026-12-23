#!/usr/bin/env python3
"""Generate tests/verifier/x86_cases.inc for the verifier's x86-64 decoder (KST-15).

GNU as and objdump serve as an independent oracle:

  1. POSITIVE cases: a few hundred instruction templates (Intel syntax),
     expanded over register sets and memory forms, are assembled with `as`.
     For each, objdump supplies the expected length, mnemonic, memory operand
     (base, index, scale, displacement) and branch target. The decoder must
     accept every one and agree on all fields.
  2. NEGATIVE cases: valid x86 that is outside the allowlist (syscall, x87,
     MMX, AVX, string ops, far branches, ...). The decoder must reject them.
  3. DIFFERENTIAL cases: pseudo-random byte strings (pure noise, prefix +
     opcode + noise, and one-byte mutations of positive cases) decoded by
     objdump. Whenever the decoder accepts one, length and mnemonic must match
     objdump. This checks the tables against encodings nobody wrote by hand.

Usage:  python3 tests/verifier/gen_x86_cases.py  [> writes x86_cases.inc]
The output is deterministic (fixed seed) and committed; re-run after editing
the decoder tables or this script. Requires binutils (as, objdump).
"""
import os
import random
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.environ.get("KV_GEN_OUT", os.path.join(HERE, "x86_cases.inc"))
N_RANDOM = int(os.environ.get("KV_GEN_RANDOM", "4000"))
SEED = int(os.environ.get("KV_GEN_SEED", "0x4B455354"), 0)  # "KEST"

# ---------------------------------------------------------------- templates
R8 = [("al", "cl"), ("r9b", "spl"), ("ah", "bh"), ("dil", "r15b")]
R16 = [("ax", "cx"), ("r10w", "si")]
R32 = [("eax", "ecx"), ("r9d", "r14d"), ("esp", "ebp"), ("r15d", "r12d")]
R64 = [("rax", "rcx"), ("r8", "r15"), ("rsp", "rbp"), ("r13", "r12")]
XMM = [("xmm0", "xmm1"), ("xmm9", "xmm15")]
MEMS = [
    "[rax]", "[r15+rbx*1+0x8]", "[r15+r11*1-0x80]", "[rsp+0x10]", "[rsp-0x8]",
    "[rbp]", "[r13]", "[r12]", "[rip+0x100]", "[rax+rcx*8+0x12345678]",
    "[r12*4+0x10]", "[0x10]", "[r15+0x7fffffff]", "[r14]", "[r14+0x8]",
    "[rsp+r12*2]", "[r15]", "[rbx+rax*2-0x1000]",
]
SIZES = {"m8": "BYTE PTR ", "m16": "WORD PTR ", "m32": "DWORD PTR ",
         "m64": "QWORD PTR ", "m128": "XMMWORD PTR ", "m": ""}

ALU = ["add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"]
SHIFTS = ["rol", "ror", "rcl", "rcr", "shl", "shr", "sar"]
CC = ["o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g"]

T = []  # templates; {r8a} {r8b} {r16a} ... {xa} {xb} {m8} {m16} ... {m}
for op in ALU:
    T += [f"{op} {{r8a}}, {{r8b}}", f"{op} {{m8}}, {{r8a}}", f"{op} {{r8a}}, {{m8}}",
          f"{op} {{r16a}}, {{r16b}}", f"{op} {{r32a}}, {{r32b}}", f"{op} {{r64a}}, {{r64b}}",
          f"{op} {{m32}}, {{r32a}}", f"{op} {{r64a}}, {{m64}}", f"{op} al, 0x12",
          f"{op} eax, 0x12345", f"{op} rax, -0x5", f"{op} ax, 0x1234",
          f"{op} {{r8a}}, 0x7f", f"{op} {{m8}}, 0x7f", f"{op} {{r32a}}, 0x12345678",
          f"{op} {{m64}}, 0x12345678", f"{op} {{r64a}}, -0x20", f"{op} {{m16}}, 0x12"]
    if op != "cmp":
        T += [f"lock {op} {{m32}}, {{r32a}}", f"lock {op} {{m64}}, 0x1"]
for op in SHIFTS:
    T += [f"{op} {{r8a}}, 1", f"{op} {{r32a}}, 1", f"{op} {{r64a}}, cl", f"{op} {{m8}}, cl",
          f"{op} {{r32a}}, 0x5", f"{op} {{m64}}, 0x3f", f"{op} {{r16a}}, 0x3"]
for cc in CC:
    T += [f"j{cc} .+0x10", f"j{cc} .+0x1000", f"j{cc} .-0x100",
          f"set{cc} {{r8a}}", f"set{cc} {{m8}}", f"cmov{cc} {{r32a}}, {{r32b}}",
          f"cmov{cc} {{r64a}}, {{m64}}", f"cmov{cc} {{r16a}}, {{r16b}}"]
T += [
    "push {r64a}", "pop {r64a}", "push {m64}", "pop {m64}", "push 0x12", "push 0x12345678",
    "push -0x1", "mov {r8a}, {r8b}", "mov {m8}, {r8a}", "mov {r8a}, {m8}", "mov {r16a}, {r16b}",
    "mov {r32a}, {r32b}", "mov {r64a}, {r64b}", "mov {m32}, {r32a}", "mov {r32a}, {m32}",
    "mov {m64}, {r64a}", "mov {r64a}, {m64}", "mov {m16}, {r16a}", "mov {r8a}, 0x12",
    "mov {r16a}, 0x1234", "mov {r32a}, 0x12345678", "movabs {r64a}, 0x123456789abcdef0",
    "mov {m8}, 0x12", "mov {m16}, 0x1234", "mov {m32}, 0x12345678", "mov {m64}, -0x2",
    "lea {r32a}, {m}", "lea {r64a}, {m}", "lea {r16a}, {m}",
    "movzx {r32a}, {r8a}", "movzx {r32a}, {m8}", "movzx {r64a}, {r16a}", "movzx {r32a}, {m16}",
    "movsx {r32a}, {r8a}", "movsx {r64a}, {m8}", "movsx {r64a}, {r16a}", "movsx {r32a}, {m16}",
    "movsxd {r64a}, {r32b}", "movsxd {r64a}, {m32}",
    "test {r8a}, {r8b}", "test {m32}, {r32a}", "test {r64a}, {r64b}", "test al, 0x1",
    "test eax, 0x100", "test {m8}, 0x1", "test {r32a}, 0x12345", "test {r64a}, 0x1",
    "xchg {r8a}, {r8b}", "xchg {m32}, {r32a}", "xchg {r64a}, {m64}", "lock xchg {m64}, {r64a}",
    "xchg ecx, eax", "xchg r8, rax", "xchg r9d, eax", "xchg rax, rdx",
    "not {r32a}", "not {m64}", "neg {r8a}", "neg {r64a}", "lock not {m32}", "lock neg {m16}",
    "mul {r32a}", "mul {m8}", "imul {r64a}", "div {m32}", "div {r8a}", "idiv {r64a}",
    "imul {r32a}, {r32b}", "imul {r64a}, {m64}", "imul {r32a}, {r32b}, 0x12345",
    "imul {r64a}, {m64}, 0x7", "imul {r16a}, {r16b}, 0x3",
    "inc {r8a}", "inc {r32a}", "dec {r64a}", "inc {m16}", "lock dec {m64}", "lock inc {m8}",
    "cbw", "cwde", "cdqe", "cwd", "cdq", "cqo", "cmc", "clc", "stc",
    "call .+0x100", "call .-0x20", "call {r64a}", "call {m64}",
    "jmp .+0x10", "jmp .+0x1000", "jmp .-0x2", "jmp {r64a}", "jmp {m64}",
    "ret", "int3", "ud2", "nop", "pause", "endbr64", "lfence", "mfence", "sfence",
    "nop {m32}", "nop {m16}", "xchg ax, ax",
    "prefetchnta {m8}", "prefetcht0 {m8}", "prefetcht1 {m8}", "prefetcht2 {m8}",
    "bt {r32a}, {r32b}", "bts {r64a}, {r64b}", "btr {r16a}, {r16b}", "btc {r32a}, {r32b}",
    "bt {m32}, ecx", "lock bts {m64}, rax", "btr {m16}, dx", "lock btc {m32}, esi",  # memory: pattern BT (verifier)
    "bt {m32}, 0x5", "bts {m64}, 0x3f", "lock btr {m32}, 0x1", "btc {r64a}, 0x2",
    "shld {r32a}, {r32b}, 0x3", "shld {m64}, {r64a}, cl", "shrd {r64a}, {r64b}, 0x3f",
    "shrd {m32}, {r32a}, cl",
    "cmpxchg {m32}, {r32a}", "lock cmpxchg {m64}, {r64a}", "cmpxchg {r8a}, {r8b}",
    "lock cmpxchg8b {m64}", "lock cmpxchg16b {m128}", "xadd {r32a}, {r32b}",
    "lock xadd {m64}, {r64a}", "lock xadd {m8}, {r8a}",
    "bsf {r32a}, {r32b}", "bsr {r64a}, {m64}", "tzcnt {r32a}, {m32}", "lzcnt {r64a}, {r64b}",
    "popcnt {r32a}, {r32b}", "popcnt {r64a}, {m64}", "bswap {r32a}", "bswap {r64a}",
    "movnti {m32}, {r32a}", "movnti {m64}, {r64a}",
    "crc32 {r32a}, {r8b}", "crc32 {r32a}, {m32}", "crc32 {r64a}, {r64b}", "crc32 {r64a}, {m8}",
]
# SSE: two-operand xmm, xmm/m128
SSE_XW = """movups movupd movaps movapd unpcklps unpcklpd unpckhps unpckhpd sqrtps sqrtpd
 rsqrtps rcpps andps andpd andnps andnpd orps orpd xorps xorpd addps addpd mulps mulpd
 subps subpd minps minpd divps divpd maxps maxpd cvtpd2ps cvtdq2ps cvtps2dq cvttps2dq
 punpcklbw punpcklwd punpckldq packsswb pcmpgtb pcmpgtw pcmpgtd packuswb punpckhbw
 punpckhwd punpckhdq packssdw punpcklqdq punpckhqdq movdqa movdqu pcmpeqb pcmpeqw pcmpeqd
 haddpd haddps hsubpd hsubps addsubpd addsubps psrlw psrld psrlq paddq pmullw psubusb
 psubusw pminub pand paddusb paddusw pmaxub pandn pavgb psraw psrad pavgw pmulhuw pmulhw
 cvttpd2dq cvtpd2dq psubsb psubsw pminsw por paddsb paddsw pmaxsw pxor psllw pslld psllq
 pmuludq pmaddwd psadbw psubb psubw psubd psubq paddb paddw paddd movsldup movshdup
 pshufb phaddw phaddd phaddsw pmaddubsw phsubw phsubd phsubsw psignb psignw psignd
 pmulhrsw ptest pabsb pabsw pabsd pmuldq pcmpeqq packusdw pcmpgtq pminsb pminsd pminuw
 pminud pmaxsb pmaxsd pmaxuw pmaxud pmulld phminposuw""".split()
for m in SSE_XW:
    T += [f"{m} {{xa}}, {{xb}}", f"{m} {{xa}}, {{m128}}"]
for m in ["movups", "movupd", "movaps", "movapd", "movdqa", "movdqu"]:
    T += [f"{m} {{m128}}, {{xa}}"]
SSE_SCALAR = {"ss": "m32", "sd": "m64"}
for base in ["add", "mul", "sub", "min", "div", "max", "sqrt"]:
    for s, mm in SSE_SCALAR.items():
        T += [f"{base}{s} {{xa}}, {{xb}}", f"{base}{s} {{xa}}, {{{mm}}}"]
T += [
    "rsqrtss {xa}, {m32}", "rcpss {xa}, {xb}", "movss {xa}, {xb}", "movss {xa}, {m32}",
    "movss {m32}, {xa}", "movsd {xa}, {xb}", "movsd {xa}, {m64}", "movsd {m64}, {xa}",
    "movlps {xa}, {m64}", "movlps {m64}, {xa}", "movhlps {xa}, {xb}", "movlpd {xa}, {m64}",
    "movlpd {m64}, {xa}", "movhps {xa}, {m64}", "movhps {m64}, {xa}", "movlhps {xa}, {xb}",
    "movhpd {xa}, {m64}", "movhpd {m64}, {xa}", "movddup {xa}, {xb}", "movddup {xa}, {m64}",
    "cvtsi2ss {xa}, {r32a}", "cvtsi2sd {xa}, {r64a}", "cvtsi2sd {xa}, {m32}",
    "cvttss2si {r32a}, {xa}", "cvttsd2si {r64a}, {m64}", "cvtss2si {r64a}, {xa}",
    "cvtsd2si {r32a}, {xa}", "ucomiss {xa}, {xb}", "ucomisd {xa}, {m64}", "comiss {xa}, {m32}",
    "comisd {xa}, {xb}", "movntps {m128}, {xa}", "movntpd {m128}, {xa}", "movntdq {m128}, {xa}",
    "movmskps {r32a}, {xa}", "movmskpd {r32a}, {xa}", "pmovmskb {r32a}, {xa}",
    "cvtps2pd {xa}, {m64}", "cvtss2sd {xa}, {xb}", "cvtsd2ss {xa}, {m64}", "cvtdq2pd {xa}, {xb}",
    "movd {xa}, {r32a}", "movq {xa}, {r64a}", "movd {xa}, {m32}", "movd {r32a}, {xa}",
    "movq {r64a}, {xa}", "movd {m32}, {xa}", "movq {xa}, {xb}", "movq {xa}, {m64}",
    "movq {m64}, {xa}", "pshufd {xa}, {xb}, 0x1b", "pshufhw {xa}, {m128}, 0x1",
    "pshuflw {xa}, {xb}, 0xff", "psrlw {xa}, 0x3", "psraw {xa}, 0x3", "psllw {xa}, 0x3",
    "psrld {xa}, 0x3", "psrad {xa}, 0x3", "pslld {xa}, 0x3", "psrlq {xa}, 0x3",
    "psrldq {xa}, 0x3", "psllq {xa}, 0x3", "pslldq {xa}, 0x3", "lddqu {xa}, {m128}",
    "cmpps {xa}, {xb}, 0x8", "cmppd {xa}, {m128}, 0x9", "cmpss {xa}, {xb}, 0xa",
    "cmpsd {xa}, {m64}, 0x10", "shufps {xa}, {xb}, 0x44", "shufpd {xa}, {m128}, 0x1",
    "pinsrw {xa}, {r32a}, 0x3", "pinsrw {xa}, {m16}, 0x3", "pextrw {r32a}, {xa}, 0x2",
    "pblendvb {xa}, {xb}", "blendvps {xa}, {m128}", "blendvpd {xa}, {xb}",
    "pmovsxbw {xa}, {m64}", "pmovsxbd {xa}, {xb}", "pmovsxbq {xa}, {m16}", "pmovsxwd {xa}, {xb}",
    "pmovsxwq {xa}, {m32}", "pmovsxdq {xa}, {xb}", "pmovzxbw {xa}, {xb}", "pmovzxbd {xa}, {m32}",
    "pmovzxbq {xa}, {xb}", "pmovzxwd {xa}, {m64}", "pmovzxwq {xa}, {xb}", "pmovzxdq {xa}, {m64}",
    "movntdqa {xa}, {m128}", "roundps {xa}, {xb}, 0x1", "roundpd {xa}, {m128}, 0x2",
    "roundss {xa}, {xb}, 0x3", "roundsd {xa}, {m64}, 0x4", "blendps {xa}, {xb}, 0x5",
    "blendpd {xa}, {m128}, 0x1", "pblendw {xa}, {xb}, 0xf0", "palignr {xa}, {xb}, 0x4",
    "pextrb {r32a}, {xa}, 0x1", "pextrb {m8}, {xa}, 0x1", "pextrw {m16}, {xa}, 0x1",
    "pextrd {r32a}, {xa}, 0x1", "pextrq {r64a}, {xa}, 0x1", "pextrd {m32}, {xa}, 0x2",
    "extractps {r32a}, {xa}, 0x1", "pinsrb {xa}, {r32a}, 0x1", "pinsrb {xa}, {m8}, 0x1",
    "insertps {xa}, {xb}, 0x10", "pinsrd {xa}, {m32}, 0x1", "pinsrq {xa}, {r64a}, 0x1",
    "dpps {xa}, {xb}, 0xff", "dppd {xa}, {m128}, 0x31", "mpsadbw {xa}, {xb}, 0x1",
    "pclmulqdq {xa}, {xb}, 0x11",
]

# Valid x86 that must be REJECTED (outside the allowlist). Raw bytes allowed
# with ".byte". Each entry: (asm, why).
NEG = [
    ("syscall", "system call"), ("sysenter", "system call"), ("int 0x80", "interrupt"),
    ("int1", "icebp"), ("hlt", "privileged"),
    ("cli", "privileged"), ("in al, dx", "port I/O"), ("out dx, eax", "port I/O"),
    ("rdtsc", "timing source"), ("rdtscp", "timing source"), ("cpuid", "not needed"),
    ("rdrand eax", "not needed"), ("rep movsb", "implicit rdi/rsi"), ("stosq", "implicit rdi"),
    ("lodsb", "implicit rsi"), ("cmpsb", "implicit rsi/rdi"), ("scasb", "implicit rdi"),
    ("xlat", "implicit rbx"), ("std", "sets DF"), ("cld", "not in allowlist"),
    ("pushf", "flags"), ("popf", "flags/TF/AC"), ("sahf", "not needed"), ("lahf", "not needed"),
    ("leave", "writes rsp"), ("enter 0x10, 0", "writes rsp"), ("ret 0x8", "ret imm"),
    ("retfq", "far"), ("iretq", "far"), ("jmp fword ptr [rax]", "far jump"),
    ("call fword ptr [rax]", "far call"), ("loop .+0x10", "implicit rcx"),
    ("jrcxz .+0x10", "not in allowlist"), ("mov eax, dword ptr [0x123456789]", "moffs"),
    ("mov ax, ds", "segment register"), ("mov fs, ax", "segment register"),
    ("lfs eax, [rax]", "segment load"), ("fld dword ptr [rax]", "x87"), ("fadd st, st(1)", "x87"),
    ("fninit", "x87"), ("fnstcw word ptr [rax]", "x87"), ("emms", "MMX"),
    ("paddb mm0, mm1", "MMX"), ("movq mm0, mm1", "MMX"), ("movd mm0, eax", "MMX"),
    ("cvtpi2ps xmm0, mm1", "MMX operand"), ("maskmovdqu xmm0, xmm1", "implicit rdi store"),
    ("ldmxcsr dword ptr [rax]", "MXCSR"), ("stmxcsr dword ptr [rax]", "MXCSR"),
    ("fxsave [rax]", "FP state"), ("fxrstor [rax]", "FP state"), ("xsave [rax]", "FP state"),
    ("xrstor [rax]", "FP state"), ("clflush byte ptr [rax]", "not in allowlist"),
    ("rdfsbase rax", "fs base"), ("wrgsbase rax", "gs base"), ("vaddps ymm0, ymm1, ymm2", "AVX"),
    ("vmovdqa xmm0, xmm1", "AVX"), ("vzeroupper", "AVX"), ("vpaddd zmm0, zmm1, zmm2", "AVX-512"),
    ("pcmpestri xmm0, xmm1, 0", "implicit regs"), ("movbe eax, [rax]", "not in allowlist"),
    ("ud1 eax, [rax]", "not in allowlist"), ("xabort 0x1", "TSX"), ("xbegin .+0x10", "TSX"),
    ("xtest", "TSX"), ("movsxd eax, ecx", "movsxd without REX.W"), ("mov cr0, rax", "privileged"),
    ("mov dr0, rax", "privileged"), ("ud0 eax, [rax]", "not in allowlist"),
    ("lfence; .byte 0", "placeholder, overwritten below"),
    ("sgdt [rax]", "system"), ("swapgs", "system"), ("invlpg [rax]", "system"),
    ("monitor", "system"), ("rdpkru", "PKU"), ("wrpkru", "PKU"), ("xgetbv", "system"),
    ("jmp rax", "placeholder, overwritten below"),
]
# Raw-byte negatives: encodings gas would not produce from mnemonics.
NEG_RAW = [
    ([0xd1, 0xf0], "sal alias /6"),
    ([0xf0, 0x01, 0xc0], "lock on register destination"),
    ([0xf3, 0x01, 0xc0], "rep on add"),
    ([0xf2, 0xe9, 0, 0, 0, 0], "bnd jmp"),
    ([0x3e, 0xff, 0xe0], "notrack jmp"),
    ([0x2e, 0x74, 0x00], "branch hint (cs) on jcc"),
    ([0x66, 0xe8, 0, 0], "16-bit call"),
    ([0x66, 0xeb, 0x00], "16-bit jmp"),
    ([0x66, 0x50], "16-bit push"),
    ([0x48, 0x66, 0x90], "REX before legacy prefix"),
    ([0x48, 0x48, 0x01, 0xc0], "two REX prefixes"),
    ([0x48, 0x90], "REX.W nop"),
    ([0xf2, 0xf3, 0x0f, 0x10, 0xc0], "F2 and F3 together"),
    ([0x64, 0x65, 0x8b, 0x00], "two different segments"),
    ([0x64, 0x01, 0xc0], "segment prefix without memory operand"),
    ([0x67, 0x01, 0xc0], "addr32 without memory operand"),
    ([0x66, 0xf3, 0x0f, 0xb8, 0xc0], "16-bit popcnt"),
    ([0x66, 0x0f, 0xbc, 0xc0], "16-bit bsf"),
    ([0x0f, 0x1f, 0xc8], "nop /1"),
    ([0x0f, 0x18, 0x20], "prefetch /4 (reserved nop)"),
    ([0x0f, 0x18, 0xc0], "prefetch register form"),
    ([0x0f, 0xae, 0xe9], "lfence with rm != 0"),
    ([0x66, 0x0f, 0xae, 0xf8], "66 sfence"),
    ([0xf3, 0x0f, 0x1e, 0xfb], "endbr32"),
    ([0x0f, 0x71, 0xd0, 0x01], "MMX psrlw imm"),
    ([0x66, 0x0f, 0x71, 0xc0, 0x01], "psrlw /0"),
    ([0x8d, 0xc0], "lea register form"),
    ([0x0f, 0xc7, 0xc8], "cmpxchg8b register form"),
    ([0xc6, 0xf8, 0x00], "xabort"),
    ([0x8f, 0xc8], "pop /1 (XOP space)"),
    ([0x0f, 0x12, 0xc0], "placeholder"),
    ([0xff, 0xd8], "far call register form"),
    ([0xf6, 0xc8, 0x00], "test /1 alias"),
    ([0x0f, 0x0f, 0xc0, 0x9e], "3DNow"),
    ([0x0f, 0x05], "syscall raw"),
    ([0xce], "into (invalid in 64-bit)"),
    ([0x62, 0x00], "bound / EVEX"),
    ([0x63, 0xc0], "movsxd without REX.W"),
    ([0x0f], "lone 0F (truncated)"),
    ([0x66] * 15 + [0x90], "16 bytes"),
]
NEG = [n for n in NEG if "placeholder" not in n[1]]
NEG_RAW = [n for n in NEG_RAW if "placeholder" not in n[1]]

REGNUM = {r: i for i, r in enumerate(
    "rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15".split())}
PREFIX_WORDS = {"lock", "data16", "addr32", "cs", "ds", "es", "ss", "fs", "gs", "rep", "repz",
                "repnz", "repe", "repne", "bnd", "notrack", "xacquire", "xrelease"}


def expand(templates):
    """Expand {r8a} ... placeholders over the register sets and memory forms."""
    out, k = [], 0
    for t in templates:
        variants = 2 if any(p in t for p in ("{r", "{x", "{m")) else 1
        for v in range(variants):
            s = t
            for name, sets in (("r8", R8), ("r16", R16), ("r32", R32), ("r64", R64), ("x", XMM)):
                a, b = sets[(k + v) % len(sets)]
                s = s.replace("{" + name + "a}", a).replace("{" + name + "b}", b)
            mem = MEMS[k % len(MEMS)]
            k += 1
            for name, pfx in SIZES.items():
                s = s.replace("{" + name + "}", pfx + mem)
            # ah..bh cannot be combined with a REX prefix: use al/cl instead
            if re.search(r"\b[a-d]h\b", s) and re.search(r"\b(r\d+[bwd]?|spl|bpl|sil|dil)\b|\[r", s):
                s = re.sub(r"\b([a-d])h\b", r"\1l", s)
            if s not in out:
                out.append(s)
    return out


def run_objdump(bodies, tmp):
    """Assemble each body into its own section; return [(bytes, text)] of the
    first instruction of every section (None if the section is empty)."""
    src = os.path.join(tmp, "c.s")
    obj = os.path.join(tmp, "c.o")
    with open(src, "w") as f:
        f.write(".intel_syntax noprefix\n")
        for i, b in enumerate(bodies):
            f.write(f'.section .t{i},"ax"\n{b}\n')
    r = subprocess.run(["as", "--64", "-o", obj, src], capture_output=True, text=True)
    if r.returncode:
        sys.exit("as failed:\n" + r.stderr[:4000])
    dump = subprocess.run(["objdump", "-d", "-z", "-M", "intel", "--insn-width=16", obj],
                          capture_output=True, text=True, check=True).stdout
    res, sec = [None] * len(bodies), None
    for line in dump.splitlines():
        m = re.match(r"Disassembly of section \.t(\d+):", line)
        if m:
            sec = int(m.group(1))
            continue
        m = re.match(r"^\s+0:\s+((?:[0-9a-f]{2} )+)\s*\t?(.*)$", line)
        if m and sec is not None and res[sec] is None:
            res[sec] = (bytes(int(x, 16) for x in m.group(1).split()), m.group(2).strip())
    return res


def mnemonic(text):
    toks = text.replace(",", " ").split()
    while toks and (toks[0] in PREFIX_WORDS or re.fullmatch(r"rex(\.[WRXB]+)?", toks[0])):
        toks.pop(0)
    if not toks:
        return ""
    mn = toks[0]
    m = re.fullmatch(r"cmp(eq|lt|le|unord|neq|nlt|nle|ord)(ps|pd|ss|sd)", mn)
    if m:
        return "cmp" + m.group(2)
    if re.fullmatch(r"pclmul[lh]q[lh]qdq", mn):  # objdump pseudo-ops for imm 0/1/16/17
        return "pclmulqdq"
    return mn


def parse_mem(text):
    """-> (base, index, scale, disp) or None. base/index: regnum, 16=rip, 255=none."""
    m = re.search(r"\[([^\]]+)\]", text)
    if not m:
        m2 = re.search(r"\b[cdefgs]s:(0x[0-9a-f]+)", text)
        if not m2:
            return None
        return (255, 255, 1, to_i32(int(m2.group(1), 16)))
    base = index = 255
    scale, disp = 1, 0
    for sign, term in re.findall(r"([+-]?)([^+-]+)", m.group(1)):
        if "*" in term:
            r, s = term.split("*")
            index, scale = REGNUM[r], int(s)
        elif term in REGNUM:
            base = REGNUM[term]
        elif term == "rip":
            base = 16
        else:
            v = int(term, 16)
            disp = -v if sign == "-" else v
    return (base, index, scale, to_i32(disp))


def to_i32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def c_bytes(b):
    return "{" + ",".join(f"0x{x:02x}" for x in b) + "}"


def random_cases(rng, positives):
    good_ops = sorted({p[0][len(p[0]) - 1] for p in positives})  # rough opcode pool
    pfx_pool = [0x66, 0x67, 0xF0, 0xF2, 0xF3, 0x2E, 0x3E, 0x26, 0x64, 0x65, 0x36]
    cases = []
    for i in range(N_RANDOM):
        kind = i % 4
        if kind == 0:
            b = [rng.randrange(256) for _ in range(15)]
        elif kind == 3:
            src = bytearray(rng.choice(positives)[0])
            src[rng.randrange(len(src))] = rng.randrange(256)
            b = list(src)
        else:
            b = [rng.choice(pfx_pool) for _ in range(rng.choice([0, 0, 0, 1, 1, 2]))]
            if rng.random() < 0.5:
                b.append(0x40 | rng.randrange(16))
            r = rng.random()
            if r < 0.35:
                b.append(rng.randrange(256))
            elif r < 0.75:
                b += [0x0F, rng.randrange(256)]
            elif r < 0.85:
                b += [0x0F, 0x38, rng.randrange(256)]
            elif r < 0.95:
                b += [0x0F, 0x3A, rng.randrange(256)]
            else:
                b.append(rng.choice(good_ops))
        b = b[:15]
        b += [rng.randrange(256) for _ in range(15 - len(b))]
        cases.append(bytes(b))
    return cases


def main():
    rng = random.Random(SEED)
    with tempfile.TemporaryDirectory() as tmp:
        pos_src = expand(T)
        pos = run_objdump(pos_src, tmp)
        neg = run_objdump([n[0] for n in NEG], tmp)
        rnd_bytes = random_cases(rng, [p for p in pos if p])
        rnd = run_objdump([".byte " + ",".join(str(x) for x in b) for b in rnd_bytes], tmp)

    lines = ["/* GENERATED by tests/verifier/gen_x86_cases.py -- do not edit. */", ""]
    lines.append("static const struct x86_pos_case x86_pos[] = {")
    for src, (b, text) in zip(pos_src, pos):
        mn = mnemonic(text)
        mem = parse_mem(text)
        if mn.startswith("lea") or mn == "nop":
            pass
        tgt = re.match(r"^(?:j\w+|call|jmp)\s+0x([0-9a-f]+)", text.split("#")[0].strip()) \
            if not re.search(r"[\[\]]|PTR|\br\w+\b", text) else None
        lines.append("    { %s, %s, %d, %s, %d, %d, %d, %d, %d, %d, 0x%xull }," % (
            c_str(src), c_bytes(b), len(b), c_str(mn),
            1 if mem else 0, *(mem if mem else (255, 255, 1, 0)),
            1 if tgt else 0, int(tgt.group(1), 16) if tgt else 0))
    lines.append("};\n")
    lines.append("static const struct x86_neg_case x86_neg[] = {")
    for (src, why), r in zip(NEG, neg):
        lines.append("    { %s, %s, %d }," % (c_str(src + "  /* " + why + " */"), c_bytes(r[0]), len(r[0])))
    for b, why in NEG_RAW:
        lines.append("    { %s, %s, %d }," % (c_str("raw: " + why), c_bytes(b[:15]), min(len(b), 15)))
    lines.append("};\n")
    lines.append("static const struct x86_rnd_case x86_rnd[] = {")
    for b, r in zip(rnd_bytes, rnd):
        olen, mn = (len(r[0]), mnemonic(r[1])) if r else (0, "(none)")
        lines.append("    { %s, %d, %s }," % (c_bytes(b), olen, c_str(mn)))
    lines.append("};")
    with open(OUT, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"wrote {OUT}: {len(pos_src)} positive, {len(NEG) + len(NEG_RAW)} negative, "
          f"{len(rnd_bytes)} random cases")


if __name__ == "__main__":
    main()
