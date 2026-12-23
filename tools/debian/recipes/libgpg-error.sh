# libgpg-error: error codes for libgcrypt. Its lock type is the platform's
# pthread_mutex_t: 24 bytes, zero to start (as on 32-bit Linux)
cp src/syscfg/lock-obj-pub.riscv32-unknown-linux-gnu.h src/syscfg/lock-obj-pub.wasm32-unknown-wasi.h
CC_FOR_BUILD=cc k_configure --enable-static --disable-shared --disable-doc --disable-tests --disable-languages

make -C src err-sources.h err-codes.h code-to-errno.h code-from-errno.h err-sources-sym.h err-codes-sym.h errnos-sym.h gpg-error.h gpgrt.h
make -j"$NPROC" -C src libgpg-error.la gpg-error.pc
make -C src DESTDIR="$SYSROOT" install-libLTLIBRARIES install-nodist_includeHEADERS install-pkgconfigDATA install-binSCRIPTS install-m4dataDATA
find "$SYSROOT" -name "*.la" -delete
