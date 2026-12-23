# Brotli: compression (HTTP, WOFF2)
k_cmake -DBROTLI_DISABLE_TESTS=ON -DBROTLI_BUILD_TOOLS=OFF -DCMAKE_INSTALL_LIBDIR=lib
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
