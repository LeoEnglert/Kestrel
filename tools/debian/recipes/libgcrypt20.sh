# libgcrypt: WebKit's WebCrypto. Portable C (no assembly); randomness from
# getrandom() through the Linux random module
CC_FOR_BUILD=cc k_configure --enable-static --disable-shared --disable-asm --disable-doc --enable-random=linux \
    --disable-jent-support --disable-padlock-support --disable-aesni-support --disable-pclmul-support \
    --with-libgpg-error-prefix="$SYSROOT/usr" GPGRT_CONFIG="$SYSROOT/usr/bin/gpgrt-config --libdir=$SYSROOT/usr/lib"
make -C src gcrypt.h
for d in compat mpi cipher random; do make -j"$NPROC" -C $d; done
make -j"$NPROC" -C src libgcrypt.la
make -C src DESTDIR="$SYSROOT" install-libLTLIBRARIES install-nodist_includeHEADERS install-pkgconfigDATA
find "$SYSROOT" -name "*.la" -delete
