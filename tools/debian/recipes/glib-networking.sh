# glib-networking: TLS for GIO (libsoup, WebKit) with OpenSSL, as the static
# library libgioopenssl.a (Kestrel loads no modules): programs register it
# with g_io_openssl_load(NULL) (tools/debian/checks/netcheck.c).
k_meson -Dgnutls=disabled -Dopenssl=enabled -Denvironment_proxy=enabled -Dlibproxy=disabled -Dgnome_proxy=disabled
ninja -C kbuild -j"$NPROC" tls/openssl/libgioopenssl.a
cp kbuild/tls/openssl/libgioopenssl.a "$SYSROOT/usr/lib/"
cat > "$SYSROOT/usr/lib/pkgconfig/gioopenssl.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
Name: gioopenssl
Description: GIO TLS backend (OpenSSL), static
Version: ${VERSION%%-*}
Requires: gio-2.0, openssl
Libs: -L\${libdir} -lgioopenssl
PC
