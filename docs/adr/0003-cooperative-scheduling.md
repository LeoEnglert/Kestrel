# ADR-0003: Cooperative scheduling with isolator-inserted yield points

- Status: accepted
- Date: 2026-12-15

## Context
Programs should give the CPU back themselves, like goroutines. Purely voluntary
yielding (Windows 3.x, classic Mac OS) lets one bad loop freeze the system.

## Decision
- Every app thread is a **task** (coroutine) with its own stack, scheduled by the
  runtime's M:N scheduler (initially 1 worker thread; more workers later).
- Tasks yield explicitly (`k_yield()`), implicitly when blocking (I/O, `sleep`,
  channel receive, waiting for UI events), and **automatically** at
  isolator-inserted fuel checks at function entries and loop back-edges.
- Fuel is per-task; when it runs out the task yields and is refilled.
- A watchdog thread detects a task that does not yield for a long time (which
  can only happen through a runtime bug, since verified code always has fuel
  checks) and reports it.

## Consequences
- No signals or timer interrupts needed for preemption; context switches are
  cheap user-space register swaps.
- With more than one worker thread, apps with shared memory between tasks see
  real parallelism; this is safe for isolation (domains still cannot escape)
  but apps need normal synchronisation internally.
