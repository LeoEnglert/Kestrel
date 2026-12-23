# Architecture overview

See the ADRs in `docs/adr` for rationale. This page shows how the parts fit.

## Process model
One Linux process. Inside it:

| Component | Trusted? | Role |
|---|---|---|
| `runtime/core` | yes | logging, panic, allocation helpers |
| `runtime/sched` | yes | tasks (coroutines), context switch, timers, wait queues |
| `runtime/platform` | yes | display + input: X11 (hosted) or DRM/KMS + evdev |
| `runtime/gfx` | yes | software rendering, fonts, Win2000 theme |
| `runtime/wm` | yes | windows, z-order, focus, desktop, taskbar, Start menu |
| `runtime/ui` | yes | widgets, markup loader, event dispatch to app handlers |
| `verifier` | **yes – the security boundary** | checks `.kxe` images |
| loader / domains | yes | maps verified images, creates domain memory, kills faulting domains |
| `isolator` | no | translates Wasm/IR/objects into `.kxe` |
| apps | no | run as domains |

## Main loop
The runtime's worker thread runs the scheduler. The platform backend runs as a
task that turns host events into Kestrel input events; the compositor task
redraws damaged regions at most once per frame and presents the framebuffer.
App tasks are ordinary tasks belonging to a domain.

## Domain lifecycle
1. Loader reads `.kxe`, verifier checks the code section.
2. Loader reserves linear memory (4 GiB + guard), copies data segments, maps
   code read+exec, builds the domain control block (`r14`).
3. A task is created at the image entry point with `r14`/`r15` set.
4. On a fault inside domain code (SIGSEGV/SIGFPE on a guard page or trap), the
   signal handler identifies the domain from the faulting PC and marks it dead;
   all its tasks are removed and its memory and windows are released.
