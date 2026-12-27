#!/bin/sh
# wasi-libc for native Kestrel programs (KST-88): the same source as the wasm
# build (tools/wasi/threads.sh downloads it, checksum checked there), compiled
# by kestrel-cc. Native long double is double (-mlong-double-64), so the
# wasm32 float.h (binary128) is replaced by the values of a 64-bit long double.
#   tools/kcc/build-libc.sh   -> build/kcc/sysroot
set -e
K=$(cd "$(dirname "$0")/../.." && pwd)
B="$K/build/kcc"
tar=$(ls "$K"/build/wasi/threads/wasi-libc-*.tar.gz | head -1)
[ -f "$tar" ] || { echo "build-libc: run tools/wasi/threads.sh first (it downloads wasi-libc)" >&2; exit 1; }
rm -rf "$B/wlsrc" "$B/sysroot"
mkdir -p "$B/wlsrc"
tar xzf "$tar" -C "$B/wlsrc" --strip-components=1
# size_t, ptrdiff_t, intptr_t, ssize_t: wasm32's clang makes them long, gcc's
# x32 int (__SIZE_TYPE__ unsigned int); both 32 bits, but C++ sees different
# types (operator new(size_t), mangled names): the native headers use gcc's
sed -i 's/^#define _Addr long$/#define _Addr int/' "$B/wlsrc/libc-top-half/musl/arch/wasm32/bits/alltypes.h.in"
sed -i 's/^typedef long ssize_t;$/typedef int ssize_t;/' "$B/wlsrc/libc-bottom-half/headers/public/__typedef_ssize_t.h"
grep -q '^#define _Addr int$' "$B/wlsrc/libc-top-half/musl/arch/wasm32/bits/alltypes.h.in"
cat > "$B/wlsrc/libc-top-half/musl/arch/wasm32/bits/float.h" <<'H'
#define FLT_EVAL_METHOD 0

#define LDBL_TRUE_MIN 4.94065645841246544177e-324L
#define LDBL_MIN 2.22507385850720138309e-308L
#define LDBL_MAX 1.79769313486231570815e+308L
#define LDBL_EPSILON 2.22044604925031308085e-16L

#define LDBL_MANT_DIG 53
#define LDBL_MIN_EXP (-1021)
#define LDBL_MAX_EXP 1024

#define LDBL_DIG 15
#define LDBL_MIN_10_EXP (-307)
#define LDBL_MAX_10_EXP 308

#define DECIMAL_DIG 17
H
# setjmp: a native jmp_buf (8 x 64 bits, as musl's x32 port), no wasm exceptions
sed -i 's/^#if !defined(__wasm_exception_handling__)$/#if !defined(__wasm_exception_handling__) \&\& !defined(__kestrel_native__)/' \
    "$B/wlsrc/libc-top-half/musl/include/setjmp.h"
echo 'typedef unsigned long long __jmp_buf[8];' > "$B/wlsrc/libc-top-half/musl/arch/wasm32/bits/setjmp.h"
# threads (wasi-threads model, native): TLS lives at the thread pointer ([r14+32]),
# so the wasm-only pieces go: the inline wasm in __copy_tls, the busy-wait
# globals (the runtime's futex wait works on every thread)
W="$B/wlsrc/libc-top-half/musl/src"
python3 - "$W" <<'PY'
import sys
w = sys.argv[1]
def patch(f, a, b):
    s = open(f).read(); assert a in s, (f, a); open(f, 'w').write(s.replace(a, b, 1))
patch(w + '/env/__init_tls.c', '  \t__asm__("local.get %0\\n"', '#ifndef __kestrel_native__\n  \t__asm__("local.get %0\\n"')
patch(w + '/env/__init_tls.c', ':: "r"(tls_base));\n', ':: "r"(tls_base));\n#endif\n')
import re
f = w + '/env/__init_tls.c'
t = open(f).read()
t2 = re.sub(r'__asm__\(\s*"\.globaltype __stack_pointer, i32\\n"\s*"global\.get __stack_pointer\\n"\s*"local\.set %0\\n"\s*: "=r"\(sp\)\);',
            'sp = (unsigned char *)__builtin_frame_address(0);', t)
assert t2 != t, 'stack pointer asm'
open(f, 'w').write(t2)
patch(w + '/thread/pthread_self.c', '#if !defined(__wasilibc_unmodified_upstream) && defined(__wasm__)',
      '#if !defined(__wasilibc_unmodified_upstream) && (defined(__wasm__) || defined(__kestrel_native__))')
