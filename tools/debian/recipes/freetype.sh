# FreeType: font rasterizer (zlib, libpng; without HarfBuzz to avoid the cycle)
k_meson -Dharfbuzz=disabled -Dbrotli=disabled -Dbzip2=disabled -Dpng=enabled -Dzlib=system -Dtests=disabled
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
