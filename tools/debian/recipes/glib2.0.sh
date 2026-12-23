# GLib: the base of GTK, libsoup and WebKit (glib, gobject, gio, gmodule)
k_meson -Dtests=false -Dinstalled_tests=false -Dnls=disabled -Dselinux=disabled -Dxattr=false \
    -Dlibmount=disabled -Dman-pages=disabled -Ddtrace=disabled -Dsystemtap=disabled -Dsysprof=disabled \
    -Dintrospection=disabled -Ddocumentation=false -Dbsymbolic_functions=false -Dglib_debug=disabled
# Kestrel's shared data (MIME database, ...) is in /system/data, not /usr/share
sed -i 's|data_dirs = "/usr/local/share/:/usr/share/";|data_dirs = "/system/data/";|' glib/gutils.c gio/xdgmime/xdgmime.c
grep -q 'data_dirs = "/system/data/";' glib/gutils.c
grep -q 'data_dirs = "/system/data/";' gio/xdgmime/xdgmime.c
# gio calls get_fs_type(f_type) on statvfs systems but defines it only for statfs
sed -i '/HAVE_STRUCT_STATVFS_F_TYPE/d' kbuild/config.h
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
# the check program (tools/debian/checks/glibcheck.c)
$CC -O1 "$KROOT/tools/debian/checks/glibcheck.c" -o glibcheck $($PKG_CONFIG --cflags --libs --static gio-2.0)
k_program glibcheck
