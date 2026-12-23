# ADR-0004: Runtime implemented in C17 with no external build dependencies

- Status: accepted
- Date: 2026-12-15

## Decision
The runtime, isolator and verifier are written in **C17 (GNU extensions allowed)**
plus small amounts of x86-64 assembly, built with `gcc` and `make`. Third-party
libraries are only loaded at run time through `dlopen` with locally declared
prototypes (e.g. `libX11.so.6` in hosted mode), so the tree builds on a bare
system without `-dev` packages. Python 3 is allowed for build-time tools.

Quality rules: `-Wall -Wextra -Werror`, AddressSanitizer + UBSan test builds,
unit tests for every module, fuzzing for parsers and the verifier.

## Consequences
- Matches the project's "C" identity and keeps the bootstrap trivial.
- The runtime's own memory safety relies on discipline, tests and sanitizers.
