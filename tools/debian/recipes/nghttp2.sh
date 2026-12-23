# nghttp2: HTTP/2 for libsoup (library only)
k_cmake -DENABLE_LIB_ONLY=ON -DBUILD_STATIC_LIBS=ON -DENABLE_DOC=OFF -DBUILD_TESTING=OFF -DCMAKE_INSTALL_LIBDIR=lib
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
