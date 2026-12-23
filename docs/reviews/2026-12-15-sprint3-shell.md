# Review: Sprint 3, increment 2 — shell in the desktop

Date: 2026-12-15 · Status: **waiting for review**

## How to try (`make run`, fullscreen)
1. Start ▸ Programs ▸ Kestrel Shell. A "Kestrel Shell" window opens.
2. Type `run hello` + Enter → `ksh: hello: exit status 7` (a program ran as an isolated app).
3. Type `crash@div` + Enter → the program is killed by a division fault; shell and desktop keep running.
4. Start ▸ Programs ▸ hello / crash starts a program directly.
5. Other commands: `help`, `ls`, `perms`, `cat.kxe < file`, `echo.kxe text | upper`.

## Acceptance: one "works" from you accepts these 17 items in Review
Loader, crash isolation, runtime API with permissions, console mode, verifier rules and tests,
`.kxe` reader, verify-once cache, security fix, domain tasks, Wasm reader, emitter, translator,
shell, shell window, isolator fixes, program arguments, crash-signal handling.

## Known gaps
- The fake "readme.txt - Notes" window is still only a drawing (real Notepad is parked, KST-19/93/94).
- Shell window: no copy/paste, no blinking caret. Shell: no `&`, `2>`, variables (KST-107).
