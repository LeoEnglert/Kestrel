# OpenSSL: TLS for glib-networking (libsoup, WebKit). Generic 32-bit, no
# assembly, static; randomness from getrandom(); CA certificates are
# Kestrel's (/system/config/ca-certificates.crt, the curl port's bundle).
sed -i 's|^#define X509_CERT_FILE OPENSSLDIR "/cert.pem"|#define X509_CERT_FILE "/system/config/ca-certificates.crt"|' include/internal/common.h
grep -q 'X509_CERT_FILE "/system/config/ca-certificates.crt"' include/internal/common.h
./Configure linux-generic32 no-asm no-shared no-module no-dso no-engine no-afalgeng no-async no-ui-console \
    no-tests no-docs no-apps no-sock no-secure-memory --with-rand-seed=getrandom \
    --prefix=/usr --libdir=lib --openssldir=/system/config/ssl \
    CC="$CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="$CFLAGS -D_WASI_EMULATED_SIGNAL"
make -j"$NPROC" build_libs
make DESTDIR="$SYSROOT" install_dev
