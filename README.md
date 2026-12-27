# Kestrel OS

*Working title.* A desktop operating system built on the Linux kernel with a
Windows-2000-style user interface, a built-in development environment, and a
**language-based security model**: every program runs in one shared address
space with full speed and no system calls, but only after the OS has *verified*
that its machine code obeys the isolation rules.

[![Kestrel's desktop in a web browser: the Web Browser, the 3D cube drawn by the graphics card, and a C program compiled and run in the shell](docs/img/web-desktop.png)](https://leoenglert.github.io/Kestrel/)

<sub>Kestrel running in a browser tab: [try it](https://leoenglert.github.io/Kestrel/).
Article on screen: [Wikipedia](https://en.wikipedia.org/wiki/Common_kestrel), CC BY-SA 4.0; photo by
[Andreas Trepte](https://commons.wikimedia.org/wiki/File:Common_kestrel_falco_tinnunculus.jpg), CC BY-SA 2.5.</sub>

```
┌───────────────────────────────────────────────────────────────┐
│  Apps (native x86-64, isolated + verified)   IDE   Explorer   │  one address space
├───────────────────────────────────────────────────────────────┤
│  Kestrel runtime: scheduler · window manager · UI · loader ·  │  plain function calls,
│  verifier · POSIX layer · compiler toolchain                  │  no syscalls for apps
├───────────────────────────────────────────────────────────────┤
│  Linux kernel (DRM/KMS, evdev, filesystems, network)          │
└───────────────────────────────────────────────────────────────┘
```

**Try it in your browser:** <https://leoenglert.github.io/Kestrel/>. The whole
system, its 64-bit kernel included, runs in an emulated PC
([v86_64](https://github.com/pmalacho-mit/v86_64)); slower than a real computer,
with the IDE and a small C compiler (`cc`) instead of GCC. Its Web Browser shows
pages with your own browser, and 3D programs (`cube`, `k3d-demo`) draw on your graphics
card through WebGL 2. Build it with `make web`, or on a Mac with `tools/web/from-published.sh` (`tools/web/`).

## Pillars

| Pillar | Short version | Details |
|---|---|---|
| Single address space | Apps are code modules inside the runtime, OS calls are function calls | [ADR-0001](docs/adr/0001-single-address-space-runtime.md) |
| Isolator + Verifier | Programs are rewritten ahead of time into native code that cannot escape its sandbox; a small trusted verifier checks every image at load | [ADR-0002](docs/adr/0002-isolator-and-verifier.md) |
| Cooperative scheduling | Code yields the CPU itself, like goroutines; the isolator inserts yield points so no app can hog the CPU | [ADR-0003](docs/adr/0003-cooperative-scheduling.md) |
| Win2000 desktop | Own compositor, window manager and widget toolkit | [ADR-0005](docs/adr/0005-ui-markup.md) |
| Capabilities | Per-program permissions (files, network, devices…), enforced by the runtime | [ADR-0006](docs/adr/0006-capabilities-and-permissions.md) |
| Built-in IDE | Form designer (HTML-subset markup) + C code editor + one-key build & run | [vision](docs/vision.md) |

## Status

Early development. See the scrum board (`board/board.json`, rendered to
`board/index.html`) and [docs/process.md](docs/process.md).

## Building (hosted mode)

Requires only `gcc`, `make` and a running X11 session (the runtime loads
`libX11.so.6` at run time; no development headers needed).

```sh
make            # builds build/kestrel
make test       # runs all unit tests
make run        # starts the desktop in a window: Start > Programs > Kestrel Shell
                # (try: run hello, echo.kxe hello | upper, crash@div, help)

# console mode (no GUI): the Kestrel shell ksh (docs/spec/shell.md)
build/kestrel --console -c "echo.kxe hello | upper"   # demo programs: ~/.kestrel/apps
build/kestrel --console                               # interactive: help, run hello, crash@div
```

## Repository layout

```
runtime/        the OS process (the "kernel" of Kestrel, in userspace)
  core/         common types, logging, panic, memory helpers
  sched/        coroutine scheduler (tasks, stacks, context switch, timers)
  gfx/          framebuffer, drawing primitives, fonts, Win2000 theme
  platform/     display/input backends: x11 (hosted), drm (bare metal)
  shell/        the Kestrel shell ksh (console mode and the desktop's shell window)
  wm/           window manager, desktop, taskbar
  ui/           widget toolkit and markup (HTML subset) loader
isolator/       untrusted ahead-of-time rewriter → isolated native images
verifier/       small trusted checker for isolated images (the security boundary)
sdk/            libc port, headers and toolchain for apps
tests/          unit and integration tests
docs/           vision, architecture, ADRs, specifications
board/          scrum board data and rendered view
tools/          developer tooling
```
