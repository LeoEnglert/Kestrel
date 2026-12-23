# WOFF2: web fonts (C++; brotli); libraries only, installed by hand
k_cmake -DCMAKE_INSTALL_LIBDIR=lib -DCANONICAL_PREFIXES=ON
ninja -C kbuild -j"$NPROC" woff2common woff2dec woff2enc
cp kbuild/libwoff2common.a kbuild/libwoff2dec.a kbuild/libwoff2enc.a "$SYSROOT/usr/lib/"
mkdir -p "$SYSROOT/usr/include/woff2" && cp include/woff2/*.h "$SYSROOT/usr/include/woff2/"
cp kbuild/libwoff2*.pc "$SYSROOT/usr/lib/pkgconfig/"
