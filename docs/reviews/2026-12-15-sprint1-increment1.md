# Review: Sprint 1, increment 1 — hosted Win2000 desktop, scheduler, isolation spec

Date: 2026-12-15 · Reviewer: product owner · Status: **waiting for review**

## What changed
- **Desktop (KST-8…13, KST-54)**: Windows 2000 classic desktop in a window on
  your Linux: draggable/resizable windows, focus and z-order, minimise /
  maximise / close, taskbar with Start button and clock, Start menu (stub),
  our own pixel font (ASCII + Latin-1 + €), German keyboard incl. AltGr and dead keys.
- **Scheduler (KST-5…7)**: coroutine tasks (~15 ns per switch), timers,
  channels, waiting on files/sockets, automatic yield for isolated code,
  watchdog, per-task crash isolation. *Not yet visible on the desktop*; it
  drives the desktop from Sprint 2 on.
- **Isolation (KST-14, KST-15)**: normative SFI spec, `.kxe` format, ADR-0007
  (scheme) and ADR-0009 (isolator inputs), x86-64 decoder for the verifier.

## How to try it
```sh
cd ~/Desktop/project
make run                       # desktop in a window
build/kestrel --window        # in a window instead of fullscreen
build/kestrel --kbd us         # US layout instead of German
```
Things to try:
1. Drag "Welcome to Kestrel" by its title bar; resize it at a border.
2. Click between windows (title bar colour shows the active one).
3. Minimise a window, bring it back from the taskbar.
4. Double-click a title bar to maximise/restore.
5. Click into "Type here" and type: `Grüße @€ {[]} \~| é ô` (AltGr, dead keys).
6. `Alt+Tab`, `Alt+F4`, `Strg+Esc` / Win key for the Start menu.
7. Start → "Shut Down..." quits.

## Screenshots
| | |
|---|---|
| ![Desktop](img/00-desktop.png) | ![Start menu](img/01-start-menu.png) |
| ![Drag, focus, minimise](img/02-drag-focus-minimise.png) | ![German typing](img/03-typing-de.png) |

## Acceptance checklist
- [ ] Looks and feels like Windows 2000 classic
- [ ] Windows: move, resize, focus, minimise, maximise, close
- [ ] Taskbar buttons and clock (24 h)
- [ ] German keyboard: umlauts, AltGr characters, dead keys
- [ ] Idle CPU ~0 %

## Known gaps (already on the backlog)
Start menu is a stub (KST-21); no system menu on the window icon; cursor
does not change shape over borders; the demo windows are hard-coded (real
widgets/markup in Sprint 2: KST-19, KST-20); keyboard layouts are built-in
tables (libxkbcommon later, KST-55).

## Decisions needing your input (with my recommendation)
1. **Overhead budget**: the sandbox is expected to cost ~8–15 % on pure
   computation (to be measured, E16). *Recommend: accept; optimise later via
   Segue (KST-91) and host-CPU targeting (KST-58).*
2. **AVX**: isolated apps are SSE-only in v1. *Recommend: add AVX2 after
   the first ports work (KST-89).*
3. **Floating-point rounding modes**: apps cannot change them directly in
   v1; a runtime call will provide it (KST-90). *Recommend: accept.*
4. **Fuel counter in memory vs. register**: memory now, benchmark later. *Recommend: accept.*

## Found during the sprint
The isolation spec revealed that the scheduler's yield stub must not keep
saved registers on a stack the app can write (KST-85). Nothing can exploit it
today (no untrusted code loads yet); it is the first item of Sprint 2.
