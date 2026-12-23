# libepoxy: GL function loading, which WebKit requires to build; Kestrel has
# no GL, so WebKit draws with Skia on the CPU and never calls it
k_meson -Dglx=no -Degl=yes -Dx11=false -Dtests=false -Ddocs=false
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
