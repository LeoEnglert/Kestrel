#!/bin/sh
# Build the Kestrel kernel: pinned Linux LTS + tools/vm/kernel.config.
# Output: build/vm/bzImage. The verified source tarball is cached in
# ~/.cache/kestrel so a rebuild needs no network.
set -eu
VER=6.18.68
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/kestrel
SRC=$CACHE/linux-$VER
OUT=$ROOT/build/vm
mkdir -p "$CACHE" "$OUT/kernel"

for t in flex bison bc; do
    command -v $t >/dev/null || { echo "missing '$t': sudo apt install flex bison bc libelf-dev libssl-dev" >&2; exit 1; }
done

if [ ! -d "$SRC" ]; then
    cd "$CACHE"
    if [ ! -f linux-$VER.tar.xz ]; then
        curl -fLO https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$VER.tar.xz
        curl -fL https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc |
            grep " linux-$VER.tar.xz\$" > linux-$VER.sha256
    fi
    sha256sum -c linux-$VER.sha256
    tar xf linux-$VER.tar.xz
fi

K="make -C $SRC O=$OUT/kernel -j$(nproc)"
if [ ! -f "$OUT/kernel/.config" ] || [ "$ROOT/tools/vm/kernel.config" -nt "$OUT/kernel/.config" ]; then
    $K x86_64_defconfig >/dev/null
    "$SRC/scripts/kconfig/merge_config.sh" -m -O "$OUT/kernel" "$OUT/kernel/.config" \
        "$ROOT/tools/vm/kernel.config" >/dev/null
    $K olddefconfig >/dev/null
fi
$K bzImage
cp "$OUT/kernel/arch/x86/boot/bzImage" "$OUT/bzImage"
echo "kernel: $OUT/bzImage ($VER-kestrel)"
