# Kestrel Isolation ABI — version 1

Status: **draft for review** (KST-14). Rationale: [ADR-0002](../adr/0002-isolator-and-verifier.md),
[ADR-0003](../adr/0003-cooperative-scheduling.md), [ADR-0006](../adr/0006-capabilities-and-permissions.md),
[ADR-0007](../adr/0007-sfi-scheme.md) (SFI scheme), [ADR-0009](../adr/0009-isolator-inputs.md)
(isolator inputs). Container format: [kxe-format.md](kxe-format.md). Scheduler side:
[scheduler.md](scheduler.md), `runtime/sched/dcb.h`. Numeric constants: `verifier/verifier.h`.

This document is **normative**. The key words MUST, MUST NOT, SHOULD, MAY are
used as in RFC 2119. "Domain code" means the code section of a `.kxe` image
after loading (plus verified dynamically installed code, §12). "The verifier"
means `verifier/`; "the runtime" means all other trusted code (loader,
trampolines, scheduler, signal handlers). A rule marked **[V]** is checked
by the verifier; **[R]** is an obligation of the runtime; **[I]** is a
convention the Isolator follows for *correct* programs — breaking an [I] rule
can only harm the domain itself, never isolation.

---

## 1. Threat model and guarantees

### 1.1 Attacker
The attacker fully controls the bytes of a `.kxe` image (code, data,
manifest, imports, debug info) and any compiler or Isolator that produced it.
The attacker can run many tasks of the domain concurrently on all worker
threads, race on every byte of the domain's memory, call every linked runtime
import with arbitrary arguments, and load many domains. The attacker does
**not** control the runtime, verifier, Linux kernel, or hardware.

### 1.2 Guarantees (if the verifier accepts the image and the runtime meets every [R] rule)
- **G1 Memory isolation**: domain code reads and writes only its own window
  (§3). Accesses that leave it fault and kill the domain.
- **G2 Control isolation**: domain code executes only verified instructions
  of its own image; it enters the runtime only through slot-table entries
  (§8) and the yield stub (§7); it never executes `syscall`, `int`, privileged
  or I/O instructions.
- **G3 Register invariants**: `r15` = window base and `r14` = its task's
  control block at every instruction; `rsp` within the window (§5).
- **G4 Bounded time between yields**: every cycle in the dynamic execution
  decrements fuel at least once; the path between two fuel checks is bounded
  by the number of instructions in the code section (§7).
- **G5 Fault containment**: every fault in domain code is attributed to the
  faulting domain and handled by killing it (§10).
- **G6 Capabilities**: a domain reaches a runtime service only if its slot
  was linked by the loader per the granted capability set (ADR-0006).

### 1.3 Non-goals (v1)
- Side channels: Spectre variants other than v1 bounds bypass, cache timing,
  Rowhammer (§13).
- Denial of service through resource exhaustion (memory, tasks, handles):
  quotas are runtime policy, not ABI.
- Memory safety *inside* a domain: a buggy program can corrupt itself.
- Bugs in trusted runtime code.

---

## 2. Notation and fixed constants

| Name | Value | Meaning |
|---|---|---|
| `BUNDLE` | 32 | bundle size in bytes |
| `WINDOW` | 2^32 | size of the domain window |
| `GUARD_BELOW` | 2^31 | minimum unmapped bytes directly below a window |
| `GUARD_ABOVE` | 2^31 + 2^16 | minimum unmapped bytes directly above a window |
| `STRIDE` | 2^33 | recommended distance between window bases (4 GiB gap, shared) |
| `SLOT_OFF`, `SLOT_SIZE` | 0, 0x10000 | read-only runtime slot table (8192 slots) |
| `CODE_OFF` | 0x10000 | window offset of the code section |
| `CODE_END_MAX` | 0x40000000 | static + dynamic code must end at or below 1 GiB |
| `MAX_ACCESS` | 16 | widest memory access of any allowed instruction |
| `SLOT_RETURN`, `SLOT_TRAP` | 0, 1 | reserved slots; imports start at slot 16 |
| `TCB_FUEL`, `TCB_YIELD`, `TCB_TP` | 0, 8, 32 | the only TCB offsets domain code may name |

All multi-byte values are little-endian. "Window offset" means an address
minus `r15`.

---

## 3. Address space

### 3.1 Windows and guards
- [R] Each domain has a *window* `[B, B + 2^32)` with `B` a multiple of
  2^32 and in the canonical lower half. `B` is the domain's `r15`.
- [R] The ranges `[B − GUARD_BELOW, B)` and `[B + 2^32, B + 2^32 + GUARD_ABOVE)`
  MUST never be mapped by anyone. The runtime SHOULD reserve one big region
  at start-up with `mmap(PROT_NONE, MAP_NORESERVE)` and place windows at
  `STRIDE` intervals inside it, so neighbouring windows share one 4 GiB gap.
