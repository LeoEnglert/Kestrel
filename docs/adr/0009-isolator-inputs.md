# ADR-0009: Isolator inputs — Wasm first, LFI-style assembly rewriting second

- Status: proposed (KST-14, awaiting product-owner acceptance)
- Date: 2026-12-15
- Refines: ADR-0002 §3 (isolator inputs)

## Context

ADR-0002 listed three Isolator inputs: Wasm modules, Kestrel's own C
compiler, and (research) rewriting ELF relocatable objects. The product owner
wants the Isolator to *rewrite programs* rather than run a VM. LFI
(Yedidia, ASPLOS 2024; x86-64 LLVM target 2025) showed that rewriting the
**assembly text emitted by an unmodified compiler** gives SFI with ~7–8 %
overhead and a tiny verifier, for C, C++ and anything else that emits GNU
assembly. ADR-0007 chose an SFI scheme compatible with that approach.

## Decision

1. **Wasm → kxe (first delivery, Sprint 3).** wasm32 modules (from clang,
   rustc, zig, ...) are compiled AOT by the Isolator's own small backend. Wasm
   gives a portable, compiler-neutral input, its own structured CFI, and an easy
   path for a "hello window" demo. Linear memory is placed inside the window at
   an offset `W` (spec §3.4).
2. **Assembly rewriting (second delivery): `kestrel-cc`.** A driver that runs
   the user's compiler with `-S` and reserved-register flags
   (`-ffixed-r14 -ffixed-r15 -mno-red-zone -mno-avx -fno-plt -fno-pic` or the
   clang equivalents), rewrites the `.s` with a Kestrel pass (LFI-style:
   guard memory operands, rewrite `ret`/indirect branches/`rsp` updates,
   insert fuel checks at function entries and loop headers, lock patterns into
   bundles) and assembles with `.bundle_align_mode 5`. Libraries (libc = musl
   port, compiler-rt, libc++) are built the same way. This replaces input
   "b. Kestrel's own C compiler" as the default C path; the IDE's own compiler
   can emit the same assembly.
3. **ELF `.o` binary rewriting stays research.** Rewriting *assembly* is
   preferred over rewriting *objects*: the assembler re-resolves every label,
   relaxation and relocation after instructions are inserted, whereas an
   object rewriter must re-layout code itself and fix PC-relative data
   references and jump tables hidden in data. Objects without source (`.o`
   from closed toolchains) can be disassembled to assembly with relocations
   (`objdump -dr`) and fed through the same pass as a best-effort path.

The verifier is identical for all inputs: no input is trusted.

## Consequences

- Two back-ends share one emitter library (bundle-aware encoder, fuel
  insertion, pattern helpers) inside `isolator/`.
- GNU as 2.46 supports `.bundle_align_mode` / `.bundle_lock` but **not**
  `.bundle_lock align_to_end`; the rewriter must pad runtime calls to the end
  of a bundle itself (or use LLVM's integrated assembler, which supports it).
- Hand-written assembly in ported packages (e.g. optimised memcpy, zlib's
  x86 asm) passes through the same rewriter; AVX code paths must be disabled
  in ABI v1.
- Exceptions/unwinding: C++ unwinding needs an unwinder that understands
  masked returns (`pop r11` + pattern); DWARF CFI stays valid because the
  rewrite does not change frame layout. Tracked as a separate story.

## Alternatives considered

- **Only Wasm.** Simplest, but every port needs a Wasm toolchain and WASI-like
  libc; no SIMD beyond Wasm SIMD; slower compile-time pipeline for C.
- **Modify LLVM (NaCl approach).** Large fork, maintenance burden (LFI paper,
  §5.1); rejected.
- **Rewrite final executables.** Undecidable code/data separation; rejected
  (ADR-0002).
