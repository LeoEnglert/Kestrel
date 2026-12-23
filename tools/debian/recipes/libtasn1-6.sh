# libtasn1: ASN.1 for WebKit (certificates in WebCrypto)
k_configure --enable-static --disable-shared --disable-doc --disable-valgrind-tests
make -j"$NPROC" -C lib
make -C lib DESTDIR="$SYSROOT" install
find "$SYSROOT" -name "*.la" -delete
