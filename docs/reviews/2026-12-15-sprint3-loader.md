# Review: Sprint 3, increment 1 — programs run as isolated apps

Date: 2026-12-15 · Status: **waiting for review**

A verified program now starts, runs as an isolated app inside the runtime and
ends on its own; a crashing program is killed while the others keep running.

## How to try (no GUI needed)
```sh
cd ~/Desktop/project && make -s && make -s -C isolator
./build/kestrel-iso tests/loader/data/hello.wasm -o /tmp/hello.kxe
./build/kestrel-iso tests/loader/data/crash.wasm -o /tmp/crash.kxe
build/kestrel --console --run /tmp/hello.kxe --run /tmp/crash.kxe@trap
```
Expected: `hello from a Kestrel domain`, `hello.kxe: exited with code 7`,
`crash.kxe@trap: killed with code -14`.

## Acceptance checklist
- [ ] KST-24/101: program loads after verification and returns to the OS
- [ ] KST-25: the crashing program is killed, the other keeps running
- [ ] KST-26/43: programs get only the permissions granted (`--perms`, `docs/spec/runtime-api.md`)
- [ ] KST-96: console mode `build/kestrel --console`

## Known gaps
- File access is blocking; one task per program.
- Two code generator bugs (KST-104) and no program arguments yet (KST-105).
- No shell yet (KST-97); programs cannot be started from the GUI.