- [R] Inside a window the runtime MUST map only what this section allows, and
  MUST NOT let `mmap(NULL, ...)` of the runtime or a library land inside any
  window or guard (the up-front reservation guarantees this).
- Reachability (why this is enough): an allowed memory operand (§4) has an
  effective address in `[B − 2^31, B + 2^32 + 2^31 + MAX_ACCESS)`.

### 3.2 Window layout

| Window offset | Content | Protection |
|---|---|---|
| `0x0 .. 0x10000` | slot table (§8), 8192 × u64 code pointers | R |
| `0x10000 .. code_end` | code section, then 0xCC fill to the page end | R+X |
| `.. CODE_END_MAX` | optional dynamic-code region (§12) | none until installed, then R+X |
| loadable sections | rodata (R), data + bss (RW) at offsets given by the kxe | R / RW |
| heap / linear memory | `[heap_off, heap_off + heap_max)` | RW up to the current size, rest none |
| stack area | task stacks, each with a PROT_NONE guard below | RW / none |
| everything else | unmapped (`PROT_NONE`) | none |

- [R] Executable pages MUST contain only code that the verifier accepted in
  the context of this window (§11, §12). No page is ever writable and
  executable, and executable pages are never made writable again.
- [R] The slot table and code pages MUST NOT be writable at any time after
  verification, and runtime APIs that change domain memory protection
  (heap growth, `mprotect`-like calls) MUST refuse to touch them.
- [V] The code section starts at `CODE_OFF`, its size is a multiple of
  `BUNDLE`, and it ends at or below `CODE_END_MAX`.

### 3.3 Pointers exchanged with the runtime
A domain pointer is interpreted by the runtime as a window offset: only its
low 32 bits are used (`B + (u32)p`). [R] The runtime MUST bounds-check every
`(p, len)` against `2^32` without overflow, MUST copy data out of or into the window
**exactly once** per use (other tasks can modify it concurrently), and MUST
access window memory only through fault-tolerant copy helpers (§10.3),
because valid offsets may be unmapped.

### 3.4 Linear memory for Wasm [I]
The Wasm Isolator places linear memory at a page-aligned window offset `W`
(the kxe heap region, `W ≤ 2^31 − 2^16`) and limits `memory.max` to
`2^32 − W` bytes or less. An access `i32.load offset=o (p)` becomes
`[r15 + zext(p) + (W + o)]` when `W + o < 2^31`; otherwise the Isolator emits an
explicit 64-bit add and bounds check. Pages beyond the current memory size are
PROT_NONE, so out-of-bounds accesses trap as Wasm requires.

---

## 4. Memory operands

Every instruction with an explicit memory operand that is accessed (i.e. not
`lea`, not a `nop` form) MUST use exactly one of these forms. [V]

| Form | Encoding constraint | Reach |
|---|---|---|
| **M1** `[r15 + disp]` | base r15, no index, no segment, no `67` | `B ± 2^31` |
| **M2** `[r15 + rX*1 + disp]` | base r15, index `rX` with scale 1, and the **immediately preceding instruction in the same bundle** carries the decoder attribute `ZEXT32` (writes `eX` in full; §4.1) | `[B − 2^31, B + 2^32 + 2^31)` |
| **M3** `[rsp + disp]` | base rsp, no index | rsp ∈ window (§5) |
| **M4** `[rip + disp]` | RIP-relative | code ≤ 1 GiB, so `[B − 2^31, B + 2^31 + 2^30)` |
| **F**  `[r14 + 0]` | only in the fuel instruction (§7) | TCB |
| **Y**  `[r14 + 8]` | only in the yield call (§7) | TCB |
| **T**  `[r14 + 32]` | only as source of `mov r64, qword ptr [r14+32]` (§6) | TCB |

Additional constraints [V]:
- No segment prefix and no address-size (`67`) prefix on any instruction with
  a memory operand, except NOP forms (`0F 1F /0`, used for bundle padding),
  whose operand is never accessed.
- Absolute (`[disp32]` with no base), other base registers, other scales and
  `r14`-based forms not listed above are rejected.
- `lea` may use any addressing form (no access) except that its destination is
  subject to the register rules (§6).
- Implicit memory accesses exist only through `rsp` (push, pop, call) —
  every instruction with other implicit operands (string instructions,
  `xlat`, `maskmovdqu`, `enter`/`leave`) is outside the allowlist (§9).
- `bt`/`bts`/`btr`/`btc` with a register bit offset and a memory operand
  are accepted only as pattern BT (§4.2).

