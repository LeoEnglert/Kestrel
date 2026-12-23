# libsoup 3: HTTP for WebKit (glib, sqlite, libpsl, nghttp2, brotli)
k_meson -Dgssapi=disabled -Dntlm=disabled -Dbrotli=enabled -Dtls_check=false -Dintrospection=disabled -Dvapi=disabled -Ddocs=disabled -Ddoc_tests=false -Dtests=false -Dautobahn=disabled -Dsysprof=disabled -Dpkcs11_tests=disabled
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
# the check program: HTTPS through libsoup (tools/debian/checks/netcheck.c)
$CC -O1 "$KROOT/tools/debian/checks/netcheck.c" -o netcheck $($PKG_CONFIG --cflags --libs --static libsoup-3.0 gioopenssl)
k_program netcheck
