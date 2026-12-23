# libjpeg-turbo: JPEG images (no SIMD: WebAssembly); installed by hand
# (its install step wants the command-line tools)
k_cmake -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_SIMD=OFF -DWITH_TURBOJPEG=OFF -DWITH_JAVA=OFF
ninja -C kbuild -j"$NPROC" jpeg-static
cp kbuild/libjpeg.a "$SYSROOT/usr/lib/"
cp jpeglib.h jmorecfg.h jerror.h kbuild/jconfig.h "$SYSROOT/usr/include/"
sed -e 's|^prefix=.*|prefix=/usr|' -e 's|^libdir=.*|libdir=${prefix}/lib|' -e 's|^includedir=.*|includedir=${prefix}/include|' \
    kbuild/pkgscripts/libjpeg.pc > "$SYSROOT/usr/lib/pkgconfig/libjpeg.pc"
