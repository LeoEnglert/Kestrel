#!/bin/sh
# build.sh OUT: the graphics card's user-space part (KST-228, E24), a system
# part like the kernel and its firmware, from Debian's verified sources:
#   libdrm (MIT): the kernel's DRM interface, AMD and Radeon helpers
#   LLVM 19 (Apache-2.0 WITH LLVM-exception): shader compiler back ends for
#     AMD GPUs (radeonsi) and for the CPU (llvmpipe)
#   Mesa 25 (MIT): OpenGL ES with EGL and GBM; drivers radeonsi (AMD
#     Radeon, e.g. Vega), virgl (QEMU's virtio-gpu), llvmpipe (any
#     computer, drawn by the CPU)
# Mesa runs in Kestrel's GPU helper (kgpu), never in the runtime: a driver
# fault ends the helper, not the OS. Programs reach the GPU only through
# the runtime's checked GPU API.
# Output: OUT/prefix (headers, libraries, Mesa's drivers), OUT/bin/kgpu
set -eu
OUT=$(realpath -m "$1")
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=$ROOT/build/ports/gpu
SRC=$ROOT/build/debian/src
X=$ROOT/build/debian/tools/x
P=$OUT/prefix
JOBS=${JOBS:-$(nproc)}
mkdir -p "$W" "$P"
export PATH="$X/usr/bin:$PATH" LD_LIBRARY_PATH="$X/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PYTHONPATH="$X/usr/lib/python3/dist-packages:$W/py/usr/lib/python3/dist-packages"
export PKG_CONFIG_PATH="$P/lib/pkgconfig:/usr/lib/x86_64-linux-gnu/pkgconfig:/usr/share/pkgconfig"
export PKG_CONFIG_LIBDIR="$PKG_CONFIG_PATH"

for s in libdrm mesa llvm-toolchain-19; do
    [ -d "$SRC/$s" ] || python3 "$ROOT/tools/debian/deb.py" fetch "$s"
done
# Mesa's build asks Python's "packaging" for versions: Debian's, unpacked here
[ -d "$W/py/usr/lib/python3/dist-packages/packaging" ] || python3 "$ROOT/tools/debian/deb.py" binary python3-packaging "$W/py"

# ---- libdrm
if [ ! -f "$P/lib/libdrm_amdgpu.so" ]; then
    rm -rf "$W/drm"
    meson setup "$W/drm" "$SRC/libdrm" --prefix="$P" --libdir=lib --buildtype=release \
        -Dintel=disabled -Dradeon=enabled -Damdgpu=enabled -Dnouveau=disabled -Dvmwgfx=disabled \
        -Domap=disabled -Dexynos=disabled -Dfreedreno=disabled -Dtegra=disabled -Dvc4=disabled \
        -Detnaviv=disabled -Dcairo-tests=disabled -Dman-pages=disabled -Dvalgrind=disabled \
        -Dtests=false -Dinstall-test-programs=false -Dudev=false
    ninja -C "$W/drm" -j"$JOBS" install
fi

# ---- LLVM: the libraries and llvm-config only (X86 for llvmpipe, AMDGPU for radeonsi)
L=$P/llvm
if [ ! -x "$L/bin/llvm-config" ]; then
    cmake -G Ninja -S "$SRC/llvm-toolchain-19/llvm" -B "$W/llvm" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$L" -DLLVM_TARGETS_TO_BUILD="X86;AMDGPU" -DLLVM_ENABLE_PROJECTS= \
        -DLLVM_BUILD_TOOLS=OFF -DLLVM_BUILD_UTILS=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
        -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_RTTI=ON \
        -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF \
        -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_ASSERTIONS=OFF
    ninja -C "$W/llvm" -j"$JOBS" install llvm-config
    mkdir -p "$L/bin" && cp "$W/llvm/bin/llvm-config" "$L/bin/"
fi

# ---- Mesa
# glibc 2.43 declares C11's call_once in <stdlib.h>: Mesa's own C11 threads
# then collide with it. The system's <threads.h> (as newer Mesa does).
python3 - "$SRC/mesa/meson.build" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = "  if with_platform_android\n    # Current only Android's c11 <threads.h> are verified\n    pre_args += '-DHAVE_THRD_CREATE'"
if a in s:
    s = s.replace(a, "  if true # Kestrel: glibc's <threads.h> too\n    pre_args += '-DHAVE_THRD_CREATE'")
    open(p, 'w').write(s)
PY
# glibc's mtx_t and cnd_t are pthread's types in a union (its own mtx_lock
# casts too): Mesa passes them on in more places; a warning, not an error
sed -i "s/'-Werror=incompatible-pointer-types',/'-Wno-error=incompatible-pointer-types',/" "$SRC/mesa/meson.build"
sed -i 's/pthread_cond_timedwait(&cond->cond, mtx, abs_time)/pthread_cond_timedwait(\&cond->cond, (pthread_mutex_t *)mtx, abs_time)/; s/pthread_cond_wait(&cond->cond, mtx)/pthread_cond_wait(\&cond->cond, (pthread_mutex_t *)mtx)/' "$SRC/mesa/src/util/cnd_monotonic.c"
if [ ! -f "$P/lib/libEGL.so" ]; then
    rm -rf "$W/mesa"
    printf '[binaries]\nllvm-config = '"'%s'"'\n' "$L/bin/llvm-config" > "$W/native.ini"
    meson setup "$W/mesa" "$SRC/mesa" --native-file "$W/native.ini" --prefix="$P" --libdir=lib \
        --buildtype=release -Db_ndebug=true \
        -Dplatforms= -Degl-native-platform=surfaceless -Dgallium-drivers=radeonsi,virgl,llvmpipe \
        -Dvulkan-drivers= -Degl=enabled -Dgbm=enabled -Dglx=disabled -Dgles1=disabled -Dgles2=enabled \
        -Dopengl=true -Dshared-glapi=enabled -Dglvnd=disabled -Dllvm=enabled -Dshared-llvm=disabled \
        -Dxmlconfig=disabled -Dexpat=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled \
        -Dzstd=enabled -Dvideo-codecs= -Dgallium-va=disabled -Dgallium-vdpau=disabled -Dgallium-xa=disabled \
        -Dgallium-nine=false -Dgallium-opencl=disabled -Dgallium-rusticl=false -Dbuild-tests=false \
        -Dtools= -Dosmesa=false -Dperfetto=false -Dmicrosoft-clc=disabled \
        -Dshader-cache=enabled -Dselinux=false
    ninja -C "$W/mesa" -j"$JOBS" install
fi
# ---- kgpu, the helper (also rebuilt by make image when its source changes)
sh "$ROOT/ports/gpu/kgpu.sh" "$OUT"
echo "gpu: Mesa $(cat "$SRC/mesa/VERSION") in $P, kgpu in $OUT/bin"
