#!/usr/bin/env python3
"""Generate tests/isolator/emit_oracle.inc: expected encodings for the isolator's
x86-64 encoder (KST-87), produced by GNU as + objdump as an independent oracle.

Each entry is an Intel-syntax instruction; the C test builds the same
instruction through the emitter's constructors (in the same order, see
EMIT_CASES in test_iso_emit.c) and compares the bytes.

Usage:  python3 tests/isolator/gen_emit_oracle.py   (writes emit_oracle.inc)
"""
import os
import re
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "emit_oracle.inc")

# Intel syntax, as accepted by `as -msyntax=intel`
CASES = [
    # ALU register forms, all sizes
    "add r11d, eax", "sub esp, 0x40", "and r11d, -32", "add r11, r15", "or rax, 0x12345678",
    "xor r12b, dil", "cmp r13, r12", "sbb ax, cx", "adc r9, -1", "and rax, 0x7fffffff",
    # moves
    "mov r11d, eax", "mov rax, r15", "mov dil, 0x7f", "mov r12b, 0x80", "mov rax, 0x1234567890",
    "mov rax, -1", "mov edx, 0x11223344", "mov r11, -2147483648", "mov cx, 0x1234",
    # memory operands in the ABI forms M1, M2, M3
    "mov rdx, qword ptr [r15+r11*1+8]", "mov rdx, qword ptr [r15+r11*1+0x1234]",
    "mov rax, qword ptr [r15+0x1000]", "mov eax, dword ptr [r15+0x1000]",
    "mov qword ptr [r15+0x80], rdx", "mov byte ptr [r15+0x80], dl", "movzx ecx, byte ptr [r15+0x80]",
    "mov rax, qword ptr [rsp+0x10]", "mov qword ptr [rsp+0x18], rax", "movss xmm1, dword ptr [r15+r11*1+0x20]",
    "movsd qword ptr [rsp+0x20], xmm2", "lea esp, dword ptr [rsp+0x40]", "lea rax, [r15+r11*1+8]",
    "mov qword ptr [r15+0x10000], r15", "cmp qword ptr [r15+0x1234], 0x10",
    "mov rax, qword ptr [r14+32]", "mov rax, qword ptr [r14]", "add qword ptr [r14], 1",
    # zero extension / sign extension
    "movzx eax, al", "movzx r11d, r12b", "movzx eax, dx", "movsx r11, r12b", "movsxd rax, ecx",
    "movsx ecx, dx", "movzx rax, byte ptr [r15+0x80]", "movsx rax, byte ptr [r15+r11*1+8]",
    # shifts, rotates (the decoder rejects /6: sal must be encoded as /4)
    "shl r11d, 1", "shl r11d, 4", "shr rax, 1", "sar r12, 3", "shl rax, cl", "shr r11d, cl",
    "rol eax, 1", "ror rax, 7", "shl rax, 31", "shl rax, 1",
    # setcc / cmovcc
    "sete al", "setb r12b", "setne dil", "cmovl rax, rdx", "cmove r11d, eax",
    # multiply / divide / sign extension
    "imul r11d, r11d, 16", "imul rax, rax, 0x1234", "imul r11d, eax", "mul ecx",
    "div ecx", "idiv rcx", "neg rax", "not r12d", "test rax, 0x1234", "cdq", "cqo",
    # stack and control
    "push r11", "pop r11", "push 0x12345678", "push -1", "push 0x7f",
    "call r11", "jmp r11", "call qword ptr [r15+0x10]", "call qword ptr [r14+8]",
    # SSE scalar float
    "movss xmm0, dword ptr [rsp+0x10]", "movss dword ptr [rsp+0x10], xmm0", "movsd xmm3, xmm4",
    "addss xmm0, xmm1", "subss xmm0, xmm1", "mulss xmm0, xmm1", "divss xmm0, xmm1", "sqrtss xmm0, xmm1",
    "minss xmm0, xmm1", "maxss xmm0, xmm1", "addsd xmm0, xmm1", "subsd xmm0, xmm1", "mulsd xmm0, xmm1",
    "divsd xmm0, xmm1", "sqrtsd xmm0, xmm1", "minsd xmm0, xmm1", "maxsd xmm0, xmm1",
    "cvtss2sd xmm0, xmm0", "cvtsd2ss xmm0, xmm0", "cvtsi2ss xmm0, eax", "cvtsi2ss xmm0, rax",
    "cvtsi2sd xmm0, eax", "cvtsi2sd xmm0, rax", "cvttss2si eax, xmm0", "cvttss2si rax, xmm0",
    "cvttsd2si eax, xmm1", "cvttsd2si rax, xmm1", "cvtss2si eax, xmm0", "cvtsd2si rax, xmm1",
    "ucomiss xmm0, xmm1", "ucomisd xmm0, xmm1", "comiss xmm0, xmm1", "comisd xmm0, xmm1",
    "movd eax, xmm0", "movd xmm0, eax", "movq xmm0, xmm1", "movq rax, xmm0", "movq xmm0, rax",
    "pxor xmm0, xmm0", "xorps xmm0, xmm1", "xorpd xmm0, xmm1", "andpd xmm0, xmm1", "orpd xmm0, xmm1",
    "movaps xmm2, xmm3", "movups xmm2, xmm3", "roundss xmm0, xmm1, 0x0b", "roundsd xmm0, xmm1, 0x0b",
    "cvtss2sd xmm0, dword ptr [r15+r11*1+8]", "comisd xmm0, qword ptr [r15+r11*1+8]",
    "addss xmm0, dword ptr [r15+r11*1+8]", "ucomiss xmm0, dword ptr [r15+r11*1+8]",
]


