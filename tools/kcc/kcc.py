#!/usr/bin/env python3
"""kestrel-cc (KST-88): C compiler driver for native, verified Kestrel programs.

  kcc.py [gcc options] -c X.c [-o X.o]          compile (also usable as CC)
  kcc.py [options] X.c Y.o -lfoo -o PROG.kxe    compile what is C, link, pack
  kcc.py -E / -M ...                            passed to gcc

Compiling: gcc (x32: 32-bit pointers, the wasm32 layout of wasi-libc and of
the ported programs) with r11/r14/r15 reserved -> krewrite.py -> clang's
assembler (bundles). Linking: ld.lld at window offsets (kestrel.ld) with
crt0 and wasi-libc built the same way; runtime imports are the undefined
__kslot_MODULE__NAME symbols, numbered here; kxepack writes the .kxe.

Options of its own: --name=NAME (program name), --heap-mb=N (heap reserve
beyond the data, default 0), --jit-mb=N (verified JIT code region, KST-220).
Called as kc++ it compiles C++ (g++, libc++ from build-libcxx.sh, no exceptions).
"""
import contextlib
import glob
import os
import shlex
import subprocess
import sys
import tempfile

T = os.path.dirname(os.path.abspath(__file__))
K = os.path.normpath(T + '/../..')
B = os.environ.get('KCC_BUILD', K + '/build/kcc')
SYSROOT = os.environ.get('KCC_SYSROOT', B + '/sysroot')

# -march: only SSE2 passes the verifier; the build machine's gcc may default to
# more (Ubuntu's amd64v3 packages: AVX2, BMI)
GCC_FLAGS = ['-march=x86-64', '-mtune=generic', '-mx32', '-maddress-mode=long', '-fPIE', '-mno-red-zone', '-ffixed-r11', '-ffixed-r14',
             '-ffixed-r15', '-fcf-protection=none', '-fno-stack-protector', '-fno-asynchronous-unwind-tables',
             '-fno-unwind-tables', '-fno-jump-tables', '-mstringop-strategy=libcall', '-fno-plt',
             '-mlong-double-64', '-ftls-model=local-exec', '-fno-stack-clash-protection', '-fno-isolate-erroneous-paths-dereference', '-mno-80387', '-fno-tree-loop-distribute-patterns', '-Wno-attributes',
             '-D__kestrel_native__=1', '-U__x86_64__', '-U__x86_64', '-U__amd64__', '-U__amd64', '-U__linux__', '-U__linux', '-Ulinux', '-U__gnu_linux__', '-U__unix__', '-U__unix', '-Uunix', '-pthread', '-D_REENTRANT', '-D__wasi__=1', '-D__wasm32__=1', '-include', T + '/kcompat.h']
# -fno-stack-clash-protection: Debian's gcc probes big stack frames in a loop that
# compares %rsp (a whole address in Kestrel) with an offset: it never ends
# wasm-only options of build systems made for clang/wasm32: dropped
DROP_PREFIX = ('--target=', '-mthread-model', '-matomics', '-mbulk-memory', '-ftls-model', '-flto', '-mexec-model',
               '-mllvm', '--sysroot', '-resource-dir', '-Wl,--', '-mno-', '-mmutable-globals', '-msign-ext',
               '-mnontrapping', '-fwasm', '-print-')
DROP_WITH_ARG = ('-mllvm', '-target', '-mthread-model')


