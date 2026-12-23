#!/bin/sh
# kgpu.sh OUT: builds OUT/bin/kgpu against the Mesa in OUT/prefix (build.sh)
set -eu
OUT=$(realpath -m "$1")
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
P=$OUT/prefix
mkdir -p "$OUT/bin"
gcc -std=gnu17 -O2 -Wall -Wextra -Werror -I"$P/include" -I"$ROOT/sdk/gl/include" "$ROOT/ports/gpu/kgpu.c" \
    -o "$OUT/bin/kgpu" -L"$P/lib" -lEGL -lGLESv2 -Wl,-rpath-link,"$P/lib" \
    -Wl,--disable-new-dtags,-rpath,'$ORIGIN/../prefix/lib'
