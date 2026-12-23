# Ports: standard C programs on wasi-libc

    ports/sqlite3/port.mk  ->  make  ->  build/programs/sqlite3.kxe
                                         (installed in /system/programs)

Programs written for POSIX/C build unchanged against **wasi-libc**
(`clang --target=wasm32-wasi`) and run as verified Kestrel programs: the
isolator turns them into `.kxe` like every other program, and the runtime
offers WASI preview 1 (`wasi_snapshot_preview1`, `runtime/loader/kapi_wasi.c`)
on top of the runtime API. WASI adds no rights: every path is checked against
the program's permissions exactly like `kestrel.fs`.

## Toolchain

`tools/wasi/setup.sh` prepares `build/wasi/` from the Ubuntu packages
`wasi-libc` and `libclang-rt-NN-dev-wasm32` (NN = the clang version): the
installed ones, or, without root, the same packages fetched with
`apt-get download` and unpacked. The build runs it on demand. `make PORTS=0`
builds without ports (no download).

## What works

- stdio, files, folders (`open/read/write/lseek/stat/mkdir/rename/unlink/
  opendir/readdir`), the working folder, `getenv` (HOME, USER, PWD, TERM),
  clocks, `nanosleep`, `random`, arguments, exit codes, `malloc` (memory.grow).
