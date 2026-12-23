# Kestrel Runtime API — version 1

Status: implemented (KST-26, KST-43; loader `runtime/loader/kapi.c`, tests
`tests/loader/test_loader_api.c`). Rationale: ADR-0006 (capability by
linking), ADR-0010 (small, orthogonal API), ADR-0012 (loader). Calling
convention: isolation-abi.md §8 (slot table, System V registers).

## 1. Model
- A program reaches the runtime only through its **imports** (kxe IMPORTS
  section, bound to slots 16 + i). The runtime's table (`krt_api` in
  `runtime/loader/kapi.c`) is authoritative for the signature and the
  required capability of every import; a signature mismatch is a load error,
  an unknown import is a load error unless flagged OPTIONAL (`-ENOSYS`).
- **Capability by linking** (ADR-0006): the loader links an import only when
  the domain's **granted** capability set contains its capability. A call to an
  unlinked import returns `-EACCES`; the domain has no other code path to the
  service. Imports with no capability requirement are always linked.
- **Calling**: integer/pointer arguments in rdi, rsi, rdx, rcx, r8, r9 (at most
  6), results (i32 or i64, negative = `-errno`) in rax. v1 has no float
  arguments or results.
- **Pointers** (`p`) are 32-bit offsets into the domain's **linear memory**
  (the kxe heap at window offset `heap_off`). The runtime accepts them only
  inside the bytes mapped so far (initial size, grown with `kestrel.mem.grow`);
  anything else is `-EFAULT`. Strings are NUL-terminated UTF-8 at a pointer.
- Any import may yield the task (the runtime runs on the task's private
  stack); a fault in the domain while blocked (kill) wakes it with `-EFAULT`.

## 2. Grants (`kestrel perms` style)
A grant set is a list separated by commas, spaces or newlines:

| Grant | Effect |
|---|---|
| `log` | `krt_log` |
| `time` | `krt_now_ms`, `krt_sleep_ms` |
| `fs:read[:DIR]` | `kestrel.fs` linked; files under DIR readable; DIR = the domain's data dir when omitted |
| `fs:write[:DIR]` | as `fs:read`, and files under DIR writable |
| `fs` | `fs:read` of the data dir |

