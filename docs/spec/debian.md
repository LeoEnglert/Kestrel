# Debian programs on Kestrel (E23, route A)

Debian software reaches Kestrel by **rebuilding Debian's source packages**
into verified programs. Every rebuilt program is an ordinary `.kxe`: it runs
in a domain, in the single address space, cooperatively, and the Verifier
checks it like any other program. Nothing runs as a Linux process.

## The build service (KST-197): `tools/debian/deb.py`

    python3 tools/debian/deb.py fetch PACKAGE   # verified source in build/debian/src/PACKAGE
    python3 tools/debian/deb.py build PACKAGE   # build/debian/out/PACKAGE/*.kxe
    python3 tools/debian/deb.py list            # packages with a recipe

`make` builds the packages listed in `ports/debian/port.mk` (`DEBIAN_PKGS`)
and puts their programs into `/system/programs` like every port.

### Trust
No step trusts the network:
1. `debian-archive-keyring` comes from `apt-get download`, which checks it
   against the build machine's signed archive index.
2. Debian stable's `InRelease` is checked with `gpgv` against that keyring.
3. `InRelease` pins the SHA-256 of `main/source/Sources.xz`.
4. `Sources` pins the SHA-256 of every file of a source package (`.dsc`,
   upstream tarball, Debian changes); each is checked before unpacking.

### Toolchain
- Libraries go to `build/debian/sysroot/usr` (static, `.pc` files for
  pkgconf; their private requirements are folded into the public ones); `make` builds packages in dependency order (`DEB_DEPS_<pkg>` in
  `ports/debian/port.mk`).
- Build tools the build machine lacks (autotools-dev, Meson, Ninja, pkgconf,
  CMake) are Ubuntu packages fetched with `apt-get download` (apt checks
  them) and unpacked under `build/debian/tools`: nothing is installed.
- `k_cmake` (toolchain `tools/debian/cmake/kestrel.cmake`) and `k_meson`
  (cross file written per build) for CMake and Meson packages.
