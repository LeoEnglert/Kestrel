# Sourced after tools/debian/env.sh by tools/debian/ndeb.py (KST-88): the
# same recipes built natively by kestrel-cc (gcc/g++ -> verified machine
# code). The ABI is the wasm32-wasi one (32-bit pointers, wasi-libc's
# layout), so --host, meson's and CMake's settings stay; only the compilers,
# the sysroot (build/debian-native/sysroot) and the program step change.
export CC="$KROOT/tools/kcc/kcc" CXX="$KROOT/tools/kcc/kc++"
export AR=ar RANLIB=ranlib NM=nm
# gnulib's probe for it cannot compile (it returns a type from main) and says
# no; natively long double is double (-mlong-double-64)
export CFLAGS="$CFLAGS -DHAVE_SAME_LONG_DOUBLE_AS_DOUBLE=1" CXXFLAGS="$CXXFLAGS -DHAVE_SAME_LONG_DOUBLE_AS_DOUBLE=1"
# WebKit natively: CMake sees the wasm build's processor, so WebKit makes the
# same platform choices as there (32-bit, no x86 SIMD files; kcc's headers
# present the target as wasm32 to the code)
# and its code (Skia, simde) does not see gcc's SSE macros: they would pull
# in x86 intrinsics (and _mm_pause) instead of the portable paths
if [ "${PKG:-}" = wpewebkit ]; then
    export KESTREL_CPU=wasm32
    nosse="-U__MMX__ -U__SSE__ -U__SSE2__ -U__SSE_MATH__ -U__SSE2_MATH__ -U__MMX_WITH_SSE__ -U__FXSR__"
    export CFLAGS="$CFLAGS $nosse" CXXFLAGS="$CXXFLAGS $nosse"
fi
SYSROOT="$KROOT/build/debian-native/sysroot"
mkdir -p "$SYSROOT/usr/lib/pkgconfig" "$SYSROOT/usr/include"
export PKG_CONFIG_PATH="$SYSROOT/usr/lib/pkgconfig" PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
# kcc finds the libraries built so far (headers and -l) there
export KCC_EXTRA_SYSROOT="$SYSROOT/usr"
# recipes that name LLVM's archiver get binutils' (the objects are ELF)
mkdir -p "$KROOT/build/debian-native/bin"
ln -sf "$(command -v ar)" "$KROOT/build/debian-native/bin/llvm-ar-21"
ln -sf "$(command -v ranlib)" "$KROOT/build/debian-native/bin/llvm-ranlib-21"
export PATH="$KROOT/build/debian-native/bin:$PATH"

# k_program FILE [NAME]: kcc already wrote a verified-ready .kxe (whatever
# the build system named it)
k_program() {
    name=${2:-$(basename "$1" .wasm)}
    cp "$1" "$OUT/$name.kxe"
}

k_cmake() {
    cmake -G Ninja -S "${KCMAKE_SRC:-.}" -B kbuild -DCMAKE_TOOLCHAIN_FILE="$KROOT/tools/debian/native/kestrel.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_SHARED_LIBS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@"
}

k_meson() {
    cat > kestrel-cross.ini <<INI
[binaries]
c = '$CC'
cpp = '$CXX'
ar = 'ar'
strip = 'true'
pkg-config = '$PKG_CONFIG'
[built-in options]
c_args = ['-O2', '-g0']
cpp_args = ['-O2', '-g0']
[properties]
sys_root = '$SYSROOT'
pkg_config_libdir = '$SYSROOT/usr/lib/pkgconfig'
needs_exe_wrapper = true
[host_machine]
system = 'wasi'
cpu_family = 'wasm32'
cpu = 'wasm32'
endian = 'little'
INI
    meson setup kbuild --cross-file kestrel-cross.ini --prefix=/usr --libdir=lib --buildtype=release \
        --default-library=static --wrap-mode=nodownload "$@"
}
