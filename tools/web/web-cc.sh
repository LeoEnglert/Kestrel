#!/bin/sh
# The C compiler of the web version, without the Linux toolchain (macOS): cc
# and wcc (ports/wcc) and their SDK, built with Zig (its clang and wasi-libc).
# Also the web version's own programs: its Web Browser (browser.c), the 3D
# demos (their frames stay in the page: KGL_WEB) and kgpu, their graphics card.
# On Linux `make web-cc` builds the same with the WASI toolchain.
#   -> build/web/cc/{cc,wcc,browser,cube,k3d-demo}.kxe, build/web/cc/kgpu,
#      build/web/cc/sdk/{c,examples}
set -eu
cd "$(dirname "$0")/../.."
command -v zig >/dev/null || { echo "web-cc: missing zig (brew install zig)" >&2; exit 1; }
OUT=build/web/cc
OBJ=$OUT/obj
XCC=build/ports/xcc
XCC_COMMIT=$(sed -n 's/^XCC_COMMIT *:= *//p' ports/wcc/port.mk)
XCC_HASH=$(sed -n 's/^XCC_HASH *:= *//p' ports/wcc/port.mk)
SRC=$XCC/xcc-$XCC_COMMIT
rm -rf "$OUT" && mkdir -p "$OBJ" "$XCC/bin"

# xcc's source, patched as in ports/wcc/port.mk
if [ ! -f "$SRC/.fetched" ]; then
    rm -rf "$SRC"
    tools/ports/fetch.sh "https://github.com/tyfkda/xcc/archive/$XCC_COMMIT.tar.gz" "$XCC_HASH" "$XCC"
    sed -e 's|const char \*root = "/usr";|const char *root = "/system/sdk/c";|' \
        -e 's|char template\[\] = "/tmp/xcc-XXXXXX.o";|char template[512]; kestrel_tmpname(template, sizeof template);|' \
        "$SRC/src/wcc/wcc.c" > "$SRC/wcc.new"
    grep -q '"/system/sdk/c"' "$SRC/wcc.new" && grep -q kestrel_tmpname "$SRC/wcc.new"
    mv "$SRC/wcc.new" "$SRC/src/wcc/wcc.c"
    touch "$SRC/.fetched"
fi

# a host wcc, which builds xcc's C library for programs
printf '#!/bin/sh\nexec zig ar "$@"\n' > "$XCC/bin/llvm-ar" && chmod +x "$XCC/bin/llvm-ar"
[ -f "$SRC/lib/wlibc.a" ] ||
    PATH="$PWD/$XCC/bin:$PATH" make -s -C "$SRC" wcc CC="cc -include $PWD/ports/wcc/kestrel_wcc.h" -j8

# the isolator, on this machine
cc -std=gnu17 -O2 -w -D_GNU_SOURCE -I. isolator/iso_emit.c isolator/iso_kxe.c isolator/iso_wasm.c isolator/wasm.c \
    isolator/wasm_validate.c isolator/tool/main.c -o "$OBJ/kestrel-iso"

# the programs: only WebAssembly features the isolator takes. -I and not
# -isystem: Zig looks into its own headers before -isystem folders
T="-target wasm32-wasi -mcpu=mvp+bulk_memory+sign_ext+nontrapping_fptoint+mutable_globals -O2 -g0"
W="-w -std=c11 -D_DEFAULT_SOURCE -DXCC_TARGET_ARCH=XCC_ARCH_WASM -DNDEBUG -I$SRC/src/util -I$SRC/src/cpp -I$SRC/src/cc/frontend -include ports/wcc/kestrel_wcc.h"
{
    for f in sdk/wasi/kestrel_*.c; do
        case $f in *_wrap.c | *_sjlj.c | *_ipc.c) continue ;; esac # not used by these programs
        echo "zig cc $T -Isdk/wasi/include -c $f -o $OBJ/k_$(basename "$f" .c).o"
    done
    echo "zig cc $T -Isdk/wasi/include -Wall -Wextra -Werror -c ports/wcc/cc.c -o $OBJ/cc.o"
    for f in ports/wcc/kestrel_wcc.c "$SRC"/src/wcc/*.c "$SRC"/src/cc/frontend/*.c "$SRC"/src/util/archive.c "$SRC"/src/util/util.c \
        "$SRC"/src/util/table.c "$SRC"/src/cpp/preprocessor.c "$SRC"/src/cpp/pp_parser.c "$SRC"/src/cpp/macro.c; do
        echo "zig cc $T -Isdk/wasi/include $W -c $f -o $OBJ/w_$(basename "$f" .c).o"
    done
    G="zig cc $T -Isdk/wasi/include -Isdk/gl/include -Isdk/gl -Isdk/k3d -Iports/stb -idirafter sdk/include -DKGL_WEB -w"
    echo "zig cc $T -Isdk/wasi/include -idirafter sdk/include -Wall -Wextra -Werror -c tools/web/browser.c -o $OBJ/browser.o"
    for f in sdk/gl/kgl.c sdk/k3d/k3d.c programs/cube/cube.c; do echo "$G -c $f -o $OBJ/$(basename "$f" .c).o"; done
    echo "$G -c programs/k3d-demo/main.c -o $OBJ/k3d-demo.o"
    echo "zig cc -target x86_64-linux-musl -static -O2 -s -Wall -Wextra -Werror -I. tools/web/kgpu.c -o $OUT/kgpu"
} | tr '\n' '\0' | xargs -0 -P 8 -n 1 sh -c
CRT=$OBJ/k_kestrel_crt.o
mv "$CRT" "$OBJ/crt.o"
zig ar rcs "$OBJ/libk.a" "$OBJ"/k_*.o
L="-s -Wl,-z,stack-size=1048576 -Wl,--import-symbols $OBJ/crt.o $OBJ/libk.a -lwasi-emulated-signal"
zig cc $T "$OBJ/cc.o" $L -o "$OBJ/cc.wasm"
zig cc $T "$OBJ"/w_*.o $L -o "$OBJ/wcc.wasm"
zig cc $T "$OBJ/browser.o" $L -o "$OBJ/browser.wasm"
zig cc $T "$OBJ/cube.o" "$OBJ/kgl.o" $L -o "$OBJ/cube.wasm"
zig cc $T "$OBJ/k3d-demo.o" "$OBJ/k3d.o" "$OBJ/kgl.o" $L -o "$OBJ/k3d-demo.wasm"
for p in cc wcc browser cube k3d-demo; do "$OBJ/kestrel-iso" -n $p -o "$OUT/$p.kxe" "$OBJ/$p.wasm"; done

# the SDK tree, as ports/wcc/port.mk lays it out
S=$OUT/sdk
mkdir -p "$S/c/lib" "$S/c/doc" "$S/examples"
cp -r "$SRC/include" "$S/c/include"
cp "$SRC/lib/wcrt0.a" "$SRC/lib/wlibc.a" "$S/c/lib/"
cp sdk/include/ui.h sdk/include/kestrel_ui.h "$S/c/include/"
cp sdk/c/doc/libc.txt "$S/c/doc/"
cp sdk/c/examples/* "$S/examples/"
rm -rf "$OBJ"
echo "web-cc: $OUT (cc, wcc, browser, cube, k3d-demo, kgpu, sdk)"