GEN_C = r"""
#include "isolator/iso_emit.h"
#include <stdio.h>
#include <string.h>
#include "emit_cases.inc"
int main(void) {
    for (unsigned i = 0; i < EMIT_NCASES; i++) {
        uint8_t b[15];
        size_t n = iso_encode(emit_case_insn(i), b);
        printf("%zu", n);
        for (size_t k = 0; k < n; k++) printf(" %02x", b[k]);
        printf("\n");
    }
    return 0;
}
"""


def encode(text):
    """Assemble one Intel-syntax instruction; returns its bytes."""
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "a.s")
        obj = os.path.join(d, "a.o")
        with open(src, "w") as f:
            f.write(".intel_syntax noprefix\n" + text + "\n")
        subprocess.run(["as", "-msyntax=intel", "-o", obj, src], check=True)
        out = subprocess.run(["objdump", "-s", "-j", ".text", obj], capture_output=True, text=True, check=True).stdout
    m = re.search(r"Contents of section .text:\n((?:\s*[0-9a-f]+ .*(?:\n|$))*)", out)
    if not m or not m.group(1).strip():
        raise SystemExit(f"cannot assemble: {text}")
    hexbytes = "".join(re.findall(r"^\s*[0-9a-f]+ ((?:[0-9a-f]{2,8} ?)+)(?:\s\s|\s*$)", m.group(1), re.M))
    return bytes.fromhex(hexbytes.replace(' ', ''))


def objdump_text(d, blob):
    """Disassemble raw bytes with objdump: normalised "mnemonic operands"."""
    binpath = os.path.join(d, "b.bin")
    with open(binpath, "wb") as f:
        f.write(blob)
    out = subprocess.run(["objdump", "-D", "-b", "binary", "-m", "i386:x86-64", "-M", "intel",
                         "--no-show-raw-insn", binpath], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        m = re.match(r"^\s*[0-9a-f]+:\s+(.*?)\s*$", line)
        if m:
            t = re.sub(r"\s+", "", m.group(1)).lower()
            return t
    return "?"


def main():
    bad = 0
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "gen.c")
        with open(src, "w") as f:
            f.write(GEN_C)
        exe = os.path.join(d, "gen")
        subprocess.run(["gcc", "-std=gnu17", "-I.", "-Itests/isolator", "-o", exe, src, "isolator/iso_emit.c"], check=True)
        emitted = subprocess.run([exe], capture_output=True, text=True, check=True).stdout.splitlines()
        lines = ["/* Generated by tests/isolator/gen_emit_oracle.py (GNU as + objdump oracle). Do not edit. */",
                 "/* For each case in emit_cases.inc: the instruction text its bytes must decode to. */",
                 "static const char *const emit_oracle[] = {"]
        for i, c in enumerate(CASES):
            fields = emitted[i].split()
            mine = bytes(int(h, 16) for h in fields[1:])
            ref = encode(c)
            t_mine = objdump_text(d, mine)
            t_ref = objdump_text(d, ref)
            if t_mine != t_ref:
                bad += 1
                print(f"MISMATCH {c!r}: mine {mine.hex()} -> {t_mine!r}; as: {ref.hex()} -> {t_ref!r}")
            lines.append(f'    /* {c} */ "{t_ref}", /* {mine.hex()} */')
        lines.append("};")
    with open(OUT, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{OUT}: {len(CASES)} cases, {bad} mismatches")
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
