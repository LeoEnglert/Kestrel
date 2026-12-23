# ADR-0002: Isolation by ahead-of-time rewriting (Isolator) and verification (Verifier)

- Status: accepted
- Date: 2026-12-15

## Context
All apps share one address space and run without hardware protection. They must
still be unable to read/write memory of the runtime or other apps, jump into
foreign code, execute `syscall`, or monopolise the CPU. The owner wants no VM
and no interpreter: programs run as **native machine code**, as if produced by a
trusted compiler. Programs written in any language should be supported.

## Decision
1. **Isolator** (untrusted): an ahead-of-time translator that turns program code
   into a *Kestrel isolated image* (`.kxe`) of native x86-64 machine code that
   follows the **Software Fault Isolation (SFI) conventions** in
   `docs/spec/isolation-abi.md`. Nothing is interpreted or JIT-compiled at run
   time; the output is ordinary machine code, executed directly by the CPU.
2. **Verifier** (trusted, small): checks every image at load time against the
   SFI conventions by disassembling it completely. Only images that pass are
   mapped executable. **Trust lives in the verifier, not in any compiler.**
   Therefore no compiler certificates are needed: an image from any toolchain
   is accepted iff it verifies. Signatures may later identify the *author*, never
   establish safety.
3. **Isolator inputs**, in order of delivery:
   - a. **WebAssembly modules** (wasm32, later memory64) as a portable
     intermediate format that clang, rustc, zig, etc. already emit. Wasm is used
     only as a *transport format for the compiler's output*, never executed by a
     VM.
   - b. Output of Kestrel's own C compiler (shipped with the OS, used by the IDE).
   - c. *Research track*: rewriting x86-64 **ELF relocatable objects** (`.o`).
     Relocations disambiguate code from data, which makes static rewriting of
     compiled Linux code feasible in a way that rewriting final executables is
     not. Arbitrary stripped Linux executables are out of scope: disassembling
     them is undecidable in general.

### Core SFI conventions (normative details in the spec)
- **Linear memory**: each domain owns one contiguous region, 4 GiB addressable
  plus guard pages. `r15` holds its base and is never written by app code.
  Every data access has the form `[r15 + zero-extended-32-bit-index + disp]`,
  so it cannot leave the region; overruns hit guard pages and trap.
- **Context register**: `r14` points to the domain's control block (fuel
  counter, import table, function table). Never written by app code.
- **Stacks**: native stacks managed by the runtime, outside linear memory, only
  addressed via `rsp` with verified constant offsets; guard page below.
- **Control flow**: direct branches only to verified instruction boundaries
  inside the image; indirect calls only through the bounds- and type-checked
  function table; runtime services only via `call [r14 + import_slot]`.
- **Forbidden**: `syscall`, `sysenter`, `int`, privileged/IO instructions,
  segment overrides, writes to `r14`/`r15`, self-modifying code (W^X).
- **Yield points**: the isolator inserts `sub qword [r14+FUEL],1 ; js yield`
  at function entries and loop back-edges (ADR-0003). The verifier checks every
  loop has one.

## Consequences
- The verifier is the security boundary: it must be minimal, exhaustively
  tested, fuzzed, and ideally formally specified.
- SFI costs roughly 5–20 % performance versus unrestricted native code.
- wasm32 limits a single app to 4 GiB of heap (acceptable; memory64 later).
- Faults (guard page hits, failed checks) kill only the faulting domain.

## Alternatives considered
- **Trust a signing compiler** (certificate = safe): a leaked key or compiler
  bug compromises the whole system; rejected as the *basis* of safety.
- **Memory-safe language only**: cannot compile existing C software (curl...).
- **Interpreter / JIT VM**: rejected by product owner; slower.
- **Rewriting arbitrary ELF executables**: unsound in general (see 3c).
