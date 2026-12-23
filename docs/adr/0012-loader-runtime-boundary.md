# ADR-0012: The loader owns windows, trampolines and fault containment

- Status: accepted
- Date: 2026-12-15

## Context
The Isolation ABI (docs/spec/isolation-abi.md) fixes what domain code may do
and what the runtime must guarantee (rules [R]): windows with guards, a
read-only slot table, trampolines that never trust domain memory, fault
attribution. The scheduler (runtime/sched) provides tasks, fuel and a kill path
for SIGSEGV/SIGBUS in tasks; it knows nothing about images, windows or
imports. Something has to be the trusted runtime side of the ABI.

## Decision
1. **One module is the ABI's runtime side**: `runtime/loader/`. It reserves
   the address space for all windows once per process (`PROT_NONE`,
   `MAP_NORESERVE`, 64 windows at 8 GiB stride, so guards can never be mapped
   by anyone), maps a verified image into a window exactly per §3.2, fills
   the slot table, links imports and starts domain tasks. Nothing outside
   `runtime/loader/` maps anything into a window.
2. **All slot targets are one trampoline** (`trampoline.S`): per slot a
   16-byte entry that loads the slot number and jumps to common code, which
   reads the return address once, switches to the TCB's private runtime
   stack before pushing anything, calls C there, and resumes the domain from
   private memory only. The RETURN slot (0) ends the task with rax as the
   exit code; the TRAP slot (1) and every unused slot kill the domain.
3. **Faults**: the scheduler's SIGSEGV/SIGBUS path does the killing; the
   loader's hook attributes a fault to the current task's domain only when
   the faulting pc is in that window or in a trampoline, so a loader bug is
   never blamed on a program. *(Amended by KST-106: the scheduler's handler now
   takes SIGILL/SIGFPE/SIGTRAP (ud2, division, int3) as well and reports them
   as `SCHED_FAULT_TRAP`; the loader's probe-page detour is gone.)* Everything
   else chains to the previous handler.
4. **Domains end through their reaper**: the loader starts one runtime task
   per domain start that joins the domain task, closes the domain's files and
   releases the window (back to PROT_NONE), so a released window can never be
   reused by anything else, not even by an `mmap(NULL, ...)`.
5. **Capability by linking** (ADR-0006) is implemented in the loader's import
   table (`kapi.c`): an import is linked only when its capability is
   granted; calls to unlinked imports return `-EACCES`, unknown optional
   imports `-ENOSYS`. The per-domain file-system view (granted roots only,
   `..` rejected, symlinks resolved) lives in the same module.

## Consequences
- Scheduler and loader stay independent: the scheduler never reads an image,
  the loader never schedules by itself.
- A domain can only end through the loader (RETURN, TRAP, fault); the
  scheduler's `sched_join` reports 0 for RETURN/TRAP and -EFAULT for a
  fault; the loader's domain record carries the exit code and the state.
- The loader is trusted code: its size is kept small and its trampolines and
  fault paths are covered by tests/loader.
