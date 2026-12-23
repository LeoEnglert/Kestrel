# libpsl: public suffix list (libsoup cookies); the list compiled in
python3 "$KROOT/tools/debian/deb.py" fetch publicsuffix >/dev/null # the list: its own Debian package
k_meson -Druntime=no -Ddocs=false -Dpsl_file="$KROOT/build/debian/src/publicsuffix/public_suffix_list.dat"
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
