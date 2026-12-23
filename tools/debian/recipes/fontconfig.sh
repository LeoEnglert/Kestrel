# fontconfig: finds fonts (freetype, expat). Fonts and configuration are
# shared data: /system/data/fonts (fonts-dejavu, fonts-liberation), its
# configuration in /system/data/fonts/conf and conf.d (shipped from out/data)
F=/system/data/fonts
k_meson -Ddoc=disabled -Dtests=disabled -Dtools=disabled -Dcache-build=disabled -Dnls=disabled \
    -Dbaseconfig-dir=$F/conf -Dconfig-dir=$F/conf.d -Dcache-dir=$F/cache -Dtemplate-dir=$F/conf.avail \
    -Ddefault-fonts-dirs=$F
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
# Kestrel's files are plain files: conf.d's links become copies
mkdir -p "$OUT/data/fonts/conf" "$OUT/data/fonts/conf.d"
cp "$SYSROOT$F/conf/fonts.conf" "$OUT/data/fonts/conf/"
cp -L "$SYSROOT$F/conf.d/"*.conf "$OUT/data/fonts/conf.d/"
rm -rf "$SYSROOT/system/fonts"
