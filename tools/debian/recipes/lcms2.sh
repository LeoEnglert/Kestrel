# Little CMS: colour management (WebKit images)
k_meson -Dfastfloat=false -Dthreaded=false -Djpeg=disabled -Dtiff=disabled -Dutils=false -Dsamples=false
ninja -C kbuild -j"$NPROC"
DESTDIR="$SYSROOT" ninja -C kbuild install