open(w + '/thread/wasm32/wasi_thread_start.s', 'w').write('\t.text\n')  # tools/kcc/rt/thread.c
open(w + '/thread/wasm32/__wasilibc_busywait.c', 'w').write("""#include <stdint.h>
int __wasilibc_futex_wait_atomic_wait(volatile void *addr, int op, int val, int64_t max_wait_ns);
void __wasilibc_enable_futex_busywait_on_current_thread(void) {}
int __wasilibc_futex_wait_maybe_busy(volatile void *addr, int op, int val, int64_t max_wait_ns)
{
    return __wasilibc_futex_wait_atomic_wait(addr, op, val, max_wait_ns);
}
""")
PY
KCC_NO_SDK=1 make -C "$B/wlsrc" -j"$(nproc)" libc CC="$K/tools/kcc/kcc" AR=ar NM=nm THREAD_MODEL=posix LTO=no \
    SYSROOT="$B/sysroot" TARGET_TRIPLE=wasm32-wasip1-threads BUILTINS_LIB=/dev/null EXTRA_CFLAGS="-O2 -DNDEBUG" > "$B/libc.log" 2>&1 ||
    { tail -20 "$B/libc.log"; exit 1; }
# kestrel-cc's own runtime pieces (setjmp, ...): libkrt.a
mkdir -p "$B/rt"
# (rt/posix.c needs the SDK's headers; kcc.py links it into every program itself)
for f in "$K"/tools/kcc/rt/*; do
    case "$f" in */posix.c) continue ;; esac
    KCC_NO_SDK=1 "$K/tools/kcc/kcc" -O2 -c "$f" -o "$B/rt/$(basename "$f").o"
done
ar rcs "$B/sysroot/lib/wasm32-wasip1-threads/libkrt.a" "$B"/rt/*.o
# the compiler's runtime helpers (gcc calls __popcountdi2, __divti3, ...):
# compiler-rt's portable builtins from the LLVM source, built by kcc (the
# host's libgcc is not verified code): libkbuiltins.a
LT="$K/build/debian/dl/llvm-toolchain-22/llvm-toolchain-22_22.1.8.orig.tar.xz"
if [ ! -d "$B/llvm/compiler-rt/lib/builtins" ]; then
    top=$(tar tJf "$LT" | head -1 | cut -d/ -f1)
    mkdir -p "$B/llvm" && tar xJf "$LT" -C "$B/llvm" --strip-components=1 "$top/compiler-rt/lib/builtins"
fi
rm -rf "$B/builtins" && mkdir -p "$B/builtins"
for f in "$B"/llvm/compiler-rt/lib/builtins/*.c; do
    case "$(basename "$f")" in   # host or runtime matters, not code generation helpers
    atomic.c|clear_cache.c|enable_execute_stack.c|emutls.c|eprintf.c|gcc_personality_v0.c|os_version_check.c|\
    trampoline_setup.c|cpu_model*|aarch64*|crtbegin.c|crtend.c) continue ;;
    esac
    KCC_NO_SDK=1 "$K/tools/kcc/kcc" -O2 -w -c "$f" -o "$B/builtins/$(basename "$f" .c).o" 2>/dev/null ||
        echo "build-libc: builtin $(basename "$f") skipped"
done
L="$B/sysroot/lib/wasm32-wasip1-threads"
rm -f "$L/libkbuiltins.a" && ar rcs "$L/libkbuiltins.a" "$B"/builtins/*.o
# the Kestrel SDK's additions to wasi-libc, as the wasm build links them
# (sockets, processes, signals, ...): kestrel_crt.o and libkestrel-wasi.a.
# setjmp is libkrt's (kestrel_sjlj.c serves wasm's SjLj lowering).
mkdir -p "$B/sdk"
L="$B/sysroot/lib/wasm32-wasip1-threads"
for f in "$K"/sdk/wasi/*.c; do
    case "$f" in */kestrel_sjlj.c) continue ;; esac
    "$K/tools/kcc/kcc" -O2 -Wall -c "$f" -o "$B/sdk/$(basename "$f" .c).o"
done
mv "$B/sdk/kestrel_crt.o" "$L/kestrel_crt.o"
rm -f "$L/libkestrel-wasi.a" && ar rcs "$L/libkestrel-wasi.a" "$B"/sdk/*.o
echo "build-libc: $B/sysroot (C++: tools/kcc/build-libcxx.sh next)"
