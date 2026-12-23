# libpng: PNG images (needs zlib)
k_configure --enable-static --disable-shared --disable-tests --disable-tools
make -j"$NPROC" libpng16.la
k_install
