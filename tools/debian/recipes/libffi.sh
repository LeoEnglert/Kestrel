# libffi: Debian's libffi has no WebAssembly backend for WASI, so the
# library is tools/debian/libffi-wasm (libffi 3.4 API, ffi_call through
# generated callers); the Debian source only gives its version.
L="$KROOT/tools/debian/libffi-wasm"
python3 "$L/calls_gen.py" calls.c
$CC -O2 -c "$L/ffi.c" -o ffi.o
$CC -O1 -c calls.c -o calls.o
llvm-ar-21 rcs "$SYSROOT/usr/lib/libffi.a" ffi.o calls.o
cp "$L/ffi.h" "$SYSROOT/usr/include/ffi.h"
cat > "$SYSROOT/usr/lib/pkgconfig/libffi.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: libffi
Description: libffi API for wasm32 (Kestrel)
Version: ${VERSION#*:}
Libs: -L\${libdir} -lffi
Cflags: -I\${includedir}
PC
sed -i 's/^Version: \([0-9.]*\).*/Version: \1/' "$SYSROOT/usr/lib/pkgconfig/libffi.pc"
