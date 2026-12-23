# Lua 5.4: interpreter and compiler. Debian's Makefile needs libtool, so the
# sources are compiled directly. dlopen is not available: C modules must be
# linked in.
cd src
# what debian/rules generates
printf '#ifndef _LUA_DEB_MULTIARCH_\n#define _LUA_DEB_MULTIARCH_\n#define DEB_HOST_MULTIARCH "wasm32-kestrel"\n#endif\n' > lua5.4-deb-multiarch.h
CORE="lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser lstate lstring ltable ltm lundump lvm lzio"
LIBS="lauxlib lbaselib lcorolib ldblib liolib lmathlib loadlib loslib lstrlib ltablib lutf8lib linit"
objs=""
for f in $CORE $LIBS; do
    $CC $CFLAGS -DLUA_USE_POSIX -c $f.c -o $f.o
    objs="$objs $f.o"
done
$CC $CFLAGS -DLUA_USE_POSIX lua.c $objs -lm -o lua
$CC $CFLAGS -DLUA_USE_POSIX luac.c $objs -lm -o luac
k_program lua lua
k_program luac luac