### 4.1 Zero-extending instructions (`ZEXT32`)
The decoder marks an instruction `ZEXT32` iff its first operand is a 32-bit
general-purpose **register** that it writes completely. This set is
intentionally small: `mov` (`89`, `8B`, `B8+r`, `C7 /0`), `movzx`, `movsx`,
`lea`, `add`/`or`/`adc`/`sbb`/`and`/`sub`/`xor` (register destination),
`not`, `neg`, `inc`, `dec`, `imul` (2- and 3-operand), `popcnt`, `lzcnt`,
`tzcnt`, `bswap`. Not included even though the CPU zero-extends: `xchg`,
`xadd`, `cmpxchg`, `cmovcc`, shifts/rotates, `bsf`/`bsr`, SSE→GPR moves.
`90` (`nop`) never zero-extends.

Canonical sequence [I]: `mov r11d, eax` (`41 89 C3`) followed by
`mov rdx, [r15 + r11*1 + 8]` (`4B 8B 54 1F 08`). Often the 32-bit operation that
computed the index can directly precede the access instead.

---

### 4.2 Bit offsets in registers (pattern BT)

`bt`/`bts`/`btr`/`btc` with a register bit offset `rB` and a memory operand
address `operand + (rB >> log2(bits)) * (bits/8)` for the signed offset:
up to 2^60 bytes away. They are accepted only as [V]

    and rB, imm        ; 0 <= imm < operand bits (16/32/64), and's operand size >= bt's
    <ZEXT32 of eX>     ; the M2 producer (§4.1); X != B
    bt* [r15 + rX*1 + disp], rB

with all three instructions in one bundle, in this order (`lock` allowed on
`bts`/`btr`/`btc`). The masked offset selects a bit inside the operand
itself, so the access is the M2 operand's own and the reach is M2's. kestrel-cc
rewrites every such instruction into this pattern (tools/kcc/krewrite.py).

## 5. Stack

- Stacks are inside the window ([R] allocated by the loader in the kxe stack
  area, each with a PROT_NONE guard of at least 64 KiB below it).
- **Invariant** [V+R]: at every instruction boundary in domain code
  `B ≤ rsp ≤ B + 2^32`. Established by the runtime on entry (§8.4) and kept by:
  - implicit changes by `push`, `pop`, `call` (each moves rsp by 8 and
    accesses the memory it moves over, so leaving the window faults);
  - the pattern **P-SP**: an instruction with `ZEXT32` whose destination is
    `esp`, immediately followed in the same bundle by `add rsp, r15`
    (`4C 01 FC` or `4C 03 E7`).
- [V] No other instruction may write rsp (`mov rsp, ...`, `pop rsp`,
  `xchg`, `leave`, `add rsp, imm`, writes to `sp`/`spl`, ...).
- Examples [I]: frame allocation `sub esp, 0x40 ; add rsp, r15`; frame pointer
  epilogue `mov esp, ebp ; add rsp, r15 ; pop rbp`.
- **No red zone** [I]: data below rsp may be overwritten at any fuel check or
  runtime call (the yield stub and trampolines are entered with `call`).
  Compile with `-mno-red-zone`.
- **Stack overflow**: running into the guard page faults and kills the domain.
  [I] Frames larger than the guard need stack probes (touch every page) to be
  *reliably* detected; without probes an overflow can only corrupt the
  domain's own memory.
- Return addresses on the stack are untrusted data; returns are masked (§7.3).

---

## 6. Registers

| Register | Role | Rule |
|---|---|---|
| `r15` | window base `B` | [V] never written (any width, any instruction, explicit or implicit) |
| `r14` | pointer to the task's TCB (§7.1) | [V] never written |
| `rsp` | stack pointer | [V] §5 |
| `r11` | conventional scratch for patterns [I] | none |
| others, `xmm0`–`xmm15`, flags | free | none |

- Domain code MAY read `r14` and `r15` (they disclose the window base and TCB
  address; not secret).
- **Thread pointer** [V]: `mov r64, qword ptr [r14 + 32]` reads the task's
  thread pointer (a window offset set through the `kestrel.thread.set_tp`
  import; replaces `fs:`-relative TLS; the rewriter maps `mov rax, fs:0` to it).
  `runtime/sched/dcb.h` MUST reserve offset 32 for it.
- Calling convention between domain functions [I]: System V AMD64 with `r14`,
  `r15` reserved, no red zone, returns via §7.3. Runtime imports use System V
  registers for the first 6 integer and 8 SSE arguments.
- Further arguments (integer k ≥ 6, float k ≥ 8, numbered from 0 among the
  extras) [I]: the caller stores extra k as a raw 64-bit slot at
  `[rsp - 24 - 8k]` before the call (below its stack pointer: the return
  address goes to `rsp - 8`, a fuel yield at the callee's entry to
  `rsp - 16`; yields switch to the private stack, so nothing else writes
  there). The callee reserves `extras + 1` slots at the top of its frame and
  reads extra k at `[rsp + framesize - 16 - 8k]`. [R] For imports the runtime
  reads them at `dom_rsp - 24 - 8k` after checking that the range lies in
  the domain's stack; at most 12 arguments.