- TCP clients (permission `net`): `socket`, `connect` (blocking or
  non-blocking), `getaddrinfo` (IPv4 through the runtime's resolver),
  `send/recv` (MSG_PEEK), `poll/select` over sockets, files and pipes,
  `getsockopt(SO_ERROR)`. `sdk/wasi/kestrel_net.c` adds them to wasi-libc;
  the host socket stays the runtime's, the program holds a WASI number.
- Descriptors and started programs (KST-195, `sdk/wasi/kestrel_proc.c`):
  `pipe/pipe2`, `dup/dup2/dup3` (also onto 0..2), and, with the permission
  `spawn`, `posix_spawn(p)` (file actions set the child's standard
  streams), `waitpid/wait` (`WNOHANG`, any child), `system` and
  `popen/pclose` (the Kestrel shell runs the command), `exec*` (the new
  program gets this one's streams; this one waits and exits with its code),
  `fork` (`kestrel.proc.fork`: the runtime copies the program into a new
  window: memory, files, working folder; the child continues with 0; only
  the calling thread goes along; not inside a function that called `setjmp`,
  ENOSYS there).
  A started program is another Kestrel program; the pid is its
  `kestrel.proc` handle + 100. The runtime's `kestrel.wasi.handle/adopt/dup`
  connect wasi-libc's descriptors with Kestrel handles.
- Signals (KST-196, `kestrel_signal.c`): `sigaction`, signal sets (Linux
  layout, every signal number), `sigprocmask`, `kill`: handlers run for
  `raise` and `kill` of the program itself; `kill` of a started program ends
  it for SIGTERM/SIGKILL/SIGINT/SIGHUP/SIGQUIT. Nothing arrives
  asynchronously; masks are recorded, not enforced.
- Local IPC and memory (`kestrel_ipc.c`, for multi-process programs such
  as WebKit): `socketpair` (stream, seqpacket), `sendmsg`/`recvmsg` passing
  descriptors (SCM_RIGHTS; sockets, files and memfds travel, pipes do not),
  `memfd_create`, `mmap`: zeroed memory, file copies (MAP_SHARED of a file
  is written back by msync/munmap) and shared memory: a memfd mapped
  MAP_SHARED is the same memory in every program that maps it (the runtime
  puts the memfd's pages into the program's own memory, page-aligned;
  kestrel.sock.map/unmap). `mprotect` succeeds without effect. After fork
  the child has a copy, not a share. `poll` covers pipes, sockets, terminals.
- Users (`kestrel_users.c`): `getuid` & co. (1000), `pwd.h`/`grp.h` with the
  user the program runs for ($USER, $HOME) and root; `tmpfile`.
- Debian source packages rebuilt with these: `debian.md`.
- A terminal window is a character device (`isatty` true, line-buffered,
  programs are interactive); a pipe is not (fully buffered).
- Folders above a granted one (e.g. `/users` above `/users/leo`) can be
  `stat`ed as bare folders (realpath, SQLite); nothing else about them.
- Isolator: wasm 2.0 bulk memory (`memory.copy/fill`), sign extension,
  saturating float-to-int, calls with more than 6 arguments.
  `programs/selftest` and `ports/wasitest` check them on the machine.

## Not (yet) available

- C++ exceptions, environment variables for started programs, servers (`bind/listen`: EOPNOTSUPP), UDP, IPv6
  connections, signals (emulated: no-ops).

## Threads (KST-194)

POSIX threads come from wasi-libc's threads variant, built by
`tools/wasi/threads.sh` into `build/wasi/threads/` from the same commit as
Ubuntu's `wasi-libc` package (pinned SHA-256). A port that uses pthreads
compiles with `$(WASI_CC_T)` (target `wasm32-wasip1-threads`, `-pthread`) and
links `$(WASI_LIBS_T)` (depends on `$(WASI_DEPS_T)`; shared memory, 1 GiB at
most). Every thread is a task of the program (runtime-api.md 4b): mutexes,
condition variables, `pthread_join`, thread-local data, atomics and
setjmp/longjmp per thread work; up to 59 threads besides the main one.
`tests/loader/data/threads.c` is the test program.

## setjmp/longjmp

The SDK compiles with LLVM's Emscripten-style SjLj lowering
(`-mllvm -enable-emscripten-sjlj`): in a function that calls `setjmp`, every
call that might `longjmp` goes through an import `env.invoke_<sig>(fn, ...)`.
The runtime serves all of them (`api_invoke`): it runs table entry `fn` as a
nested call on the task's domain stack (isolation-abi.md 8.4). `longjmp`
(`sdk/wasi/kestrel_sjlj.c`) records the target in `__THREW__` and calls
`kestrel.krt.krt_unwind`, which ends the innermost nested call; the lowered
code then resumes after the matching `setjmp` or passes the jump further
out. The isolator needs no exception support. wasm-ld learns the invoke
names from `build/programs/wasi/invoke.syms` (`tools/wasi/invoke-syms.py`).
Nesting is bounded by the private runtime stack (1 MiB; 128 KiB kept free).

## SDK additions to wasi-libc

`sdk/wasi/include` comes first in the include path: `netdb.h`, and overlays
of `sys/socket.h`, `poll.h`, `setjmp.h` that include wasi-libc's and add
what preview 1 leaves out. `build/programs/wasi/libkestrel-wasi.a` holds the
code; `kestrel_crt.o` (the `$PWD` startup) is linked as `-Wl,FILE`.

## Working folder

wasi-libc resolves relative paths against its own working folder, which
starts at `/`. The runtime pre-opens only `/` (fd 3) and passes the folder the
program was started in as `$PWD`; `sdk/wasi/kestrel_crt.c`, linked into every
port, `chdir`s there before `main`.

## Adding a port

A folder `ports/NAME/` with a `port.mk` that
1. fetches the sources with `tools/ports/fetch.sh URL ALGO:HASH DIR` (pinned
   version and hash; a wrong hash stops the build),
2. builds `$(PROGS_OUT)/NAME.wasm` with `$(WASI_CC) $(WASI_CFLAGS)`, linking
   `$(WASI_LIBS)` (depends on `$(WASI_DEPS)`),
3. adds `$(PROGS_OUT)/NAME.kxe` to `PORT_KXES`, and files for /system/config
   (`$(PROGS_OUT)/config/FILE`) to `PORT_FILES`.

Autotools projects (curl) configure with a one-line compiler wrapper; a
library port (mbedTLS) builds an install prefix other ports point to.

Its default permissions go into `runtime/loader/policy.c` (DEFAULTS); the user
changes them with `allow NAME ...`. Without an entry a program may only log and
read the clock.

| Port | Source | Default permissions |
|---|---|---|
| `sqlite3` | SQLite 3.55.0 amalgamation (public domain) | read everything, write in the user's folder |
| `wasitest` | in-tree: checks the WASI layer (`wasitest net PORT`: sockets) | the same, without log |
| `curl` | curl 8.24.0 + mbedTLS 3.6.8 LTS; Mozilla CA bundle 2026-12-03 as `/system/config/ca-certificates.crt` | read everything, write in the user's folder, `net` |
