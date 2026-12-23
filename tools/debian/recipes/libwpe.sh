# libwpe: WPE's platform interface; Kestrel's backend is linked in (KST-199)
k_meson -Denable-xkb=true -Dbuild-docs=false
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
# no legacy backend on Kestrel (WebKit uses the WPEPlatform API): an empty
# loader interface, weak so a real backend replaces it
cat > kestrel-loader.c <<'C'
#include <wpe/wpe.h>
__attribute__((weak)) struct wpe_loader_interface _wpe_loader_interface = { 0 };
C
$CC $CFLAGS -I include -I kbuild -c kestrel-loader.c -o kestrel-loader.o
$AR rcs "$SYSROOT/usr/lib/libwpe-1.0.a" kestrel-loader.o
