# libxkbcommon: keyboard maps for WPE (keymaps under /system/data/xkb);
# only the library (its tests need a terminal API)
k_meson -Denable-tools=false -Denable-docs=false -Denable-wayland=false -Denable-x11=false -Denable-xkbregistry=false \
    -Denable-bash-completion=false -Dxkb-config-root=/system/data/xkb -Dx-locale-root=/system/data/xkb/locale
ninja -C kbuild -j"$NPROC" libxkbcommon.a
cp kbuild/libxkbcommon.a "$SYSROOT/usr/lib/"
mkdir -p "$SYSROOT/usr/include/xkbcommon" && cp include/xkbcommon/*.h "$SYSROOT/usr/include/xkbcommon/"
cp kbuild/meson-private/xkbcommon.pc "$SYSROOT/usr/lib/pkgconfig/"
