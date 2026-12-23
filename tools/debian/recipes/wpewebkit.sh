# WPE WebKit: the browser engine (KST-199/200). No JIT (the C loop
# interpreter), Skia drawing on the CPU, the WPEPlatform API (Kestrel's
# platform lives in the browser), system malloc, no media/GPU/sandbox (Kestrel
# isolates each program itself). Kestrel's choices are the port's private
# options, so they go into OptionsWPE.cmake.
python3 "$KROOT/tools/debian/patches/wpewebkit.py"
# WTF knows Kestrel as a Unix; simde's half floats in portable code (wasm32
# has no _Float16)
# libc++'s hardening (WebKit turns it on with libc++) traps on spans WebKit
# makes from a null pointer and a length, e.g. StringImpl's constructors;
# upstream WPE runs on libstdc++, which has no such check: off, like there.
export CFLAGS="$CFLAGS -D__unix__=1 -DSIMDE_FLOAT16_API=1" CXXFLAGS="${CXXFLAGS:-$CFLAGS} -D__unix__=1 -DSIMDE_FLOAT16_API=1"
ruby=$(command -v ruby3.3)
# every link gets the static libraries' own dependencies (CMake's Find
# modules name only the top library: gobject without libffi, ...)
deps=$($PKG_CONFIG --libs --static gio-2.0 gobject-2.0 gmodule-2.0 gthread-2.0 libsoup-3.0 harfbuzz-icu icu-uc icu-i18n \
    freetype2 fontconfig libxml-2.0 libxslt sqlite3 libpng libjpeg libwebp libwebpdemux libwebpmux lcms2 libwoff2dec \
    libgcrypt libtasn1 xkbcommon wpe-1.0 epoxy zlib gioopenssl | sed "s/-Wl,--export-dynamic//")
k_cmake -DPORT=WPE -DRUBY_EXECUTABLE="$ruby" -DUNIFDEF_EXECUTABLE="$(command -v unifdef)" \
    -DENABLE_WPE_PLATFORM=ON -DENABLE_WPE_PLATFORM_DRM=OFF -DENABLE_WPE_PLATFORM_WAYLAND=OFF -DENABLE_WPE_PLATFORM_HEADLESS=ON \
    -DENABLE_DOCUMENTATION=OFF -DENABLE_INTROSPECTION=OFF -DENABLE_JOURNALD_LOG=OFF -DENABLE_WPE_QT_API=OFF \
    -DUSE_ATK=OFF -DUSE_FLITE=OFF -DUSE_GBM=OFF -DUSE_LIBDRM=OFF -DUSE_LIBBACKTRACE=OFF -DUSE_SYSPROF_CAPTURE=OFF \
    -DENABLE_WEBDRIVER=OFF -DENABLE_SPEECH_SYNTHESIS=OFF -DENABLE_GAMEPAD=OFF -DENABLE_ENCRYPTED_MEDIA=OFF \
    -DUSE_AVIF=OFF -DUSE_JPEGXL=OFF -DUSE_LCMS=ON -DUSE_WOFF2=ON -DENABLE_XSLT=ON -DENABLE_PDFJS=OFF \
    -DUSE_SYSTEM_UNIFDEF=ON -DENABLE_MINIBROWSER=OFF -DENABLE_API_TESTS=OFF \
    -DUSE_CXX_STDLIB_ASSERTIONS=OFF \
    -DCMAKE_C_STANDARD_LIBRARIES="$deps" -DCMAKE_CXX_STANDARD_LIBRARIES="$deps"
[ -n "${KWPE_CONFIGURE_ONLY:-}" ] && exit 0
# about 1.5 GB per compile job: at most 8
ninja -C kbuild -j"$(( NPROC > 8 ? 8 : NPROC ))"
# the JavaScript shell (the engine's processes are part of the browser, below)
k_program kbuild/bin/jsc.wasm jsc
# headers and libraries for Kestrel's programs on WebKit (the browser,
# browser): the public libraries install, the internal ones are copied, and
# wpe-webkit-kestrel.pc names them all with their dependencies
DESTDIR="$SYSROOT" ninja -C kbuild install
for l in WebCore Skia JavaScriptCore PAL WTF xdgmime; do cp "kbuild/lib/lib$l.a" "$SYSROOT/usr/lib/"; done
cat > "$SYSROOT/usr/lib/pkgconfig/wpe-webkit-kestrel.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: wpe-webkit-kestrel
Description: WPE WebKit for Kestrel programs (static)
Version: ${VERSION%%-*}
Cflags: -I\${includedir}/wpe-webkit-2.0 -I\${includedir}/wpe-webkit-2.0/wpe-platform
Libs: -L\${libdir} -lWPEWebKit-2.0 -lWPEPlatform-2.0 -lWebCore -lSkia -lJavaScriptCore -lPAL -lWTF -lxdgmime $deps
PC
# the browser (and WebKit's processes in it) links in its own step
KROOT="$KROOT" sh "$KROOT/tools/debian/browser.sh"
