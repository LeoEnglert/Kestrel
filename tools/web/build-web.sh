#!/bin/sh
# Kestrel in the web browser (KST-239): the site for GitHub Pages.
#
#   make vm                  # first: build/vm/root, build/vm/bzImage
#   tools/web/build-web.sh   # -> build/web/site (open it with tools/web/serve.sh)
#
# The machine is v86_64 (https://github.com/pmalacho-mit/v86_64, BSD-2-Clause),
# a 64-bit x86 PC emulated in WebAssembly; its files are fetched once, pinned
# by their SHA-256. Kestrel boots there as in the VM: our bzImage, an ext4 disk
# (IDE), Bochs graphics, PS/2 keyboard and mouse.
#
# The web disk is the VM's system without what is too big for a page or of no
# use there (the web browser, GCC, the SDK and sources, Mesa: no 3D in v86) and
# without anybody's files: no users, logs or saved permissions (a fresh
# system: "user", an administrator without password). It is served in 1 MiB
# zstd parts (GitHub Pages refuses files over 100 MB); the page fetches only
# the parts Kestrel reads.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
VM=$ROOT/build/vm
OUT=$ROOT/build/web
SITE=$OUT/site
CACHE=$OUT/v86_64
CHUNK=1048576

[ -d "$VM/root/system" ] && [ -f "$VM/bzImage" ] || { echo "build-web: run make vm first" >&2; exit 1; }

# ---- v86_64, pinned ---------------------------------------------------------
V86_COMMIT=382031f00fbb08429e47bcb0ed1a25d24a39393c
V86_PAGES=https://portlandhodl.github.io/v86_64
V86_RAW=https://raw.githubusercontent.com/pmalacho-mit/v86_64/$V86_COMMIT
fetch() { # URL FILE SHA256
    if [ ! -f "$2" ] || [ "$(sha256sum "$2" | cut -d' ' -f1)" != "$3" ]; then
        mkdir -p "$(dirname "$2")"
        curl -fsSL -o "$2.new" "$1"
        got=$(sha256sum "$2.new" | cut -d' ' -f1)
        [ "$got" = "$3" ] || { echo "build-web: $1: SHA-256 $got, expected $3" >&2; rm -f "$2.new"; exit 1; }
        mv "$2.new" "$2"
    fi
}
fetch $V86_PAGES/build/v86_all.js         "$CACHE/build/v86_all.js"         d84c4279325bc3f4084dad32f985bce60809ae7c49f780d81e63ac96f7e8947c
fetch $V86_PAGES/build/v86.wasm           "$CACHE/build/v86.wasm"           fc9e655c68eaf8aed50ccf987897bfb211ae793832b498a6d9c6a4733618ad2b
fetch $V86_PAGES/build/v86-fallback.wasm  "$CACHE/build/v86-fallback.wasm"  5438fe367c032bf45e9dac7dd23e5823f251525dc7e062c6a860d0d7707ecd13
fetch $V86_RAW/bios/seabios.bin           "$CACHE/bios/seabios.bin"         73e3f359102e3a9982c35fce98eb7cd08f18303ac7f1ba6ebfbe6cdc1c244d98
fetch $V86_RAW/bios/vgabios.bin           "$CACHE/bios/vgabios.bin"         a4bc0d80cc3ca028c73dafa8fee396b8d054ce87ebd8abfbd31b06b437607880
fetch $V86_RAW/index.html        "$CACHE/app/index.html"        3ab4b2075945e9027ca839450ec9c3a2952f19ee9c421e1e55afcb00a8bda2bd
fetch $V86_RAW/v86.css           "$CACHE/app/v86.css"           32a9128f4159477ef131400abb48f93ab812425bdfdc0b4d87b2a1c4a96fe4ff
fetch $V86_RAW/manifest.json     "$CACHE/app/manifest.json"     131833c257077f90adc158a56ff3f8cf14364679195c626e7ed59cdcbb0660b0
fetch $V86_RAW/LICENSE           "$CACHE/app/LICENSE"           3f61ba65e3215b09ef264ba8d777d73c19644309fbb705967634eb5147e500a0
fetch $V86_RAW/icons/favicon.svg "$CACHE/app/icons/favicon.svg" b99e34fcbf36a145347fb04628705744cde2c1f8c70d7116e610a0ca1d525ac9
fetch $V86_RAW/icons/icon-32.png "$CACHE/app/icons/icon-32.png" 08b1d529930217ef1c312d6886696d712eeb9e6419b9b5e9e87a47a1f0c18448
fetch $V86_RAW/icons/icon-180.png "$CACHE/app/icons/icon-180.png" 22b5b0a7f44654a10ffc3412e580a4990260f9f800b25a42c2ed61948e8d9164
fetch $V86_RAW/icons/icon-192.png "$CACHE/app/icons/icon-192.png" 9232905017f85b8d75136530f1a88a756b27d5fd4eed7ad51ae7420b5bc03bcc
fetch $V86_RAW/icons/icon-512.png "$CACHE/app/icons/icon-512.png" e1a2b5e7022388130168afbad9b10872effcd313703b694a7d1367b8d30b5ea2

