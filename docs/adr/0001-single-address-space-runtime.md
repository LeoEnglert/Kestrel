# ADR-0001: Single-address-space runtime on top of Linux

- Status: accepted
- Date: 2026-12-15

## Context
The OS should have no system calls for applications and treat OS services as
plain function calls, while reusing Linux for drivers (GPU, input, storage,
network, power management) so it can be used on real laptops.

## Decision
Kestrel is **one Linux userspace process** (the *runtime*). In installed form it
runs as PID 1 (or is started directly by a minimal init) and owns the display
through DRM/KMS and input through evdev. All applications are loaded *into*
this process as verified native code modules ("domains"). Applications never
execute `syscall`; they call runtime entry points through an import table.
The runtime itself uses Linux syscalls internally.

During development the runtime also runs *hosted* inside an X11 window. The
only difference is the platform backend (`runtime/platform/x11` vs `drm`).

## Consequences
- OS calls cost a function call plus argument validation (nanoseconds).
- Drivers, filesystems, networking come from Linux for free.
- Protection between apps is purely software-enforced (ADR-0002); hardware
  protection only separates "Kestrel" from the Linux kernel.
- A bug in the runtime (trusted code) crashes everything: the runtime must be
  written carefully, tested and fuzzed, and kept as small as practical.
- Spectre-class leaks between domains are possible (documented risk).

## Alternatives considered
- **Own kernel from scratch**: years of driver work before it runs on the laptop.
- **Run apps in ring 0 (kernel module)**: harder to debug, no benefit over a
  userspace runtime because Linux still provides drivers.
- **One Linux process per app**: conventional, but requires syscalls/IPC,
  contradicting the core idea.
