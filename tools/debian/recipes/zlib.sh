# zlib: compression (libz.a + zlib.pc into the sysroot)
CHOST=wasm32 ./configure --static --prefix=/usr
make -j"$NPROC" libz.a
k_install