- Programs are isolated with `kestrel-iso --native-casts`: C that calls
  through cast function pointers (GLib's class_init, callbacks) works as on
  Linux; the Isolator then only checks that a table entry exists, not its
  signature. Isolation never depends on that check (isolation-abi §7.7).
- `tools/debian/kcc`: clang for `wasm32-wasip1-threads` with wasi-libc's
  threads variant, the SDK overlays (`sdk/wasi/include`) and libraries, and
  wasi-libc's emulations (signal, mman, getpid, process clocks). Programs get
  up to 1 GiB of memory.
- `tools/debian/env.sh`, sourced before a recipe: `CC`, `HOST`,
  `k_configure` (autotools cross build: modern `config.sub` from Ubuntu's
  `autotools-dev`, the tarball's generated files kept, since the build
  machine has no autotools), `k_program FILE [NAME]` (into `$OUT` as `.wasm`
  and isolated `.kxe`).
- `tools/debian/recipes/PACKAGE.sh` runs in a freshly unpacked source.
  Recipes are short; they record what the Debian package needs beyond a
  plain build (e.g. bc runs a native build to make `libmath.h`).

### Packages
| Package | Programs | Notes |
|---|---|---|
| hello | (hello) | the pipeline check; not shipped, Kestrel has its own `hello` |
| lua5.4 | `lua`, `luac` | no C modules (no dlopen) |
| bc | `bc`, `dc` | no readline yet |
| zlib, pcre2, expat | (libraries) | into `build/debian/sysroot` |
| libffi | (library) | Debian's libffi has no WASI backend: `tools/debian/libffi-wasm` gives the libffi 3.4 API, `ffi_call` through generated callers (one per signature: up to 4 arguments of any kind, 8 of int/pointer/double, 16 int/pointer); no closures |
| glib2.0 | `glibcheck` (libraries: glib, gobject, gio, gmodule, girepository) | translations off; `res_query` not offered yet |
| llvm-toolchain-22 | (libc++, libc++abi) | the C++ library: threads, no exceptions; `kc++` uses it |
| libpng1.6, freetype, harfbuzz, fontconfig, libxml2, libjpeg-turbo, libwebp, lcms2, libxslt, woff2, brotli | (libraries) | text, fonts, images for WebKit; fontconfig's configuration in /system/fonts |
| icu | (libraries; data file) | data in one shared file `/system/data/icu/76.1/icudt76l.dat` (32 MB; shipped with the browser) |
| sqlite3, nghttp2, libpsl (+ publicsuffix list) | (libraries) | for libsoup |
| openssl | (libraries) | TLS; CA certificates: `/system/config/ca-certificates.crt` (patched default) |
| glib-networking | (`libgioopenssl.a`) | GIO's TLS backend, static: programs call `g_io_openssl_load(NULL)` |
| libsoup3 | `netcheck` | HTTP/1.1, HTTP/2, TLS; `netcheck [URL]` fetches a page |
| libglvnd (headers only), libepoxy, libgpg-error, libgcrypt20, libtasn1-6, libxkbcommon, libwpe | (libraries) | for WPE WebKit; no GL library exists (WebKit draws with Skia on the CPU); keymaps in /system/data/xkb |

## The Linux layer (what rebuilt programs can use)
See `ports.md`: threads (KST-194), processes and descriptors (KST-195),
signals within a program, users and groups (`pwd.h`, `grp.h`: the user the
program runs for, uid 1000), `tmpfile`, shared memory and descriptor
passing (KST-196), and for GLib (KST-198): gettext without catalogs,
`tzset` (UTC), interface names (loopback only), CPU sets (one CPU),
resource limits, the mount table (Kestrel's file system at `/`),
`getppid`, `chown`, `F_DUPFD` and `pthread_exit` (kcc links with
`--wrap=fcntl --wrap=pthread_create`), `sockaddr_un`/`sockaddr_in` in
Linux layout. A terminal window gives the end of
input for Ctrl+D at the start of a line.

## WPE WebKit (KST-199)

`python3 tools/debian/deb.py build wpewebkit` (not in the default build yet:
about an hour on 8 jobs, and the programs are large) rebuilds WPE WebKit
2.48 for Kestrel. The choices, as private options of the port
(`tools/debian/patches/wpewebkit.py`, which every change asserts so a new
version shows what moved):

| | |
|---|---|
| JavaScript | no JIT: JavaScriptCore's C loop interpreter; no WebAssembly |
| drawing | Skia on the CPU (no GPU, no WebGL, no ANGLE) |
| platform | the WPEPlatform API: Kestrel's platform lives in the browser (KST-199) |
| memory | system malloc (no bmalloc/libpas: no address-space tricks) |
| left out | video, audio, media capture, WebRTC, GPU process, sandbox (Kestrel isolates each program), remote inspector |
| libraries | all static: one verified program per WebKit process |

WTF knows Kestrel as `OS(KESTREL)`, a Unix (`__unix__`) with its own hooks:
memory use is the program's linear memory, randomness comes from
`getentropy`, there is no ELF build id and no `/proc`. On wasm32 `size_t`
is `unsigned long`, not `unsigned int` as on 32-bit Linux, so the overloads
WebKit keeps for 64-bit are on.

Programs: `WPEWebProcess`, `WPENetworkProcess` (the browser starts them) and
`jsc`, the JavaScript shell (`jsc file.js`; `Intl` needs the ICU data file).

**Garbage collection.** JavaScriptCore finds live objects by scanning the
stack conservatively. Under the C loop interpreter JavaScript values live on
its own stack in memory, which it scans; values held only in C++ locals of
WebKit code are in Wasm locals the scan cannot see. A stress test (800 000
objects, repeated collections) found no damage; if one ever shows up, the
remedy is Binaryen's `--spill-pointers` on the program (as Emscripten does).

## When a rebuilt program traps

Every `k_program` writes `PROGRAM.map` next to the `.kxe` (`kestrel-iso
--map`: code offset, size, function index and name). When a program traps,
the log names the code offset and the return addresses found on its stack:

    domain 'jsc' ud2 / illegal instruction at pc ... (code+0x5ce1cf0, ...); stack code+0x4bc1ba0 0x4bc1a20 ...

Look each offset up in the map (the function whose range holds it); the
stack list is nearest first and may hold stale entries.
