#!/bin/sh
# libc++ and libc++abi for native Kestrel programs (KST-88), from the LLVM 22
# source the build service downloaded, compiled by kestrel-cc (g++): like the
# wasm build (tools/debian/recipes/llvm-toolchain-22.sh), without exceptions.
#   tools/kcc/build-libcxx.sh   (after build-libc.sh)
set -e
K=$(cd "$(dirname "$0")/../.." && pwd)
B="$K/build/kcc"
# the build service's unpacked tools (cmake, ninja), nothing installed
X="$K/build/debian/tools/x"
export PATH="$X/usr/bin:$PATH" LD_LIBRARY_PATH="$X/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
T="$K/build/debian/dl/llvm-toolchain-22/llvm-toolchain-22_22.1.8.orig.tar.xz"
if [ ! -d "$B/llvm/libcxx" ]; then
    top=$(tar tJf "$T" | head -1 | cut -d/ -f1)
    mkdir -p "$B/llvm"
    tar xJf "$T" -C "$B/llvm" --strip-components=1 "$top/libcxx" "$top/libcxxabi" "$top/runtimes" "$top/cmake" \
        "$top/llvm/cmake" "$top/llvm/utils/llvm-lit" "$top/libc" "$top/third-party" "$top/libunwind"
fi
rm -rf "$B/libcxx-build"
cmake -G Ninja -S "$B/llvm/runtimes" -B "$B/libcxx-build" -DCMAKE_TOOLCHAIN_FILE="$K/tools/kcc/kestrel-native.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$B/sysroot" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
    -DCMAKE_C_COMPILER_WORKS=ON -DCMAKE_CXX_COMPILER_WORKS=ON -DLLVM_COMPILER_CHECKED=ON \
    -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_EXCEPTIONS=OFF -DLIBCXX_ENABLE_THREADS=ON \
    -DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXX_ENABLE_FILESYSTEM=ON -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF \
    -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_HAS_MUSL_LIBC=OFF -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF \
    -DLIBCXX_ENABLE_EXPERIMENTAL_LIBRARY=OFF -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF \
    -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_EXCEPTIONS=OFF -DLIBCXXABI_ENABLE_THREADS=ON \
    -DLIBCXXABI_HAS_PTHREAD_API=ON -DLIBCXXABI_SILENT_TERMINATE=ON -DLIBCXXABI_USE_LLVM_UNWINDER=OFF \
    -DLIBCXXABI_INCLUDE_TESTS=OFF -DLIBCXX_INSTALL_LIBRARY_DIR=lib/wasm32-wasip1-threads \
    -DLIBCXXABI_INSTALL_LIBRARY_DIR=lib/wasm32-wasip1-threads \
    -DLIBCXX_INSTALL_INCLUDE_DIR=include/wasm32-wasip1-threads/c++/v1 \
    -DLIBCXX_INSTALL_INCLUDE_TARGET_DIR=include/wasm32-wasip1-threads/c++/v1 > "$B/libcxx.log" 2>&1 || { tail -30 "$B/libcxx.log"; exit 1; }
ninja -C "$B/libcxx-build" -j"$(nproc)" cxx cxxabi >> "$B/libcxx.log" 2>&1 || { grep -E "error|kcc:" "$B/libcxx.log" | head -30; exit 1; }
ninja -C "$B/libcxx-build" install-cxx install-cxxabi >> "$B/libcxx.log" 2>&1 || { tail -20 "$B/libcxx.log"; exit 1; }
echo "build-libcxx: $(ls "$B"/sysroot/lib/wasm32-wasip1-threads/libc++*.a | tr '\n' ' ')"
