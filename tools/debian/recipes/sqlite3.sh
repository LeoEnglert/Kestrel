# SQLite: libsoup (HSTS, cookies), WebKit (storage)
# Debian builds the parser generator lemon with the target compiler (to ship
# it); here it runs on the build machine, so it is made natively first.
BUILD_CC=cc k_configure --enable-static --disable-shared --disable-readline --disable-editline --enable-threadsafe \
    --disable-load-extension
cc -O1 -o lemon tool/lemon.c && cp tool/lempar.c .
make -j"$NPROC" -o lemon libsqlite3.la
make -o lemon sqlite3.pc
cp .libs/libsqlite3.a "$SYSROOT/usr/lib/"
cp sqlite3.h src/sqlite3ext.h "$SYSROOT/usr/include/"
cp sqlite3.pc "$SYSROOT/usr/lib/pkgconfig/"
find "$SYSROOT" -name "*.la" -delete
