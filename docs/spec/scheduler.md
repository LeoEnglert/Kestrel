# Scheduler specification (KST-5, KST-6, KST-7)

Status: implemented for one worker thread (Sprint 1). Code: `runtime/sched/`,
tests: `tests/sched/`. Public API: `runtime/sched/sched.h`; DCB layout:
`runtime/sched/dcb.h`. Rationale: ADR-0002 and ADR-0003.

## 1. Model

- A **scheduler** (`sched_t`) is driven by one OS thread, the *worker*, which
  calls `sched_run()`. There is no hidden global scheduler; per worker thread
  there are two thread-local pointers (current scheduler, current task).
- A **task** is a stackful coroutine with its own mmap'ed stack. It runs until
  it yields (`k_yield`), blocks (sleep, wait queue, channel, fd) or exits.
- The run loop works in **batches**: every task that is runnable at the start
  of a batch runs once; tasks woken meanwhile go to the next batch. After each
  batch, expired timers are fired, and if any task waits on an fd, epoll is
  polled without blocking at most once per millisecond.
- When nothing is runnable the worker blocks in `epoll_pwait2` with the next
  timer deadline as timeout (ns precision; falls back to `epoll_wait`). An idle
  desktop therefore uses no CPU (test: 200 ms sleep costs ~0.1 ms CPU).
- Other threads talk to a scheduler only through `sched_post` (callback run on
  the worker), `sched_wake` and `sched_stop`. These use a mutex-protected queue,
  atomics and an eventfd in the epoll set; the eventfd is written only if the
  worker is idle (Dekker-style `idle`/`remote_pending` flags, seq_cst).

## 2. Context switch ABI (`switch.S`)

`void k_ctx_switch(void **save_sp, void *load_sp)` saves the System V
callee-saved state on the current stack and stores rsp; then loads the other
rsp and pops the same frame:

| offset from saved sp | content |
|---|---|
| +0  | MXCSR (u32), +4 x87 control word (u16) |
| +8  | r15 |
| +16 | r14 (DCB pointer of isolated code) |
| +24 | r13 |
| +32 | r12 |
| +40 | rbx |
| +48 | rbp |
| +56 | return address |

A new task's stack is pre-built with this frame: return address
`k_ctx_trampoline`, r12 = task, r13 = C entry, all at `stack_top - 8` so the
trampoline starts 16-byte aligned. The trampoline marks the end of the call
chain for unwinders (`.cfi_undefined rip`).

