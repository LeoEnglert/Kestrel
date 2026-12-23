# Review: Sprint 2, core increment — Verifier, Isolator, security fix

Date: 2026-12-15 · Status: **waiting for review**

Nothing to click this time: this increment is the OS core. All 25 test
programs pass, also with memory-error checking (ASan/UBSan).

## What you can accept
| Story | Result | Evidence |
|---|---|---|
| KST-85 security fix | The yield routine of isolated code no longer trusts the program's memory | Adversarial test: another task overwrites a task's stack; no escape |
| KST-86 domain tasks | A program's tasks run on program memory; one fault ends the whole program | Scheduler tests |
| KST-16 Verifier | 23 rules, rejects with offset and rule id | 26 valid images accepted, 101 attacks rejected (≥2 per rule) |
| KST-17 fuzzing | ~376,000 mutated/random images, no crash, no random image accepted | Opt-in long run: `KV_FUZZ_ITERS=1000000` |
| KST-42 `.kxe` reader | Strict, 200,000 mutated files | Tests |
| KST-100 verify-once cache | SHA-256 record per verified image, tamper-evident store | Tests |
| KST-22/87/23 Isolator | Wasm → native `.kxe`; the generated code passes the Verifier and runs natively on the host | Loop module + 133 operator checks give correct results |

## How to try
```sh
make -C isolator && ./build/kestrel-iso -v module.wasm -o module.kxe
python3 tools/isolator/wasmgen.py   # builds the test modules
```

## Not yet working
- Programs cannot be started from the desktop or a shell yet: the loader (KST-24) and the return path into the OS (KST-101) are next.
- The Isolator produces correct but large code (no register allocation yet).
- Wasm features missing: SIMD, reference types, imported memory/globals.

## Measured sizes
Verifier total (decoder, rules, `.kxe` reader, cache): 2,439 lines of the 5,000-line goal.
