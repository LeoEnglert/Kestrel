# Sourced by tools/debian/deb.py before a recipe (KST-197). Recipes run in
# the unpacked source ($SRC) and put results in $OUT; $KROOT is the tree.
export CC="$KROOT/tools/debian/kcc" CXX="$KROOT/tools/debian/kc++"
export AR=llvm-ar-21 RANLIB=llvm-ranlib-21 NM=llvm-nm-21 STRIP=true
export CFLAGS="-O2 -g0" CXXFLAGS="-O2 -g0" LDFLAGS=""
export PKG_CONFIG_PATH="$KROOT/build/debian/sysroot/usr/lib/pkgconfig" PKG_CONFIG_LIBDIR="$KROOT/build/debian/sysroot/usr/lib/pkgconfig"
# meson, ninja, pkgconf: Ubuntu packages unpacked by deb.py (nothing installed)
KTOOLS="$KROOT/build/debian/tools/x"
export PATH="$KTOOLS/usr/bin:$PATH"
export PYTHONPATH="$KTOOLS/usr/lib/python3/dist-packages${PYTHONPATH:+:$PYTHONPATH}"
export LD_LIBRARY_PATH="$KTOOLS/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export RUBYLIB="$KTOOLS/usr/lib/ruby/3.3.0:$KTOOLS/usr/lib/x86_64-linux-gnu/ruby/3.3.0"
export PKG_CONFIG="$KTOOLS/usr/bin/pkgconf" PKG_CONFIG_SYSROOT_DIR="$KROOT/build/debian/sysroot"
HOST=wasm32-unknown-wasi
NPROC=$(nproc)

# modern config.sub/config.guess (old tarballs do not know wasm32-wasi)
k_config_sub() {
    for f in $(find . -name config.sub); do cp "$KROOT/build/debian/tools/config.sub" "$f"; done
    for f in $(find . -name config.guess); do cp "$KROOT/build/debian/tools/config.guess" "$f"; done
}

# the generated files of the release tarball stay as they are (no
# autotools on the build machine): newer than their inputs, in order
k_keep_generated() {
    for pat in aclocal.m4 configure config.h.in config.in stamp-h.in Makefile.in; do
        find . -name "$pat" -exec touch {} +
        sleep 1
    done
}

# the usual autotools cross build
k_configure() {
    k_config_sub
    k_keep_generated
    ./configure --host=$HOST --build="$(sh "$KROOT/build/debian/tools/config.guess")" --prefix=/usr \
        --disable-nls "$@"
}

# k_program FILE [NAME]: a built program into $OUT as NAME.wasm and the
# verified-ready NAME.kxe (isolated)
k_program() {
    name=${2:-$(basename "$1")}
    cp "$1" "$OUT/$name.wasm"
    # --native-casts: C as on Linux (cast function pointers); the map names the
    # code offsets a trap reports (code+0x...)
    "$KROOT/build/kestrel-iso" --native-casts --map "$OUT/$name.map" -n "$name" "$OUT/$name.wasm" -o "$OUT/$name.kxe"
}

# where libraries go: build/debian/sysroot (pkg-config finds them there)
SYSROOT="$KROOT/build/debian/sysroot"
mkdir -p "$SYSROOT/usr/lib/pkgconfig" "$SYSROOT/usr/include"

# k_cmake [ARGS]: CMake configure into ./kbuild with Ninja and the Kestrel toolchain
k_cmake() {
    cmake -G Ninja -S "${KCMAKE_SRC:-.}" -B kbuild -DCMAKE_TOOLCHAIN_FILE="$KROOT/tools/debian/cmake/kestrel.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_SHARED_LIBS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@"
}

# k_install [make args]: make install into the sysroot; libtool archives
# out, pkg-config files kept
k_install() {
    make DESTDIR="$SYSROOT" "$@" install
    find "$SYSROOT" -name '*.la' -delete
}

# k_meson [ARGS]: Meson cross build into ./kbuild (static libraries)
k_meson() {
    cat > kestrel-cross.ini <<INI
[binaries]
c = '$KROOT/tools/debian/kcc'
cpp = '$KROOT/tools/debian/kc++'
ar = 'llvm-ar-21'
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