# ---- the web disk -----------------------------------------------------------
STAGE=$OUT/root
rm -rf "${STAGE:?}" "${SITE:?}"
mkdir -p "$STAGE"
rsync -aH \
    --exclude=/system/programs/browser.kxe --exclude='/system/programs/WPE*' --exclude=/system/programs/jsc.kxe \
    --exclude='/system/programs/cc1*.kxe' --exclude=/system/programs/glibcheck.kxe --exclude=/system/programs/netcheck.kxe \
    --exclude=/system/sdk --exclude=/system/src --exclude=/system/lib/gpu --exclude='/system/lib/wpa_supplicant*' \
    --exclude='/users/*' --exclude='/programs/*' --exclude='/system/logs/*' --exclude='/system/config/permissions/*' \
    --exclude=/system/config/users --exclude=/system/config/autologin --exclude=/system/config/verified \
    --exclude=/system/programs/make.kxe --exclude=/system/kestrel.new \
    "$VM/root/" "$STAGE/"
mkdir -p "$STAGE/system/sdk" "$STAGE/system/src"
# nothing about the build machine on a public page: the runtime's debug
# information names the folder it was built in (its symbols stay, for crash
# reports); make (no compilers here anyway) names it too
strip --strip-debug "$STAGE/system/kestrel"
if grep -rlaF "$ROOT" "$STAGE" >&2; then
    echo "build-web: the files above name the build folder $ROOT; not publishing them" >&2
    exit 1
fi
used=$(du -sm "$STAGE" | cut -f1)
size=$(( (used * 3 / 2 + 31) / 32 * 32 ))   # room for the user's files; whole MiB parts
mkdir -p "$SITE/v86/images"
IMG=$OUT/kestrel-web.img
rm -f "$IMG"
mkfs.ext4 -q -L kestrel -d "$STAGE" "$IMG" "${size}M"
e2fsck -fn "$IMG" > /dev/null
bytes=$(stat -c %s "$IMG")
parts=$OUT/parts
rm -rf "${parts:?}"
mkdir -p "$parts"
split -b $CHUNK -a 6 -d "$IMG" "$parts/p"
i=0
for p in "$parts"/p*; do
    off=$((i * CHUNK))
    zstd -q -19 -o "$SITE/v86/images/kestrel-web-$off-$((off + CHUNK)).img.zst" "$p"
    i=$((i + 1))
done
cp "$VM/bzImage" "$SITE/v86/images/bzImage"

# ---- the site ----------------------------------------------------------------
cp -r "$CACHE/build" "$CACHE/bios" "$SITE/v86/"
cp -r "$CACHE/app/." "$SITE/v86/"
mkdir -p "$SITE/v86/profiles"
cat > "$SITE/v86/profiles/index.json" <<EOF
{ "schema": "v86-machine-catalogue/1", "image_base": "../images/", "profiles": ["kestrel.json"] }
EOF
cat > "$SITE/v86/profiles/kestrel.json" <<EOF
{
    "schema": "v86-machine/1",
    "id": "kestrel",
    "name": "Kestrel OS",
    "os": { "family": "Linux", "distro": "kestrel", "version": "web", "arch": "x86_64", "ui": "graphical" },
    "description": "Kestrel: every program a verified .kxe, a Windows 2000 look. The web version leaves out the web browser, the compilers and the sources; what you do here stays in this tab.",
    "homepage": "https://github.com/LeoEnglert/Kestrel",
    "icon": { "text": "K", "color": "#0a246a" },
    "machine": { "memory_mb": 1024, "vram_mb": 16, "acpi": true, "floppy_drives": false,
                 "net_device_type": "none", "relay_url": "", "disable_audio": true },
    "media": {
        "hda": { "url": "kestrel-web.img.zst", "size": $bytes, "async": true, "fixed_chunk_size": $CHUNK, "use_parts": true },
        "bzimage": "bzImage"
    },
    "cmdline": "root=/dev/sda rw rootfstype=ext4 init=/system/kestrel console=ttyS0 loglevel=4 panic=10"
}
EOF
cp "$ROOT/tools/web/index.html" "$SITE/index.html"
touch "$SITE/.nojekyll"
echo "build-web: $SITE ($(du -sh "$SITE" | cut -f1); disk $((bytes / 1048576)) MiB in $i parts)"
