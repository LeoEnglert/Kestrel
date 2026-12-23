# ADR-0006: Per-program capabilities (FS, network, devices, ...)

- Status: accepted
- Date: 2026-12-15

## Context
Programs should be configurable in what they may see and do: which parts of the
file system, network access, clipboard, other apps' windows, devices, etc.
Images may come from the Isolator or from any other (trusted or untrusted)
compiler.

## Decision
- Every `.kxe` image carries a **manifest** of *requested* capabilities, e.g.
  `fs:read:/home/user/Documents`, `fs:write:$APPDATA`, `net:connect:*:443`,
  `net:listen:8080`, `ui:windows`, `clipboard:read`, `spawn`, `time`, `audio`.
  The Isolator (or `kestrel-pack`) writes the manifest from a config file.
- The **user/administrator policy** (system policy store + per-app settings
  dialog, like a Win2000 "Properties → Security" tab) decides what is
  *granted*; the effective set is `requested ∩ granted`.
- **Enforcement is in the trusted runtime, never in the Isolator**:
  1. *Capability by linking*: an app can reach the OS only through its import
     table (ADR-0002). The loader fills import slots only for APIs whose
     capability is granted; others point to a stub that returns `EACCES`.
  2. *Fine-grained checks* inside the runtime API for path- or host-scoped
     capabilities (each domain has its own file-system view rooted at its
     granted paths, like a per-app `chroot`, and a network policy).
- Capabilities can be granted at run time via a consent dialog
  ("curl wants to connect to example.com:443 – Allow / Deny / Always").
- An optional **signature** on the image identifies the publisher, so policy
  can say "trust apps signed by X with capability Y". Signatures never replace
  verification.

## Consequences
- An isolated program cannot bypass its permissions even if the Isolator or
  compiler that produced it is malicious: it physically has no code path to
  ungranted services.
- The runtime API must be designed around handles (file, socket, window) that
  are only obtainable through checked entry points.