- `DF` is always clear and `MXCSR`/x87 control word are always at their
  defaults (`0x1F80`, `0x037F`) in domain code, because no allowed instruction
  can change them (§9.3). [R] The runtime enters domains in that state.

---

## 7. Control flow and fuel

### 7.1 Per-task control block (TCB)
`r14` points to a per-task block **outside** every window, owned by the runtime
and starting with `k_dcb_hdr` (`runtime/sched/dcb.h`, static-asserted there):

| Offset | Field | Domain access |
|---|---|---|
| 0 | `i64 fuel` | read-modify-write **only** by the fuel instruction |
| 8 | `fuel_yield`: code pointer to the yield stub | read **only** by the yield call |
| 16 | `fuel_quantum` | none |
| 24 | `fuel_yields` (statistics) | none |
| 32 | `tp`: thread pointer (window offset) | read by `mov r64, [r14+32]` only |
| 40..63 | reserved for the scheduler | none |
| 64.. | runtime-private: domain pointer, private runtime stack top, saved domain rsp, trusted copy of `B`, task id, kill flag | none |

Offsets ≥ 64 are not ABI (domain code cannot name them); listed so the
runtime has one place to keep them. [R] The TCB MUST be outside all windows.

### 7.2 Bundles and instruction boundaries [V]
- The code is decoded linearly from offset 0. Every byte belongs to exactly
  one instruction; decoding must succeed (allowlist, §9) up to the end.
- No instruction crosses a 32-byte bundle boundary. Hence every bundle start is
  an instruction start.
- A **pattern** (§7.3–§7.5, P-SP, M2) is a sequence of instructions that MUST
  lie in one bundle. Every instruction of a pattern except its first is
  *interior*. A direct branch MUST NOT target an interior instruction.
  Bundle starts are never interior (the first instruction of a bundle has no
  predecessor in the bundle).
- Bundle 0 of the code section MUST be exactly `41 FF 17` (`call qword ptr [r15]`,
  slot `RETURN`) followed by 29 bytes `CC`: the landing pad for returns from
  runtime-initiated calls (§8.4).

### 7.3 Indirect branches: pattern P-IB [V]
The only indirect jumps and calls are the five-instruction pattern, all in one bundle:

```
sub   qword ptr [r14], k      ; 49 83 2E kk   k in 1..127   (fuel, §7.5)
js    Y                       ; 78 rel8 | 0F 88 rel32       Y = yield call (§7.5)
and   eR, -32                 ; 83 /4 E0 (32-bit operand)   R not in {rsp, r14, r15}
add   rR, r15                 ; 4C/4D 01 /r or 03 /r (64-bit)
jmp   rR  |  call rR          ; FF /4 | FF /2, register form
```

After `and eR, -32` the upper half of `rR` is zero; adding `r15` yields
`B + (low32 & ~31)`: a bundle start in the window. Pages without verified
code are not executable, so the target is verified code of this domain or a
fault. **Returns** are `pop r11` (or any `pop rR`) followed by P-IB with `jmp`.
`ret` (`C3`, `C2`) is rejected. Memory-indirect `jmp [m]` / `call [m]` are
rejected except the slot and yield calls below.

### 7.4 Direct branches [V]
`jmp rel`, `jcc rel`, `call rel`: the target MUST be inside the code section,
an instruction start, and not interior. If the target ≤ the branch's own
address (a *backward* edge) the target MUST be a fuel-check head (§7.5) or a
yield call `Y`.

### 7.5 Fuel checks [V]
- **Fuel check FC** = `sub qword ptr [r14+0], k` (k in 1..127, any encoding
  whose decoded operand is base r14, no index, disp 0, 8 bytes; no `lock`)
  immediately followed in the same bundle by `js Y`. Every `sub [r14]` MUST be
  followed by that `js`; the `js` is interior. The fuel instruction is the only
  instruction allowed to write the TCB.
- **Yield call Y** = `call qword ptr [r14 + 8]` (`41 FF 56 08`) and it MUST
  end exactly at a bundle boundary. `js` of an FC MUST target a Y.
- **Runtime calls** `call qword ptr [r15 + d]` (§8) MUST also end exactly at a
  bundle boundary.
- **Why every cycle is metered (G4).** Take any cycle of executed instructions.
  Ordered by address, it contains at least one edge that does not go
  forward: a backward direct branch (lands on an FC or Y), an indirect branch
  (contains an FC), or a return from the runtime (lands at the bundle after the
  call, i.e. strictly forward, because runtime and yield calls end on bundle
  boundaries and the runtime returns there, §8.3). Fall-through and forward
  branches are forward. Hence every cycle executes an FC or a Y, and between
  two of them only forward edges occur: at most one execution of each
  instruction of the code section.
