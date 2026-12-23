# HarfBuzz: text shaping (C++; freetype, glib)
k_meson -Dfreetype=enabled -Dglib=enabled -Dgobject=disabled -Dcairo=disabled -Dicu=enabled -Dgraphite2=disabled -Dtests=disabled -Ddocs=disabled -Dbenchmark=disabled -Dintrospection=disabled -Dutilities=disabled -Dchafa=disabled
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
