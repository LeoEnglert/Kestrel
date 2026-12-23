# PCRE2: regular expressions (GLib needs the 8-bit library)
k_configure --enable-static --disable-shared --disable-pcre2grep-jit --disable-jit --enable-pcre2-16=no --enable-pcre2-32=no
make -j"$NPROC" libpcre2-8.la libpcre2-posix.la
make DESTDIR="$SYSROOT" install-libLTLIBRARIES install-includeHEADERS install-nodist_includeHEADERS install-pkgconfigDATA
find "$SYSROOT" -name '*.la' -delete
