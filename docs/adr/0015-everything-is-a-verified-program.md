# ADR-0015: Everything Kestrel offers is a verified program

- Status: accepted (supersedes ADR-0013)
- Date: 2026-12-15

## Context
The shell and Notes were built into the trusted runtime (ADR-0013). The PO
decided: every program the OS offers must be a verified program like any
other, no exceptions (only the browser may be one for a while).

## Decision
1. **C SDK** (`sdk/`): clang `--target=wasm32 -mcpu=mvp`, a small libc
   (`sdk/libc`), `kestrel.h` (runtime API) and `ui.h` (windows).
   `programs/NAME/*.c` builds to `build/programs/NAME.kxe` through the
   isolator; the verifier checks every program when it is loaded.
2. **The shell is `shell.kxe`.** The "Kestrel Shell" window is only a
   terminal (like conhost): it starts the shell program with pipes. Commands
   are programs too (Unix): ls, cat, mkdir, rm, mv, echo, upper, ps, kill,
   allow, net, log. Built-ins are only what must change the shell itself:
   cd, pwd, exit, help.
3. **Starting a program never passes on the starter's rights.**
   `kestrel.proc.spawn` (grant `spawn`) starts a program with ITS permissions:
   saved ones (`allow`), else the ones Kestrel ships for it, else `log,time`.
   A program started by path (`./x.kxe`) gets `log,time` only, so a copy
   cannot borrow an installed program's permissions by its name.
4. **Narrow grants for the rest of the API:** `procs` (list/end any
   program), `policy` (read/change permissions), `net`, `syslog`, `ui`.
   The shell has `log time fs:read:/ fs:write:~ spawn`: it cannot write into
   /system, and cannot change permissions itself (`allow` is a program with
   `policy`).
5. **Programs see Kestrel paths** ("/users/user/x"), relative to their own
   current folder; a path is reachable only inside a granted root (kernel-
   enforced with openat2 RESOLVE_BENEATH).
6. **Windows for programs** (`kestrel.ui`, grant `ui`): the system owns the
   controls (window, menu bar, edit control, message/input boxes), like
   USER32; programs get commands. Notes is `notes.kxe` on this API.

## Consequences
- The trusted runtime no longer parses command lines or edits files for the
  user; its job is loading, verifying, isolating, granting, drawing.
- The terminal window and the window API are trusted UI code (they draw what
  programs ask for); a program can only reach its own windows.
- Remaining trusted UI: the desktop itself (taskbar, Start menu, Welcome and
  About demo windows) until they become programs.