- Semantics [R]: when `fuel` becomes negative the FC jumps to Y; the yield stub
  yields the task and returns with `fuel` > 0. The scheduler refills fuel per
  time slice; the watchdog MAY store 0 into a running task's `fuel` (the
  non-atomic RMW may lose that store; the watchdog retries) to force a yield, and
  the domain-kill path does so for every task of a dead domain.
- Placement [I]: an FC at every function entry and loop header (natural
  backward-branch targets), and inside every P-IB. `k` MAY weight the check by
  the size of the loop body. Out-of-line yield stub per FC site:

```
loop:  sub  qword ptr [r14], 1 ; js .Ly   ; loop header (FC head)
       ...  body ...
       jl   loop                          ; backward: target is an FC head
       ...
.Ly:   <padding> call qword ptr [r14+8]   ; ends at a bundle boundary
       jmp  loop                          ; first instruction of next bundle
```

  A Y may be shared by all FCs whose continuation is identical; in particular
  one shared stub per scratch register serves all P-IBs:
  `Y_r11: call [r14+8]` | next bundle: P-IB on r11 (re-checks fuel, then jumps).

### 7.6 Exports and entry points [V]
Export offsets (kxe §5.6) MUST be bundle-aligned and inside the code section.
Any bundle start is a safe entry point; exports only name them.

### 7.7 Function tables [I]
Function tables (Wasm tables, C function pointer tables, vtables) are ordinary
domain data holding 32-bit code offsets (or full addresses; only the low 32 bits
matter). The Isolator's Wasm tables use 8-byte entries: the code offset, then
the signature id + 1 (0xFFFFFFFF/0 = empty). The kxe FUNCTABLE section (kxe §5.7) initialises them. `call_indirect`
bounds and signature checks are emitted by the Isolator for language semantics;
isolation does not depend on them (§7.3); with `kestrel-iso --native-casts` the
signature check is left out (only an empty entry traps), as C on native systems
behaves (Debian programs, docs/spec/debian.md). Tables MAY grow at run time
(they are data).

---

## 8. Runtime calls (imports), capability by linking

### 8.1 Slot table
- The read-only slot table at window offset 0 holds 8192 code pointers. Slot 0
  = `RETURN`, slot 1 = `TRAP` (`edi` = trap code, never returns), slots 2–15
  reserved, slot `16 + i` = kxe import *i*.
- [R] The loader fills **every** slot: a linked import gets its trampoline, an
  import whose capability is not granted gets a stub returning `-EACCES`
  (`-ENOSYS` for unknown optional imports), unused slots get a stub that kills
  the domain. Re-linking after a consent dialog is one store per slot, done while
  the page is briefly writable to the runtime only (or through a second RW
  mapping of the same memory that is outside every window).
- [V] A runtime call is `call qword ptr [r15 + d]` with `0 ≤ d < 0x10000`,
  `d % 8 == 0`, ending at a bundle boundary. (`jmp [r15+d]` is not allowed in v1.)

### 8.2 Trampoline contract [R]
Every slot target and the yield stub are trusted trampolines that MUST:
1. read the return address from `[rsp]` **once** into a register or private
   memory (another task may overwrite it at any time);
2. switch to the task's **private runtime stack** (TCB offset ≥ 64) *before*
   pushing anything or calling C; record the domain rsp in the TCB;
3. never execute `ret`/`pop` of values from domain memory to resume the domain,
   never restore `r14`, `r15`, flags or any register from domain memory;
4. take `B` from the TCB (or the unforgeable `r15`), never from domain memory;
5. treat argument registers as untrusted values (pointers per §3.3);
6. before resuming: restore callee-saved registers (rbx, rbp, r12–r15) from
   private storage, set `r14`/`r15` from the TCB, zero every other register
   that does not carry a result (rax/rdx, xmm0/xmm1) so no runtime pointer
   leaks, execute `vzeroupper` if runtime code may have used AVX, then
   `jmp` to `B + (ra & 0xFFFFFFE0)` with the domain rsp (+8 for the popped
   return address).
7. The yield stub additionally preserves *all* registers, flags and xmm0–15
   (an FC can occur anywhere) — saved to private memory, not the domain stack.

> **Implementation (KST-85, `runtime/sched/switch.S`):** `k_fuel_yield_stub`
> reads `[rsp]` once into the TCB (`K_TC_RESUME`, `K_TC_DOM_RSP`), computes
> `B + (ra & ~31)` from the TCB's trusted copy of `B`, switches to the TCB's
> private runtime stack (`K_TC_PRIVATE_TOP`) before saving rflags, GPRs,
> xmm0–15, MXCSR and the x87 CW, calls `k_fuel_exhausted()` there, restores
> everything from private memory, reloads `r15` from the TCB and resumes with
> `mov rsp,[r14+K_TC_DOM_RSP]; jmp qword ptr [r14+K_TC_RESUME]` — no register
> is clobbered and no domain memory is read after the single return-address
> read. The scheduler's context-switch frame of a domain task lives on that
> private stack too (every runtime entry from domain code goes through the
> stub). Trampolines for imports (§8.4, loader) must follow the same pattern;
> `k_domain_enter` implements the runtime→domain entry of §8.4.

