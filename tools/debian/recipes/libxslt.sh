# libxslt: XSLT for WebKit (libxml2)
k_configure --enable-static --disable-shared --without-python --without-crypto --without-debugger --without-profiler --without-plugins
make -j"$NPROC" -C libxslt libxslt.la
make -C libxslt DESTDIR="$SYSROOT" install-libLTLIBRARIES install-xsltincHEADERS install-nodist_xsltincHEADERS
make DESTDIR="$SYSROOT" install-pkgconfigDATA
find "$SYSROOT" -name "*.la" -delete
