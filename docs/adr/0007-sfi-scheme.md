# ADR-0007: SFI scheme — 4 GiB windows, 32-byte bundles, syntactic verification

- Status: proposed (KST-14, awaiting product-owner acceptance)
- Date: 2026-12-15
- Refines: ADR-0002 (core SFI conventions), ADR-0003 (fuel), ADR-0006 (linking)
- Normative details: [`docs/spec/isolation-abi.md`](../spec/isolation-abi.md),
  container: [`docs/spec/kxe-format.md`](../spec/kxe-format.md); inputs: ADR-0009

## Context

ADR-0002 fixed the architecture: an untrusted Isolator emits native x86-64, and a
small trusted Verifier checks every image. It sketched conventions (r15 = heap
base, r14 = control block, `[r15 + zero-extended index]` accesses, function
table, fuel checks) but left open:

1. what the verifier has to *prove*, and therefore how complex it is;
2. how indirect control flow (returns, function pointers, switch tables) is
   restricted;
3. where stacks live and how return addresses are protected;
4. how loops are proven to contain fuel checks.

Product constraints: the verifier must stay **< 5000 lines** and be
auditable; programs written in *any* language must be supported (so the
Isolator may also rewrite compiler output, not only Wasm); performance should
be close to native; tasks of one domain may run in parallel (M:N scheduler).

### Prior art considered

| System | Verification approach | Notes for Kestrel |
|---|---|---|
| **NaCl x86-32/64** (Yee et al., S&P 2009; Sehr et al., USENIX Sec 2010) | Linear-sweep, purely syntactic: 32-byte bundles, no instruction crosses a bundle, indirect jumps masked to bundle starts, x86-64 sandbox = 4 GiB at a 4 GiB-aligned `r15` with 40 GiB guards; memory via `mov %eX,%eX` immediately followed by `(%r15,%rX,1)` in the same bundle; `rsp`/`rbp` kept in-sandbox by `add %r15,%rsp` patterns. | Proven in production for years; validator is small. Overhead ~5–7 % on x86-64. Our scheme is a close descendant. |
| **RockSalt** (Morrisett et al., PLDI 2012) | Machine-checked (Coq) NaCl x86-32 checker; decoding via verified regular grammars/DFA. | Shows that a bundle/pattern checker is small enough to verify formally. A later goal for Kestrel. |
| **LFI** (Yedidia, ASPLOS 2024; x86-64 port in LLVM, RFC 2025) | Rewrites *compiler-emitted GNU assembly*; reserved registers hold the sandbox base; ARM64 verifier is a single linear pass, ~300 lines core; x86-64 uses 32-byte bundles, `and $-32` + `add base` masking of indirect jumps and returns (`pop %r11; and; add; jmp`), `%gs`-relative 32-bit addressing (Segue). | Directly relevant: it is the model for rewriting arbitrary compiler output. Coarse CFI (any bundle start) is enough for isolation and is Spectre-v1-friendly. ~7–8 % overhead on SPEC 2017. |
| **VeriWasm** (Johnson et al., NDSS 2021) | Abstract interpretation over each function's CFG: tracks heap base, bounded values, stack frame layout, jump tables, indirect call checks on Lucet/Cranelift output. | Sound and proven, but dataflow per basic block, coupled to one compiler's code shapes, larger and slower than a pattern checker. |
| **Wasmtime guard regions** | 4 GiB reservation + large guard region makes `base + zext(i32) + offset` safe without bounds checks. | We use the same arithmetic (guards absorb the 32-bit index + 31-bit displacement). |
| **Segue / ColorGuard** (Narayan et al., ASPLOS 2025) | Put the sandbox base into `%gs`, use `%gs:` + 32-bit addressing so each access is self-contained; MPK colouring to shrink guard regions. | Attractive future optimisation (removes the zero-extension instruction). Deferred: needs per-switch `wrgsbase`, careful runtime gs discipline, and changes Wasm wrap-around semantics. |

## Decision

Kestrel adopts a **NaCl/LFI-style, purely syntactic SFI scheme** on x86-64. The
verifier needs **no dataflow analysis**: one linear decode pass with a look-back
of at most four instructions inside the current 32-byte bundle, plus a
branch-target pass. In summary (normative text in the spec):

1. **Window.** Each domain owns a 4 GiB *window* at a 4 GiB-aligned base held
   in `r15` (never written). ≥ 2 GiB of unmapped guard below and above it.
   Everything a domain executes or touches lives in the window: a read-only
   runtime **slot table** (imports) at offset 0, code at 64 KiB, rodata, data,
   heap / Wasm linear memory, and **its stacks**.
2. **Memory operands** are only `[r15 + disp32]`, `[r15 + rX*1 + disp32]`
   where the previous instruction in the bundle wrote `eX` (zero-extending),
   `[rsp + disp32]`, `[rip + disp32]`, and three fixed `r14` forms (fuel,
   yield stub pointer, thread pointer). With the
   guards, every such address lies in the window or faults.
3. **`rsp` stays in the window**: changed only by push/pop/call and by the pair
   `<32-bit write of esp> ; add rsp, r15`.