Handles 0, 1 and 2 are the domain's **stdin, stdout and stderr**: streams
(`kld_stream`: a host descriptor or one end of a runtime pipe) handed to it
by its starter (`kld_domain_set_stdio`, used by the shell for `<`, `>`, `>>`
and `|`; default: the runtime's fd 0/1/2). `read`/`write`/`close` need no
capability: a handle is only obtainable through the checked entry points
`open` (needs `fs`) and `set_stdio` (the user's command line), the handle
model of ADR-0006.

Every granted root is mounted at `/`: a path is looked up under each root
that allows the open mode, and the first one that has the file (or, when
creating, whose directory exists) wins. Components `..` are rejected, and
symbolic links that resolve outside the root are refused. A domain with no
`fs` grant has `kestrel.fs` unlinked: every call returns `-EACCES`.

## 3. Imports

| Module.Name | Signature | Capability | Meaning |
|---|---|---|---|
| `kestrel.krt.krt_log` | `v:pi` | `log` | level 0..3 (debug, info, warn, error), message; printed as a runtime log line with the domain as module |
| `kestrel.krt.krt_yield` | `v:` | — | give up the CPU; the task stays runnable |
| `kestrel.krt.krt_now_ms` | `l:` | `time` | milliseconds since the runtime started (monotonic) |
| `kestrel.krt.fp_mode` | `i:i` | — | the calling thread's floating-point mode (KST-90): bits 0-1 rounding (nearest, down, up, toward zero), bit 2 flush-to-zero, bit 3 denormals-are-zero; -1 asks; returns the previous mode. Kept in the TCB, loaded into MXCSR by the trampoline when the thread returns to its code (programs cannot execute ldmxcsr) |
| `kestrel.krt.krt_sleep_ms` | `v:l` | `time` | block the task for at least `ms` milliseconds (other tasks run meanwhile) |
| `kestrel.mem.grow` | `i:i` | — | grow the linear memory by `delta_pages`; returns the previous size in pages or `-1` (beyond `heap_max`) |
| `kestrel.thread.set_tp` | `v:l` | — | set the calling task's thread pointer (read as `[r14+32]`) |
| `wasi.thread-spawn` | `i:i` | — | start a thread (a new task of the program) at the image's `$thread` export with `start_arg`; returns its id (> 0) or `-EAGAIN` (no stack left, 59 threads besides main), `-ENOSYS` (image without threads) |
| `kestrel.thread.wait32` / `wait64` | `i:lil` / `i:lll` | — | Wasm `memory.atomic.wait`: if the value at the address equals `expected`, block until `notify` or `timeout_ns` (< 0: none); 0 woken, 1 not equal, 2 timed out, -1 trap (out of bounds, misaligned) |
| `kestrel.proc.fork` | `i:` | `spawn` | copy the program (Isolator images; not inside a nested call): memory, files, working folder, into a new window; returns child handle + 1, the copy resumes with 0; `-ENOSYS`, `-ENOMEM`, `-EAGAIN` (64 children) |
| `kestrel.wasi.handle` / `adopt` / `dup` | `i:i` / `i:i` / `i:ii` | — | the Kestrel handle behind a WASI descriptor; a new descriptor owning a handle; `dup(fd, to)` (to < 0: lowest free, else exactly `to`, also 0..2) |
| `kestrel.thread.notify` | `i:li` | — | Wasm `memory.atomic.notify`: wake up to `count` threads waiting at the address; returns how many |
| `kestrel.fs.open` | `i:pi` | `fs` | open a path (flags: 1 write, 2 read+write, 4 create, 8 truncate, 16 append; 0 = read-only); returns a handle 3..15 or `-EACCES`, `-ENOENT`, `-EISDIR`, `-EMFILE` |
| `kestrel.fs.read` | `i:pii` | — | read up to `len` bytes into memory; returns the count (0 = end of file); blocks the task (not the runtime) while a pipe or terminal has nothing to read |
| `kestrel.fs.write` | `i:pii` | — | write `len` bytes from memory; returns the count (`-EPIPE` when no reader of a pipe is left) |
| `kestrel.fs.close` | `i:i` | — | close a handle (3.. only; the stdio handles belong to the starter) |
| `kestrel.args.load` | `i:pii` | — | write the program's argument block (§4a) at `buf`; returns its size in bytes, `-E2BIG` when `len` is too small |

The Wasm isolator writes `i` where this table says `p`; both spellings are
accepted. Slots 0 (RETURN) and 1 (TRAP) are reserved by the ABI.

## 4. Program life cycle
1. `kld_load_*` verifies the image (verify-once cache, ADR-0011), maps the
   window and links the imports.
2. `kld_domain_start` runs the entry export (or a named export) on a stack
   inside the window. The program ends by returning: the i32/i64 result is its
   **exit code**. Calling the TRAP slot (`edi` = code) or a fault in its code
   (guard page, `ud2`, division, invalid slot) kills the domain: its tasks end
   with `-EFAULT`, its files close and its window is released; other domains
   and the desktop keep running (KST-25).

## 4a. Program arguments (KST-105)
`kld_domain_start_argv(d, export, argc, argv)` (loader) hands a program its
arguments (`argv[0]` = the name it was started under; `kld_domain_start`
passes `{ name }`). The program reads them through `kestrel.args.load(buf, len)`:
the block is `u32 argc`, then `argc + 1` `u32` offsets of the NUL-terminated
strings into linear memory (the last entry is 0), then the strings; a C-style
`argv` is therefore `buf + 4`. The runtime copies at most 32 KiB (`-E2BIG`).

The Wasm isolator's synthetic `$entry` (the export the loader starts) grows the
linear memory by one page (`kestrel.mem.grow`), lets the runtime write the
block there and calls an exported `main(i32 argc, i32 argv)` with it; `main`
without parameters is called as before. Without a memory, when the grow is
refused or the block does not fit, `main(0, 0)` runs.

## 5. Gaps (v1)
- File I/O of regular files blocks the worker thread (pipes and terminals wait in
  the scheduler); no sockets.
- No network, window, clipboard, spawn or audio API yet; no callbacks from the
  runtime into the domain (event handlers) yet.
- The data dir default is `./<name>` relative to the runtime's working directory.

## 4b. Threads (KST-194)
A Wasm module with a **shared memory** (threads proposal) becomes an image
whose threads are tasks of one program: they share its window (memory, files,
windows) and run cooperatively on the scheduler's worker like all tasks. The
isolator:
- keeps every **mutable global** per task, in a block at the task's thread
  pointer (`mov r11, [r14+32]`; the access is an ordinary M2 group); the
  runtime puts the block (manifest `wasm.thread_block` bytes) just below each
  task's stack top and the entry code copies the initial values into it;
- compiles **atomics** (`0xfe`) as plain loads/stores and read-modify-write
  sequences without a fuel check in between: with one worker and switches
  only at fuel checks they are atomic; `atomic.fence` emits nothing;
  `wait`/`notify` call `kestrel.thread.*`;
- supports passive data segments (`memory.init`, `data.drop`);
- adds a `$thread` export (flag THREAD) that calls `wasi_thread_start(tid, start_arg)`.

A thread that returns ends alone (its stack is reused). The program ends when
the main thread returns or any thread calls `proc_exit`; the other threads are
then stopped before files close and the window is released.
- No environment variables (`envp`) and no stdio handles yet.
- The verify-once cache has no default location in the OS yet (the console
  accepts `--cache FILE`).

## 5. Added for programs that are shells, tools and desktop programs (ADR-0015)

| import | grant | |
|---|---|---|
| `kestrel.krt.exit(code)` | — | end the program now |
| `kestrel.fs.stat/list/mkdir/remove/rename/getcwd/chdir/datadir` | fs grants (`mkdir/remove/rename`: write) | Kestrel paths, relative to the program's current folder |
| `kestrel.proc.spawn(argv, n, stdio[3])`, `wait`, `kill`, `pipe` | `spawn` | the started program gets its own permissions |
| `kestrel.proc.spawn_fds(argv, n, stdio[3], fds, nfds)` | `spawn` | like `spawn`; also gives the child `nfds` of the caller's WASI descriptors, pairs `fds[2i]` (caller's number) → `fds[2i+1]` (child's number, 4..127), the same open file (WebKit's helper programs get their socket this way; `posix_spawn` dup2 actions above 3 use it) |
| `kestrel.proc.list`, `kill_id` | `procs` | every program |
| `kestrel.policy.get/set/clear/list` | `policy` | saved permissions |
| `kestrel.net.status/lookup/http_get` | `net` | |
| `kestrel.sock.socket/connect/resolve` | `net` | TCP clients for WASI programs (results: -WASI errno); data through `fd_read/fd_write/sock_recv/sock_send/poll_oneoff` |
| `kestrel.sock.sockerr/name/setopt` | — | error, address and options of a socket the program holds (a network socket needed `net` to make) |
| `kestrel.sock.pair/sendmsg/recvmsg/memfd/map/unmap` | — | local IPC (KST-196): socket pairs, descriptors in messages, shared memory mapped into the program's own page-aligned memory (memfds only) |
| `wasi_snapshot_preview1.*` | — (paths: fs grants) | WASI preview 1, [ports.md](ports.md) |
| `kestrel.sys.log_read` | `syslog` | |
| `kestrel.sys.security_log` | `syslog` | the security log (KST-73): Launch, Permission, Policy, Install, Logon, Accounts, Isolation events |
| `kestrel.ui.*` (window, menu, edit, msgbox, inputbox, wait, close; control, readonly, focus, set_icon, set_icon_pixels, set_text/get_text, tr (KST-56), set_value/get_value, fill/line/text_at/pixels, next, event_fd) | `ui` | `sdk/include/ui.h`, runtime/ui/kapi_ui.c |
| `kestrel.proc.poll(h)` | `spawn` | -EAGAIN while the child runs, else like `wait` (KST-33) |
| `kestrel.fs.removable(path)` | `fs:write` | 0 if `remove` would be allowed (rm -r checks the whole tree first, KST-152) |
| `kestrel.pkg.identify(path, buf, n)` | `fs:read` of the file | "sha256:HEX\n" and "key:ID\n" if validly signed; -EPERM if the signature does not match (KST-46) |
| `kestrel.pkg.install(path, name)`, `remove(name)` | `install` | a verified image becomes `/programs/NAME/NAME.kxe` (KST-30) |
| `kestrel.krt.krt_unwind`, `env.invoke_<sig>` | — | setjmp/longjmp for WASI programs ([ports.md](ports.md)) |

Grant `fs:read:DIR` / `fs:write:DIR` take Kestrel paths; `~` is the user's folder.
