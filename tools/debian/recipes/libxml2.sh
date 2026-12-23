# libxml2: XML/HTML parser (WebKit: XSLT, SVG; needs zlib)
k_configure --enable-static --disable-shared --without-python --without-lzma --without-icu --with-zlib --without-debug --without-http --without-ftp --without-threads-alloc
make -j"$NPROC" libxml2.la
make DESTDIR="$SYSROOT" install-libLTLIBRARIES install-pkgconfigDATA
make -C include DESTDIR="$SYSROOT" install
find "$SYSROOT" -name "*.la" -delete
