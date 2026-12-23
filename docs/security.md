# Security model: defence in depth

Goal: Kestrel must be a **very secure** desktop. Malware must not be able to
spread, persist, or reach data it was not explicitly given. No single
mechanism is trusted to be perfect; every layer assumes the one above failed.

## Layers

| # | Layer | Stops |
|---|---|---|
| 1 | **Verifier** (ADR-0002): only verified code runs; no `syscall`, no escape from linear memory, no jumps into foreign code | Memory-corruption escapes, raw kernel access |
| 2 | **Capabilities, default deny** (ADR-0006): new apps get nothing beyond their own folder and UI; FS, network, clipboard, spawn, devices need a grant | Data theft, network exfiltration, lateral movement |
| 3 | **Per-app file-system views**: an app sees only its own data dir + granted paths; **no app can write program images (`.kxe`) or other apps' folders** | *Spreading*: malware cannot infect other programs |
| 4 | **Installation is a privileged OS action**: only the Kestrel installer (trusted) can add apps, after verification and an explicit user confirmation showing the requested capabilities; nothing auto-runs | Drive-by installs, autorun, persistence |
| 5 | **Immutable, verified system**: the OS lives on a read-only partition checked by dm-verity; A/B updates, signed by the Kestrel release key; Secure Boot chain where the laptop supports it | Rootkits, tampering with the OS |
| 6 | **Hardened runtime process**: the runtime runs as an unprivileged user under a seccomp syscall allowlist, with a tiny privileged init helper for device access; Linux kernel lockdown mode, no loadable modules after boot | A runtime bug becoming a kernel compromise |
| 7 | **Compartments for high-risk software**: programs that run untrusted code at high volume (web browser, media decoders) run in a separate, seccomp-sandboxed Linux process instead of a domain in the shared address space | Spectre-class leaks, JIT engines, huge attack surfaces |
| 8 | **Encryption**: full-disk encryption (LUKS) unlocked at a Win2000-style login | Stolen laptop |
| 9 | **Visibility**: security log ("Ereignisanzeige"), per-app permission overview, crash reports for suspicious faults (repeated guard-page hits are flagged) | Silent misuse |

## Why malware cannot spread

Spreading needs at least one of: modifying other executables, installing new
programs, autostart entries, or reaching other machines/files. In Kestrel:
executables are write-protected for all apps (layer 3); installation needs the
trusted installer + user consent (layer 4); autostart is a capability that
only the user can grant in the control panel; network access is per-app and
default-deny (layer 2); and even a fully compromised app cannot escape its
domain (layer 1) or modify the OS (layer 5).

## Known limits (honest list)

- Spectre: code in the same address space can, in theory, leak secrets via
  speculative execution. Mitigated by compartments (layer 7) for the riskiest
  software, speculation barriers at domain switches, and keeping secrets (keys,
  passwords) in a separate key-store compartment.
- The verifier, runtime and Linux kernel are trusted; bugs there are critical.
  Mitigation: small size, tests, fuzzing, sanitizers, external review.
- Social engineering ("please grant full disk access") cannot be fully
  prevented; consent dialogs must be clear and rare.