### 8.3 Return target
Because runtime calls and Y end at bundle boundaries, `ra` is a bundle start
and the masking in 8.2.6 is the identity for honest code; for a racing
attacker it still confines the resume address to the window.

### 8.4 Runtime-initiated calls (entry, callbacks, thread start) [R]
To run domain code (main entry, UI event handler, new thread) the runtime
switches the task to the domain stack in the window, aligns it to 16, pushes
`B + CODE_OFF` (bundle 0, §7.2) as return address, sets `r15 = B`,
`r14 = TCB`, arguments per System V, zeroes all other registers, MXCSR/x87 CW
to defaults, and jumps to `B + CODE_OFF + export_offset`. The domain returns
via P-IB into bundle 0, whose `call [r15]` enters the `RETURN` trampoline, which
resumes the runtime side with rax/rdx/xmm0 as results. [R] The runtime MUST
bound nesting of runtime→domain→runtime calls and charge fuel for each
callback, so G4 also holds across callbacks.

> **Implementation (KST-148, `loader.c` `kld_call_domain`, `trampoline.S`
> `kld_domain_jump`):** from inside a runtime call the loader saves the
> TCB's resume state, lowers `K_TC_PRIVATE_TOP` below its own frame (inner
> runtime calls and yields run further down the private stack), builds the
> domain frame below the caller's (its extras area untouched), checks it lies
> in the task's stack, and enters like the main entry. The RETURN trampoline
> passes rax/xmm0 to `kld_slot_end`, which `longjmp`s back to the innermost
> nested call; `kld_unwind` abandons it instead (the program's `longjmp`).
> Fuel keeps running inside nested code; nesting stops with -ELOOP when less
> than 128 KiB of the private stack remain. The trampolines now also save
> xmm0–7 so imports can take float arguments, and return float results in
> xmm0.

---

## 9. Instruction allowlist

### 9.1 Principle
The decoder (`verifier/x86_decode.c`) is an allowlist: only listed forms
decode; everything else is `KV_DEC_UNSUPPORTED` and the image is rejected.
On top, the verifier applies §4–§7.

### 9.2 Allowed (decoder v1)
- **Integer**: `add or adc sbb and sub xor cmp` (all forms), `test`, `mov`
  (r/m, imm, `movabs` imm64), `movzx movsx movsxd(REX.W)`, `lea`, `xchg`,
  `inc dec not neg`, `mul imul div idiv`, `rol ror rcl rcr shl shr sar`,
  `shld shrd`, `bt bts btr btc` (register forms; immediate forms on memory),
  `bsf bsr lzcnt tzcnt popcnt`, `bswap`, `cbw/cwde/cdqe`, `cwd/cdq/cqo`,
  `setcc`, `cmovcc`, `cmc clc stc`, `crc32`, `movnti`.
- **Atomics**: `lock` with `add or adc sbb and sub xor inc dec not neg xadd
  cmpxchg cmpxchg8b cmpxchg16b bts btr btc(imm)`; `xchg` with memory.
- **Control**: `jmp`/`jcc`/`call` rel8/rel32, `jmp`/`call` r/m64 (the verifier
  restricts them), `ret` (decoded, always rejected), `push`/`pop` (reg, r/m64,
  imm).
- **SSE/SSE2/SSE3/SSSE3/SSE4.1** (legacy encoding, xmm only): moves
  (`movaps movups movapd movupd movss movsd movlps movhps movlpd movhpd
  movhlps movlhps movdqa movdqu movd movq movddup movsldup movshdup lddqu
  movntps movntpd movntdq movntdqa movmskps movmskpd pmovmskb`), arithmetic,
  logic, compare (`cmpps..`, `comis*`, `ucomis*`), conversions (`cvt*`),
  shuffles/unpacks, integer SIMD (`p*` incl. shifts by imm), `pshufb`,
  `palignr`, `pblendvb/blendvps/blendvpd` (implicit xmm0), `round*`, `dpps/dppd`,
  `pextr*/pinsr*`, `insertps/extractps`, `pmovsx*/pmovzx*`, `ptest`, `pcmpgtq`,
  `phminposuw`, `mpsadbw`, `pclmulqdq`.
- **Other**: `nop` (incl. `0F 1F /0` with any prefixes for padding),
  `pause`, `endbr64`, `lfence mfence sfence`, `prefetcht0/t1/t2/nta`,
  `ud2`, `int3`.

**Padding (KST-102).** Bytes that execution falls through -- padding
between two instructions of a function, inside a bundle before a call that
must end at its boundary, before an aligned branch target -- must be `nop`
forms (`90`, `0F 1F /0` with prefixes). `CC` (`int3`) is reserved for two
places: the 29 bytes after bundle 0's `RETURN` landing pad and the fill
after a function's last instruction (after `ret`/`jmp`, never reached). A
producer (Isolator, kestrel-cc's rewriter and assembler) follows this rule;
the verifier does not have to enforce it, because an `int3` that execution
reaches only traps (SIGTRAP ends the domain, §10) and so cannot break
isolation -- it would only turn a padding mistake into a crash.

### 9.3 Notably excluded
`syscall sysenter int int1 into iret hlt in out cli sti` and all
privileged/system instructions; `rdtsc rdtscp rdrand rdseed cpuid` (timing,
non-determinism; use runtime imports); string instructions and `rep`;
`xlat`; `pushf popf sahf lahf std cld`; `enter leave`; far `jmp/call/ret`;
`loop jrcxz`; segment register moves; moffs `mov`; all **x87** and **MMX**;
`maskmovdqu`; `ldmxcsr stmxcsr fxsave fxrstor xsave* xrstor*`; `clflush*`;
`rd/wr{fs,gs}base`; TSX; **VEX/EVEX (AVX, AVX-512)**; `pcmpestr*/pcmpistr*`;
`movbe`; `bt*` with memory operand and register bit offset (addresses up to
±2^60 bytes away); `lock` on non-lockable or register forms; `F2/F3` other than
as mandatory prefix (`rep`, `bnd`, `xacquire`); legacy prefixes after REX;
conflicting prefixes; `66` on branches and push/pop; instructions over 15
bytes.

### 9.4 FP/SIMD state
SSE only. Domain code cannot change MXCSR or the x87 control word, cannot use
AVX upper halves, x87 or MMX state. Consequences: the yield stub and
trampolines need not save YMM upper halves or the x87 stack (they must still
preserve xmm0–15 where §8.2 says so); C `fesetround`/FTZ/DAZ are unavailable in
v1 (open question). AVX support = decoder extension + `xsave`-based stubs.

---

## 10. Traps and faults

### 10.1 Trap sources
| Event | Signal | Origin |
|---|---|---|
| access to guard / unmapped / PROT_NONE window page, write to R or RX page, execute non-X page | SIGSEGV | §3–§5 |
| `ud2` | SIGILL | Isolator-emitted trap (Wasm `unreachable`, failed checks) |
| `int3` | SIGTRAP | breakpoints, padding |
| `div`/`idiv` by zero or overflow | SIGFPE | |
| misaligned SSE access | SIGSEGV (#GP) | |
| `call [r15 + 8]` (slot TRAP) | none (runtime call) | explicit trap with code in `edi` |

### 10.2 Attribution [R]
- All fault signals are handled on a `sigaltstack` (SA_ONSTACK) — never on a
  domain stack (a domain could tamper with the signal frame).
- Every fault signal, SIGSEGV/SIGBUS and the trap signals of §10.1 alike, is
  taken by the scheduler's one handler (KST-106); there is no conversion detour.
- If the faulting `rip` is in `[B, B + 2^32)` of some window, that domain
  faulted: `domain = (rip − region_base) / STRIDE`. The handler rewrites the
  context to resume on the task's private runtime stack in the kill path
  (`SCHED_FAULT_KILL_TASK` in `scheduler.md` §4), marks the domain dead,
  sets `fuel = 0` in every TCB of the domain, never resumes its tasks again,
  and releases its window and resources once no task runs inside it.
- If `rip` is in a runtime trampoline before the stack switch, treat it as a
  domain fault of the TCB's domain (e.g. the `call` pushed onto a guard page).
- Otherwise the fault is in runtime code: see 10.3, else it is a runtime bug
  (panic).

### 10.3 Runtime access to domain memory [R]
Runtime copies from/to windows go through dedicated helpers whose code range
is registered with the fault handler; a fault inside them returns `-EFAULT` to
the caller instead of killing anything (like Linux `copy_from_user`).

---

## 11. Verification procedure (informative, for KST-16)

1. Parse the kxe container (kxe-format.md §6 checks).
2. Pass 1 over code, bundle by bundle, keeping the last ≤ 4 instructions of the
   current bundle: decode (allowlist); reject bundle crossing; check §4 operand
   forms, §6 register writes, §5 rsp writes, §7.3/§7.5 patterns anchored on
   their *last* instruction (look back) plus "every `sub [r14]` is followed by
   `js`"; record bitmaps: instruction start, interior, FC head, Y.
3. Pass 2 over all direct branches: §7.4 target rules; FC `js` targets a Y.
4. Check bundle 0 bytes, exports, code size limits.
5. Accept → loader maps the code RX. Time and memory O(code size).

---

## 12. Verified JIT code installation

(Compatible with ADR-0008 exit criterion 1; not part of v1.) A domain MAY
reserve a **dynamic code region** in its window (kxe MEMORY section,
`dyncode_off/dyncode_size`, ending at or below `CODE_END_MAX`). A runtime import
`kestrel.code.install(dst_off, src_ptr, len)` copies `len` bytes (multiple of
32, bundle-aligned `dst_off` in the region, never previously installed) out of
the window **once**, verifies them with the same rules — direct branches may
target instruction starts of the static code or of already-installed chunks
(the runtime keeps the image-wide start/interior bitmaps), patterns never span
chunks because chunks are bundle-aligned — and maps the pages R+X. Deletion
(NaCl "dyncode delete") replaces chunks by `int3`-filled bundles and is only
safe after every task of the domain passed a yield point. Nothing in v1
prevents this: the slot table is per domain, the fuel rules are local, and the
backward-edge rule uses window addresses, which stay globally ordered when
chunks are added. Function tables are data and can grow.

> **Implementation (KST-220, `runtime/loader/dyncode.c`, `kv_verify_chunk`):**
> the region is a memfd filled with `int3`, mapped R+X at `dyncode_off` and
> RW only in a runtime view outside every window. `kestrel.code.install`
> (`i:iii`: dst window offset, src pointer, len) copies the chunk, verifies
> it (chunks of 64 KiB or more on a helper thread) and writes it; bundles are
> installed once (`-EEXIST`), rejected code returns `-EPERM` and is logged.
> Instead of image-wide bitmaps, a branch out of a chunk must target a
> **bundle start** of verified code (static code, or an installed bundle); a
> backward one (or a fuel check's `js`) must find a fuel check or yield call
> at that bundle start, which the verifier decodes there (verified code never
> changes). A fork child gets a copy of the installed code.

---

## 13. Spectre and other side channels (informative)

- **v1 (bounds bypass)**: memory guards are arithmetic (zero extension,
  window base, guard regions); no bounds-check *branch* exists that
  speculation could skip. Speculative loads stay in the window or guards.
- **Indirect branches**: targets are also computed arithmetically, but the
  CPU *predicts* `jmp rR` from the BTB. A domain can train predictors so that
  another domain's or the runtime's indirect branches speculatively run
  attacker-chosen gadgets (Spectre-BTB, cross-domain poisoning) — no hardware
  isolation exists within one process and privilege level. **Known limitation
  of v1**, as recorded in vision.md. Mitigations (runtime): compile the
  runtime with `-mindirect-branch=thunk -mfunction-return=thunk` (retpolines);
  `lfence` at trampoline entry before argument use; no secrets left in
  registers on return (§8.2.6). Strong isolation for hostile code: process
  compartments (ADR-0008) until hardware support (e.g. per-domain predictor
  contexts) exists.
- **Returns**: domain code has no `ret`, so RSB underflow/poisoning does not
  influence domain returns; runtime returns can still be speculated from
  domain-filled RSB entries (retpoline/`-mfunction-return=thunk` addresses this).
- **Timing**: `rdtsc` is not allowed; the runtime time API MAY coarsen
  timers for untrusted domains.

---

## 14. Versioning

The ABI version is stored in every kxe header (`abi_version`). A verifier
accepts only ABI versions it implements. Any relaxation (new instruction
forms, Segue `gs:` memory form, AVX) increments the ABI version; images built
for an older version remain valid.

## 15. References

- B. Yee et al., *Native Client: A Sandbox for Portable, Untrusted x86 Native Code*, IEEE S&P 2009.
- D. Sehr et al., *Adapting Software Fault Isolation to Contemporary CPU Architectures*, USENIX Security 2010 (NaCl x86-64/ARM).
- G. Morrisett et al., *RockSalt: Better, Faster, Stronger SFI for the x86*, PLDI 2012.
- Z. Yedidia, *Lightweight Fault Isolation: Practical, Efficient, and Secure Software Sandboxing*, ASPLOS 2024, doi:10.1145/3620665.3640408; LFI x86-64 LLVM RFC (discourse.llvm.org, 2025) and https://github.com/zyedidia/lfi.
- E. Johnson et al., *Доверя́й, но проверя́й: SFI safety for native-compiled Wasm* (VeriWasm), NDSS 2021, doi:10.14722/ndss.2021.24078.
- S. Narayan et al., *Segue & ColorGuard: Optimizing SFI Performance and Scalability on Modern Architectures*, ASPLOS 2025, doi:10.1145/3669940.3707249.
- Wasmtime documentation, memory reservation and guard regions (`Config::memory_reservation`, `memory_guard_size`).
- S. Narayan et al., *Swivel: Hardening WebAssembly against Spectre*, USENIX Security 2021.
