# libwebp: WebP images
k_cmake -DWEBP_BUILD_ANIM_UTILS=OFF -DWEBP_BUILD_CWEBP=OFF -DWEBP_BUILD_DWEBP=OFF -DWEBP_BUILD_GIF2WEBP=OFF -DWEBP_BUILD_IMG2WEBP=OFF -DWEBP_BUILD_VWEBP=OFF -DWEBP_BUILD_WEBPINFO=OFF -DWEBP_BUILD_WEBPMUX=OFF -DWEBP_BUILD_EXTRAS=OFF -DWEBP_ENABLE_SIMD=OFF -DWEBP_USE_THREAD=ON -DCMAKE_INSTALL_LIBDIR=lib
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" cmake --install kbuild
sed -i "s/ -lpthreads//; s/-lpthreads //" "$SYSROOT"/usr/lib/pkgconfig/libwebp*.pc "$SYSROOT"/usr/lib/pkgconfig/libsharpyuv.pc 2>/dev/null || true # cmake names libc's threads "pthreads"
