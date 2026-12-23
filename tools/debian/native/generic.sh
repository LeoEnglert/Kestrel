# A package without a recipe (KST-204): its own build system decides.
# Sourced like a recipe (after env.sh and native/env.sh), in the unpacked
# source. Meson, CMake or autotools (a generated configure), else a plain
# Makefile; then installed into the sysroot (libraries and headers for the
# packages built after it) and every Kestrel program it made goes to $OUT
# (kcc writes them whatever the build system names them; tests left out).
# KGENERIC_ARGS: extra options for the build system (ndeb.py auto passes
# none: a package that needs some gets a recipe).
set -eu
args=${KGENERIC_ARGS:-}
partial=0
# the build system as Debian builds it: debian/rules may name one
# (--buildsystem=X, -BX); else debhelper's order: autoconf, a Makefile,
# CMake, Meson
bs=$(sed -n 's/.*--buildsystem[= ]\([a-z_+]*\).*/\1/p; s/.*dh[^#]* -B\([a-z_+]*\).*/\1/p' debian/rules 2>/dev/null | head -1)
bs=${bs%%+*}
# and where its build files are (--sourcedirectory=build/cmake: lz4)
sd=$(sed -n 's/.*--sourcedirectory[= ]\([^ ]*\).*/\1/p; s/.*--sourcedir[= ]\([^ ]*\).*/\1/p' debian/rules 2>/dev/null | head -1)
sd=${sd#\$(CURDIR)/}
[ -n "$sd" ] && [ -d "$sd" ] || sd=.
# released without a generated configure: autoreconf (ndeb.py unpacked
# the autotools, KAUTOTOOLS)
# or whose Debian patches change the build files (debhelper runs
# dh_autoreconf then: dash)
patched=$(grep -lsE '^\+\+\+ [^ ]*(Makefile\.am|configure\.ac|configure\.in|\.m4)([[:space:]]|$)' debian/patches/* | head -1)
if { [ ! -f configure ] || [ -n "$patched" ]; } && { [ -f configure.ac ] || [ -f configure.in ]; } && [ -n "${KAUTOTOOLS:-}" ]; then
    echo "generic: autoreconf"
    PATH="$KAUTOTOOLS:$PATH" autoreconf -fi
    regenerated=1
fi
if [ -z "$bs" ]; then
    if [ -f configure ]; then bs=autoconf
    elif [ -f Makefile ] || [ -f makefile ] || [ -f GNUmakefile ]; then bs=makefile
    elif [ -f CMakeLists.txt ]; then bs=cmake
    elif [ -f meson.build ]; then bs=meson
    fi
fi
# the generated files stay as the release made them (no autotools here)
AUTO="ACLOCAL=true AUTOCONF=true AUTOMAKE=true AUTOHEADER=true MAKEINFO=true"
echo "generic: ${bs:-none}"
case "$bs" in
meson)
    k_meson $args
    ninja -C kbuild -j"$NPROC"
    DESTDIR="$SYSROOT" ninja -C kbuild install
    tree=kbuild ;;
cmake)
    KCMAKE_SRC=$sd k_cmake -DBUILD_TESTING=OFF $args
    ninja -C kbuild -j"$NPROC"
    DESTDIR="$SYSROOT" ninja -C kbuild install
    tree=kbuild ;;
autoconf)
    k_configure --disable-shared --enable-static $args
    make -j"$NPROC" $AUTO
    make DESTDIR="$SYSROOT" $AUTO install
    tree=. ;;
makefile)
    # a plain Makefile often also makes a shared library Kestrel has no use
    # for (or an x86-only part): what builds is kept (-k)
    make -k -j"$NPROC" CC="$CC" CXX="$CXX" AR="$AR" RANLIB="$RANLIB" $args || partial=1
    # its libraries and headers for the packages after it (xxhash for lz4)
    make -k DESTDIR="$SYSROOT" PREFIX=/usr prefix=/usr CC="$CC" CXX="$CXX" AR="$AR" RANLIB="$RANLIB" $args install ||
        echo "generic: not everything installed"
    tree=. ;;
*)
    echo "generic: no build system found (configure, Makefile, CMakeLists.txt, meson.build)" >&2
    exit 1 ;;
esac
find "$SYSROOT" -name '*.la' -delete 2>/dev/null || true
# the programs: files that start as a .kxe does ("KXE\0")
n=0
for f in $(find "$tree" -type f -perm -u+x ! -name '*.so*' ! -name '*.a' ! -name a.out ! -path '*/CMakeFiles/*' ! -path '*/test*' ! -path '*/.git/*' 2>/dev/null); do
    if [ "$(head -c 3 "$f" 2>/dev/null)" = KXE ]; then
        name=$(basename "$f")
        name=${name%.kxe}
        name=${name%.wasm}
        [ -e "$OUT/$name.kxe" ] || { cp "$f" "$OUT/$name.kxe"; n=$((n + 1)); }
    fi
done
echo "generic: $n program(s)"
if [ "$partial" = 1 ]; then
    [ "$n" -gt 0 ] || { echo "generic: the build failed and made no program" >&2; exit 1; }
    echo "generic: some parts did not build (kept what did)"
fi