4. **Control flow**: code is split into 32-byte bundles; no instruction
   crosses a bundle; direct branches must hit instruction starts that are not
   inside a pattern. `ret` is forbidden; all indirect jumps/calls (including
   returns) are the bundle-locked pattern
   `sub qword [r14],k ; js Y ; and eR,-32 ; add rR,r15 ; jmp/call rR`.
   Any bundle start in the window is a legal target (coarse CFI): non-code pages
   are not executable, so a corrupted pointer can only reach verified code of
   the *same* domain.
5. **Fuel** (lead decision, matches `runtime/sched/dcb.h`): `r14` points to a
   **per-task** control block (never written by domain code) whose first field
   is the fuel counter. The verifier proves *every cycle executes a fuel
   check* with two local rules: every backward direct branch targets a fuel
   check (loop headers, function entries), and every indirect branch carries
   one. Runtime calls must end on a bundle boundary so the runtime returns
   strictly forward.
6. **Runtime calls** go through the read-only slot table:
   `call qword [r15 + 8*slot]`; import *i* is slot 16 + *i*. The loader fills
   ungranted slots with an `EACCES` stub (capability by linking, ADR-0006).
7. **Instruction allowlist** decoded by a table-driven decoder
   (`verifier/x86_decode.c`): integer, SSE..SSE4.2 subset, fences, nops,
   traps. No x87/MMX/AVX, no string ops, no segment/addr32 prefixes except on
   NOPs, no `syscall`/`int`, no MXCSR/flag-register writes.
8. **Function tables are not part of the TCB.** Wasm `call_indirect` bounds and
   signature checks are emitted by the Isolator for *language* semantics;
   isolation only relies on bundle masking.

### Deviations from ADR-0002 text
- Stacks live **inside** the window (ADR-0002 said "outside linear memory").
  Because the stack is domain-writable, return addresses are not trusted; they
  are masked like every other indirect target. This removes the need for
  VeriWasm-style stack-frame analysis.
- Runtime services are reached via `call [r15 + slot]`, not `[r14 + slot]`:
  the slot table is per domain (no per-task copies, one write to re-link after
  a consent dialog) and read-only in the window. `r14` is only used for fuel,
  the yield stub and the thread pointer (spec §6, §7.1).
- Function table: an Isolator/language convention, not a verified structure.
- Verified JIT (ADR-0008 exit criterion) stays possible: a dynamic-code region
  in the window, chunks verified with the same rules before mapping (spec §12).

## Consequences

- Verifier: estimated 600–900 lines of rules on top of the ~900-line decoder,
  well under the 5000-line budget; linear time (> 100 MB/s expected);
  amenable to formal verification later (RockSalt precedent).
- Expected overhead 8–15 %: an extra `mov eX,eX` for many accesses
  (often free: the producing 32-bit ALU op can directly precede the access),
  masked returns (return-stack-buffer prediction is lost), bundle padding,
  memory fuel checks (a store-forwarded RMW per loop iteration; tight loops
  pay most; the Isolator can weight fuel and unroll).
- Isolation holds with any number of tasks per domain on any number of
  workers: all checked properties are register-local and code is immutable.
- **Hard requirements on the runtime** (spec §9): trampolines and the fuel
  stub must switch to a private runtime stack before saving anything, must not
  `ret` through domain memory, must zero scratch registers, signal handlers
  on `sigaltstack`, nothing else ever mapped in or near a window.
  *The current `k_fuel_yield_stub` saves registers on the task stack and
  returns with `ret`; that is unsafe once task stacks are in the window and must
  be changed before the first untrusted image runs (follow-up story).*
- Domains can read `r14`/`r15` and learn their window base and their
  control-block address (an ASLR disclosure, not an escape).
- Spectre: memory and jump guards are arithmetic, so speculative accesses stay in
  the window (v1-safe). Branch-target-injection across domains/runtime is a
  documented limitation (vision.md risk table).
- No AVX in ABI v1 (also required by the fuel stub, which does not save upper
  YMM halves). Adding VEX later is a decoder-table extension plus an `xsave`
  stub.

## Alternatives considered

- **VeriWasm-style dataflow verifier over Wasm-compiler output with a trusted
  out-of-window stack.** Finer CFI (typed function table, exact returns), no
  masking of returns. Rejected for the TCB: per-function abstract interpretation,
  stack-height tracking and jump-table recovery are several times larger and
  tied to one code generator; it also cannot accept LFI-style rewritten C.
- **Segue (`%gs` + `addr32`) as the only memory form.** Fewer instructions and
  a trivial per-instruction check, but it needs `wrgsbase` on every domain
  switch and changes Wasm out-of-bounds semantics (wrap-around instead of trap)
  unless 64-bit indices are proven zero-extended anyway. Kept as a planned
  optimisation (ABI v2), the decoder already reports segment and addr32
  prefixes.
- **Fuel in a register (r14 as a counter).** ~1 cycle per check instead of a
  store-forwarded RMW, and no control block needed in domain code. Rejected by
  the lead in favour of memory fuel: it allows cross-thread preemption (the
  watchdog stores 0) and matches the scheduler already built. Revisit with
  benchmarks.
- **Per-task copies of the import table behind r14.** Same verifier rule
  complexity, but more memory per task and N writes to re-link. Rejected.
- **Exact (fine-grained) CFI for returns** (shadow stack, CET). CET shadow
  stacks would protect returns but not forward edges and depend on kernel/CPU
  support; masking already gives the isolation guarantee.