def run(cmd, what=None, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode:
        sys.stderr.write(f'kcc: {cmd[0]} failed' + (f' on {what}' if what else '') + '\n')
        if os.environ.get('KCC_VERBOSE'):
            sys.stderr.write(' '.join(shlex.quote(c) for c in cmd) + '\n')
        sys.exit(r.returncode)
    return r


def filter_args(args):
    out, skip = [], False
    for a in args:
        if skip:
            skip = False
            continue
        if a in DROP_WITH_ARG:
            skip = True
            continue
        if a.startswith(DROP_PREFIX) and not a.startswith('-mno-red-zone'):
            continue
        out.append(a)
    return out


CXX = os.path.basename(sys.argv[0]) in ('kc++', 'kcc++') or os.environ.get('KCC_CXX') == '1'
CXX_EXT = ('.cc', '.cpp', '.cxx', '.C', '.c++', '.mm')


def sys_includes(cxx=False):
    inc = SYSROOT + '/include/wasm32-wasip1-threads'
    gcc_inc = subprocess.run(['gcc', '-print-file-name=include'], capture_output=True, text=True).stdout.strip()
    if not os.path.isdir(inc):
        return []
    out = ['-nostdinc']
    if cxx:  # libc++ wraps the C headers (#include_next): it comes first
        out += ['-nostdinc++', '-isystem', SYSROOT + '/include/wasm32-wasip1-threads/c++/v1']
    # the SDK's overlays of wasi-libc (sockets, processes, ...), as in the wasm build
    if os.environ.get('KCC_NO_SDK') != '1':  # KCC_NO_SDK=1: wasi-libc itself (build-libc.sh)
        out += ['-isystem', T + '/include', '-isystem', K + '/sdk/wasi/include']  # T/include: native fixes (KST-204)
        gcc_inc_extra = EMULATED
    else:
        gcc_inc_extra = []
    out += ['-isystem', inc, '-isystem', gcc_inc, *gcc_inc_extra]
    return out + [x for d in EXTRA_SYSROOTS if os.path.isdir(d + '/include') for x in ('-isystem', d + '/include')]


# wasi-libc's emulations (mmap is the SDK's own)
EMULATED = ['-D_WASI_EMULATED_SIGNAL', '-D_WASI_EMULATED_MMAN', '-D_WASI_EMULATED_GETPID', '-D_WASI_EMULATED_PROCESS_CLOCKS']
# more prefixes with include/ and lib/ (the Debian route's native sysroot: KCC_EXTRA_SYSROOT=a:b)
EXTRA_SYSROOTS = [d for d in os.environ.get('KCC_EXTRA_SYSROOT', '').split(':') if d]
# what every program links besides wasi-libc: the SDK's startup object and
# library (built by build-libc.sh), the emulations, and its two wrappers
SDK_LINK = ['-lkestrel-wasi', '-lwasi-emulated-signal', '-lwasi-emulated-getpid', '-lwasi-emulated-process-clocks']
SDK_WRAP = ['--wrap=fcntl', '--wrap=pthread_create', '--wrap=chmod', '--wrap=fchmod', '--wrap=fchmodat']  # chmod: rt/posix.c


# KCC_GNU=DIR: GNU as and ld from DIR (as, ld: binutils with gas's
# ".bundle_lock align_to_end", tools/debian/recipes/binutils.sh) instead of
# clang's assembler and ld.lld -- the tools kestrel-cc has inside Kestrel (KST-173)
GNU = os.environ.get('KCC_GNU')


def gnu_script(work):
    """kestrel.ld for GNU ld: each data section names its load address (GNU ld
    does not carry .rodata's AT over to the next sections as ld.lld does)"""
    s = open(T + '/kestrel.ld').read()
    for sec in ('.init_array', '.fini_array', '.data', '.tdata'):
        s = s.replace(f'  {sec} : {{', f'  {sec} : AT(ADDR({sec}) - 0x40000000 + 0x2c000000) {{', 1)
    path = os.path.join(work, 'kestrel-gnu.ld')
    with open(path, 'w') as f:
        f.write(s)
    return path


def assemble(src, obj, what=None):
    if GNU:
        run([os.path.join(GNU, 'as'), '--64', src, '-o', obj], what=what)
    else:
        run(['clang', '--target=x86_64-linux-gnu', '-c', src, '-o', obj], what=what)


def compile_one(src, obj, flags, work):
    base = os.path.join(work, os.path.basename(src))
    asm = base + '.s'
    kasm = base + '.k.s'
    if src.endswith(('.s', '.S')):  # assembly written for kestrel-cc: rewritten like gcc's
        run(['gcc', *GCC_FLAGS, *flags, '-E', '-P', '-x', 'assembler-with-cpp', src, '-o', asm])
    else:
        cxx = CXX and not src.endswith('.c') or src.endswith(CXX_EXT) or '-xc++' in flags or 'c++' in flags
        # libc++ 22's headers: static constexpr in constexpr functions; no exceptions (as the wasm build)
        cxxonly = ['-Wno-template-body', '-fno-exceptions'] if cxx else []
        # C: GCC 15 defaults to C23, where f() means f(void) and bool is a
        # keyword; Debian's older C (oniguruma, ...) is written for gnu17
        if not cxx and not any(f.startswith(('-std=', '--std')) for f in flags):
            cxxonly = ['-std=gnu17']
        # -g0 after the build's flags: debug lines (.loc) do not survive the rewriter's bundles
        run(['g++' if cxx else 'gcc', *GCC_FLAGS, *flags, '-g0', *sys_includes(cxx), *cxxonly, '-Wno-error', '-Wno-error=incompatible-pointer-types', '-Wno-error=int-conversion', '-Wno-error=implicit-function-declaration', '-S', src, '-o', asm], what=src)
    run([sys.executable, T + '/krewrite.py', asm, kasm], what=src)
    assemble(kasm, obj, what=src)


def imports_table():
    tsv = B + '/imports.tsv'
    srcs = glob.glob(K + '/runtime/*/*.c') + [T + '/imports.py']
    if not os.path.exists(tsv) or os.path.getmtime(tsv) < max(os.path.getmtime(f) for f in srcs):
        os.makedirs(B, exist_ok=True)
        tmp = f'{tsv}.{os.getpid()}'  # parallel builds: never read a half-written table
        with open(tmp, 'w') as f:
            run([sys.executable, T + '/imports.py'], stdout=f)
        os.replace(tmp, tsv)
    t = {}
    for line in open(tsv):
        mod, name, sig = line.rstrip('\n').split('\t')
        t[(mod, name)] = sig
    return t


def host_tool(name, srcs, flags=()):
    """build/NAME from its C sources (the packer, the verifier), rebuilt when older"""
    exe = K + '/build/' + name
    paths = [os.path.join(K, x) for x in srcs]
    deps = paths + [os.path.join(K, 'verifier', h) for h in ('verifier.h', 'kxe.h')]
    if not os.path.exists(exe) or os.path.getmtime(exe) < max(os.path.getmtime(d) for d in deps if os.path.exists(d)):
        run(['gcc', '-std=gnu17', '-O2', '-D_GNU_SOURCE', '-I' + K, *flags, *paths, '-o', exe])
    return exe


VERIFIER_SRCS = ['verifier/kxe.c', 'verifier/verify.c', 'verifier/x86_decode.c', 'verifier/sha256.c', 'verifier/rsa.c']


def link(objs, libs, out, opts, work):
    crt = os.path.join(work, 'crt0.o')
    assemble(T + '/crt0.s', crt)
    start = os.path.join(work, 'start.o')
    compile_one(T + '/start.c', start, [], work)
    posix = os.path.join(work, 'posix.o')
    compile_one(T + '/rt/posix.c', posix, [], work)
    libdirs = ['-L' + SYSROOT + '/lib/wasm32-wasip1-threads'] + ['-L' + d + '/lib' for d in EXTRA_SYSROOTS]
    sdk_crt = SYSROOT + '/lib/wasm32-wasip1-threads/kestrel_crt.o'
    if os.path.exists(sdk_crt):
        start = [start, sdk_crt, posix]
    else:
        start = [start, posix]
    elf = os.path.join(work, 'prog.elf')
    base = [os.path.join(GNU, 'ld') if GNU else 'ld.lld', '-static', '-nostdlib', '-T', gnu_script(work) if GNU else T + '/kestrel.ld', '--gc-sections', '-z', 'norelro', *SDK_WRAP, crt, *start, *objs, *libdirs,
            '--start-group', *libs, '--end-group']
    # pass 1: which runtime imports are used (undefined __kslot_ symbols)
    run(base + ['--unresolved-symbols=ignore-all', '-o', elf])
    nm = subprocess.run(['nm', '-u', elf], capture_output=True, text=True).stdout.split()
    slots = sorted({s for s in nm if s.startswith('__kslot_')})
    table = imports_table()
    imports, defs = [], []
    for i, s in enumerate(slots):
        mod, name = s[len('__kslot_'):].split('__', 1)
        sig = table.get((mod, name))
        if sig is None:  # names with '-' are written with '_' in symbols
            for (m2, n2), s2 in table.items():
                if m2 == mod and n2.replace('-', '_') == name:
                    name, sig = n2, s2
        if sig is None:
            sys.exit(f'kcc: {mod}.{name} is not a runtime import')
        imports.append(f'{mod}:{name}:{sig}')
        defs.append(f'--defsym={s}={8 * (16 + i)}')
    run(base + defs + ['-o', elf])
    env = dict(os.environ)
    if opts.get('jit'):
        env['KXE_DYNCODE'] = opts['jit']
    kxepack = host_tool('kxepack', ['tools/kcc/kxepack.c', 'isolator/iso_kxe.c'])
    kverify = host_tool('kverify', ['tools/kcc/kverify.c', *VERIFIER_SRCS])
    run([kxepack, elf, out, opts.get('name') or os.path.splitext(os.path.basename(out))[0],
         opts.get('heap', '0'), *imports], env=env)
    # the verifier's verdict now, as the runtime will give it: a rejected
    # program fails the build like a link error (tools/kcc/where.sh names the instruction)
    if subprocess.run([kverify, out]).returncode:
        os.unlink(out)
        sys.exit('kcc: the verifier rejects ' + out + (' (KCC_WORK keeps prog.elf for where.sh)' if not os.environ.get('KCC_WORK') else ''))
    os.chmod(out, 0o755)  # a program, as a linker's output (build systems check it)


def main(argv):
    if any(a.startswith(('-print-', '--print-')) for a in argv):  # build systems asking about clang's runtime
        print('/dev/null')
        return
    if '-Wl,--version' in argv or '-Wl,-v' in argv:  # build systems asking which linker links: ld.lld
        os.execvp('ld.lld', ['ld.lld', '--version'])
    args = filter_args(argv)
    info = ('--version', '-version', '-v', '-V', '-dumpversion', '-dumpfullversion', '-dumpmachine', '-dumpspecs', '-qversion')
    has_input = any(not x.startswith('-') and x.endswith(('.c', '.s', '.S', '.o', '.obj', '.a') + CXX_EXT) for x in args)
    if any(a in ('-E', '-M', '-MM') for a in args) or not args or (any(a in info for a in args) and not has_input):
        cc = 'g++' if CXX else 'gcc'
        pp = ['-D__KCC_PREPROCESS_ONLY=1'] if '-E' in args else []
        os.execvp(cc, [cc, *GCC_FLAGS, *pp, *sys_includes(CXX), *args])
    opts, flags, srcs, objs, libs, out, compile_only, i = {}, [], [], [], [], None, False, 0
    while i < len(args):
        a = args[i]
        if a == '-o':
            out = args[i + 1]
            i += 2
            continue
        if a.startswith('--name='):
            opts['name'] = a[7:]
        elif a.startswith('--heap-mb='):
            opts['heap'] = a[10:]
        elif a.startswith('--jit-mb='):
            opts['jit'] = a[9:]
        elif a == '-c':
            compile_only = True
        elif a in ('-lm', '-lrt'):
            pass  # wasi-libc has the math and clock functions in libc itself
        elif a.startswith('-l') or a.endswith('.a'):
            libs.append(a)
        elif a.startswith('-L'):
            libs.insert(0, a)
        elif a.startswith('-Wl,'):
            libs.extend(x for x in a[4:].split(',') if x)
        elif a.endswith(('.c', '.s', '.S') + CXX_EXT) and not a.startswith('-'):
            srcs.append(a)
        elif a.endswith(('.o', '.obj', '.lo')) and not a.startswith('-'):
            objs.append(a)
        elif a in ('-include', '-isystem', '-I', '-D', '-U', '-MF', '-MT', '-MQ', '-x'):
            flags += [a, args[i + 1]]
            i += 2
            continue
        else:
            flags.append(a)
        i += 1
    keep = os.environ.get('KCC_WORK')  # keep the intermediate files there (debugging)
    if keep:
        os.makedirs(keep, exist_ok=True)
    with (contextlib.nullcontext(keep) if keep else tempfile.TemporaryDirectory(prefix='kcc.')) as work:
        if compile_only:
            for s in srcs:
                o = out if out and len(srcs) == 1 else os.path.splitext(os.path.basename(s))[0] + '.o'
                compile_one(s, o, flags, work)
            return
        for s in srcs:
            o = os.path.join(work, os.path.basename(s) + '.o')
            compile_one(s, o, flags, work)
            objs.append(o)
        if '-shared' in flags:  # a shared library: Kestrel links statically, so its archive (KST-204)
            out = out or 'a.out'
            if os.path.exists(out):
                os.remove(out)
            run(['ar', 'rcs', out, *objs])
            return
        cxxlibs = ['-lc++', '-lc++abi'] if CXX else []
        sdk = SDK_LINK if os.path.exists(SYSROOT + '/lib/wasm32-wasip1-threads/libkestrel-wasi.a') else []
        link(objs, libs + cxxlibs + sdk + (['-lc', '-lkrt', '-lkbuiltins'] if os.path.isdir(SYSROOT + '/lib') else []), out or 'a.out', opts, work)


if __name__ == '__main__':
    main(sys.argv[1:])
