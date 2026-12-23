# Product vision

## Elevator pitch

For developers and tinkerers who miss the clarity of Windows 2000 and Visual
Basic 6, **Kestrel** is a Linux-based desktop OS where writing a GUI program
is as easy as drawing a form and double-clicking a button. Unlike conventional
operating systems it isolates programs through verified machine code instead
of hardware process boundaries, so OS calls are as cheap as function calls and
the whole system stays small, fast and understandable.

## Goals

1. **Daily-drivable on the owner's laptop** (x86-64, Intel/AMD graphics via
   DRM/KMS, keyboard, touchpad, Wi-Fi via Linux).
2. **Windows 2000 look and feel**: classic theme, taskbar, Start menu,
   Explorer-like file manager, keyboard navigation, pixel-exact controls.
3. **One address space, no syscalls for apps**: apps call the runtime directly.
4. **Safety by verification**: every program image is checked by the verifier
   before it runs. Compilers and the isolator are *not* trusted.
5. **Any language**: C/C++/Rust/Zig/... compiled with their usual compilers,
   then isolated. Popular open-source software (curl, SQLite, Lua, zlib,
   bash-with-patches...) must build and run.
6. **Cooperative multitasking**: tasks yield voluntarily; the isolator inserts
   yield points so even hostile loops cannot freeze the desktop.
7. **Built-in IDE**: form designer producing markup (HTML subset), C code
   editor, build, run and debug in one window. "Visual Studio 6, but simpler."

## Non-goals (for now)

- Running unmodified Linux ELF binaries directly (see ADR-0002 for the path).
- A full web browser engine. UI markup is an HTML-*subset* for forms.
- Non-x86-64 architectures.
- Binary compatibility with Windows.

## Success criteria for 1.0

- Boots on the laptop from a USB image straight into the Kestrel desktop.
- curl, SQLite, Lua and a text editor run as isolated apps.
- A new GUI app can be created, built and launched from the IDE in < 2 minutes.
- The verifier is < 5000 lines, fully unit tested and fuzzed; no known escape.
- Desktop stays responsive (< 16 ms frame budget) with a hostile infinite loop running.

## Known risks

| Risk | Impact | Mitigation |
|---|---|---|
| Spectre-class side channels across apps in one address space | Data leak between apps | Documented limitation; speculation barriers at domain switches; later: optional process-backed isolation for untrusted apps |
| Porting POSIX software without `fork()` | Some programs need patches | `posix_spawn`, vfork-style emulation where possible |
| Scope (an OS is large) | Never finished | Strict vertical slices, each sprint ends in something runnable |
| Isolator bugs | Unsafe code accepted? | No: the verifier, not the isolator, is trusted |