Switches always go task -> scheduler context -> task (like Go's g0). This keeps
exit simple (a dead task's stack is released on the scheduler stack) and costs
one extra raw switch per yield.

**ASan**: when `__SANITIZE_ADDRESS__` is defined every switch is wrapped in
`__sanitizer_start_switch_fiber` / `__sanitizer_finish_switch_fiber`; an exiting
task passes `NULL` so its fake stack is freed. Stacks are unpoisoned before
reuse or unmap (a dead task leaves redzones poisoned).

**CET**: the switch is not shadow-stack compatible; `switch.S` carries no GNU
property note, so the linked binary is not marked SHSTK-capable.

## 3. Stacks

- `mmap(PROT_READ|PROT_WRITE, MAP_NORESERVE|MAP_STACK)` of `guard + size`,
  then `mprotect(PROT_NONE)` on the lowest `guard` bytes. Pages are committed on
  first touch, so the 256 KiB default costs only what is used.
- Defaults: 256 KiB stack, 16 KiB guard, pool of 64 released default-size
  stacks per scheduler (`sched_config`). Per-task size via `sched_spawn_ex`.
- Pooled stacks keep their committed pages (no `madvise`); see gaps.

## 4. Faults (`fault.c`)

A process-wide handler for SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGTRAP
(installed once, `SA_ONSTACK`; the trap signals since KST-106) runs on a
64 KiB sigaltstack installed by every worker for the duration of `sched_run`.
For a fault on a worker while a task runs it classifies:

- `SCHED_FAULT_STACK_OVERFLOW`: address in the task's guard, or up to 1 MiB
  below it while rsp is near the stack bottom;
- `SCHED_FAULT_TRAP`: SIGILL (`ud2`, a Wasm `unreachable` or failed check),
  SIGFPE (division), SIGTRAP (`int3`, code padding); `addr` is the pc;
- `SCHED_FAULT_ACCESS`: anything else.

It calls the hook set with `sched_on_fault` (async-signal-safe context) and acts:

- `DEFAULT`: overflow -> panic; access or trap -> re-install the previous handler
  (ASan's or `SIG_DFL`) and return, so the fault repeats and is reported there
  (a trap in runtime code is a runtime bug);
- `PANIC`: writes `*** KESTREL PANIC: task 'NAME' (id N) stack overflow: ...`
  with `write(2)` and `abort()`s;
- `KILL_TASK`: **the domain-kill path**. The handler rewrites the signal
  context (rip = `fault_kill_entry`, rsp = top of the dead task's private
  stack, rdi = task) and returns; the task then finishes like `sched_exit()`
  with status `-EFAULT` (visible through `sched_join`). For a task with a
  domain (`fi->domain`) the scheduler additionally calls `sched_domain_kill()`:
  every other task of the domain ends with `-EFAULT` at its next dispatch
  (blocked ones are woken for that, every TCB's fuel is set to 0) and nothing
  of it runs again. Other tasks continue. Releasing the window is the
  loader's job (`sched_domain_destroy` once all tasks are reaped).

## 5. Timers, wait queues, channels, fds

- **Timers**: a binary min-heap of tasks keyed by (deadline, sequence) — FIFO
  for equal deadlines. `sched_sleep_ms/ns/until` and every `timeout_ms` use it.
- **Blocking protocol**: a blocking call links a waiter record *on its own
  stack* into the object's queue and parks (`task_park(t, deadline)`); a waker
  pops records, skips stale ones (task no longer `BLOCKED`: timed out or woken
  by another select case), stores the result and unparks. After resuming the
  waiter unlinks itself if still linked. No allocation per wait.
- **Wait queues** (`sched_waitq`): condition variables for tasks.
- **Channels** follow Go: unbuffered = rendezvous with direct hand-off;
  buffered = ring; close wakes everyone, buffered data can still be received,
  then `-EPIPE` with zeroed output; send on closed = `-EPIPE` (Go panics).
  `try_*` never block and work outside tasks; `*_timeout` variants; `select`
  over any number of send/recv cases with rotating start for fairness.
- **fds**: `sched_wait_fd` registers the fd level-triggered with the union of
  its waiters' events and removes it when the last waiter leaves (so closing
  afterwards is safe). Several tasks may wait on one fd.

## 6. Fuel (KST-7)

`r14` points to a TCB that begins with `k_dcb_hdr` (64 bytes visible to
domain code, `tp` at offset 32 since KST-86; full layout in `docs/spec/isolation-abi.md`):

| offset | field | who writes |
|---|---|---|
| 0  | `i64 fuel` | isolated code (`sub qword [r14+0],1`), scheduler refills |
| 8  | `fuel_yield` = `&k_fuel_yield_stub` | runtime |
| 16 | `fuel_quantum` (0 = scheduler default 100000) | runtime |
| 24 | `fuel_yields` statistics | runtime |
| 32 | `tp`: thread pointer, a window offset set by the loader for the domain (`sched_task_set_tp`, import `kestrel.thread.set_tp`); domain code reads it with `mov r64, qword [r14+32]` (replaces `fs:`-relative TLS) | runtime (read-only for the domain) |
| 40..63 | reserved | — |

Call-site pattern and the stub contract are documented in `dcb.h`. Since
KST-85 the TCB (`k_tcb`, dcb.h) carries runtime-private fields at offsets ≥ 64
(domain, private runtime stack top, saved domain rsp, trusted copy of `B`). The
stub reads the return address from the domain stack exactly once, switches to
the private runtime stack before saving anything, saves rflags, all GPRs,
xmm0-15, MXCSR and the x87 CW there, establishes the C ABI (16-byte alignment,
DF=0, default MXCSR/x87 CW) and calls `k_fuel_exhausted(dcb)`, which yields; it
restores everything from private memory and resumes at `B + (ra & ~31)` with
`jmp [r14+K_TC_RESUME]` (unmasked when the TCB has no window: trusted code).
Nothing a task writes to the yielded task's stack can therefore reach the
runtime (tests/sched/test_sched_domain.c). The dispatcher refills `fuel` to the
quantum each time a task with a TCB is scheduled (fuel = per time slice, which
makes the policy fair round-robin). Constraints on isolated code: no red zone,
SSE only (upper ymm/zmm halves are not preserved), empty x87 stack at fuel
checks. Test: a hand-written assembly loop with the fuel pattern and canaries in
every register runs alongside normal tasks; the others finish, timers fire,
and no register is corrupted (mutation-tested against a stub that drops an
xmm restore).

## 7. Watchdog

With `sched_config.watchdog_ms > 0` a thread samples, every `watchdog_ms/4`, a
switch sequence counter the worker bumps on every switch (plus the published
current task). If it has not moved for `watchdog_ms` while a task runs, the
`sched_on_watchdog` hook is called once per stall (default: `K_WARN` with the
task name). `wd_lock` guarantees the task is not freed while the watchdog reads
its name. Future: the hook can request preemption of isolated code by storing
0 into the domain's `fuel` (next check yields) or start a domain kill.

## 7b. Domains (KST-85, KST-86)

- `sched_domain_create(s, window_base)`: the scheduler's record of one
  isolated image's window (4 GiB-aligned base `B`, mapped by the loader).
- `sched_spawn_domain*()`: starts a task of the domain on a loader-provided
  stack inside the window. The scheduler allocates the TCB (outside every
  window), fills entry/arg/domain rsp/base and runs `k_domain_enter` (§8.4 of
  the isolation ABI): zeroes the GPRs, sets `r15 = B`, `r14 = TCB`, `rdi = arg`,
  default MXCSR/x87 CW, switches to the domain stack and jumps to the entry
  (a bundle start). The loader's return address `B + CODE_OFF` sits at the
  domain rsp; the RETURN trampoline that consumes it is not built yet, so a
  domain task currently ends only through the kill path.
- Invariant: domain code never reaches scheduler C code except through the
  fuel stub (and, later, import trampolines with the same contract), so the
  context-switch frame of a domain task is always on its private runtime
  stack, never in the window.
- Faults of a domain task kill the domain (§4).

## 8. M:N plan (not implemented yet)

1. **Workers**: N threads, each with its own scheduler context stack
   (`main_sp`), sigaltstack, TLS current-task pointer and a local run queue
   (bounded ring + overflow list); idle workers steal half of a victim's queue
   (Go/Tokio style). A global injection queue receives tasks from `sched_post`
   and other threads; each worker has its own eventfd for targeted wakeups.
2. **One epoll + one timer heap** shared, owned by whichever worker goes idle
   first (a "poller" token), or per-worker timer heaps with deadline stealing.
3. **Task state** becomes an atomic word; park/unpark use the "unpark before
   park" protocol (a wakeup that races with the switch-out is recorded and the
   task is re-queued by the worker after `k_ctx_switch` returns — the switch to
   the scheduler context is what makes this safe, which is why switches already
   go through it).
4. **Wait queues and channels** get a small spinlock each (held only while
   linking/unlinking waiters, never across a switch). `sched_wait` gains a
   variant that atomically releases a caller lock (condition-variable style);
   spurious wakeups are already allowed by the API.
5. **TLS**: a task may resume on another worker, so code must not cache TLS
   addresses across a switch. The scheduler already reads TLS only through the
   `noinline` accessors `sched__tls_task/sched__tls_sched`; app code never sees
   TLS (domains get per-task state via `r14`).
6. **Fuel / DCB**: with tasks of one domain running in parallel, a single
   `fuel` word in a per-domain DCB is shared. Plan: `r14` points to a per-task
   control block that starts with `k_dcb_hdr` and holds a pointer to (or copy
   of) the domain's import/function tables. To be agreed with the isolation
   ABI (`docs/spec/isolation-abi.md`).
7. **Stack pools**: per-worker caches over a global pool.
8. **ASan**: the main-stack bounds become per worker.

## 9. Measured performance (gcc 15, -O2, this dev machine)

| benchmark | result |
|---|---|
| raw `k_ctx_switch` | ~14.5 ns/switch |
| `k_yield` task -> scheduler -> task | ~35 ns/yield (~17.6 ns per switch) |
| unbuffered channel round trip | ~134 ns |
| spawn + run + exit, pooled stacks | ~330 ns/task |
| spawn + run + exit, 1000 concurrent (fresh mmaps) | ~14.5 µs/task |

Run `build/tests/sched/test_sched_bench` and read its stderr.

## 10. Known gaps

- Fresh stacks cost 3 syscalls (mmap, mprotect, munmap): bursts above the pool
  size are slow. Options: slab mapping of many stacks, larger pool,
  `MADV_FREE` of pooled stacks' cold pages.
- Pooled stacks keep committed memory.
- Fault messages in the handler print no backtrace (not async-signal-safe).
- The fuel stub does not preserve AVX upper halves / x87 register stack (needs
  `xsave` if the isolation ABI ever allows AVX).
- `sched_wait_fd` does an `epoll_ctl` ADD/DEL per wait for a single waiter;
  persistent registration with lazy removal would halve the syscalls.
- No generic timer callbacks (only task sleeps/timeouts) yet.
