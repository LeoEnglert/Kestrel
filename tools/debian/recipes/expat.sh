# expat: XML parser (fontconfig needs it)
KCMAKE_SRC=expat k_cmake -DEXPAT_BUILD_TOOLS=OFF -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF \
    -DEXPAT_BUILD_DOCS=OFF -DEXPAT_SHARED_LIBS=OFF
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
