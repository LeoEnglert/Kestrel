#!/bin/sh
# Build the Kestrel disk: an ext4 image holding only Kestrel's own files.
#   /system/kestrel             the runtime (static, started by the kernel as PID 1)
#   /system/programs            programs that come with Kestrel (.kxe)
#   /system/config/localtime    time zone
#   /users/user                 the user's files
# (layout: docs/adr/0014-file-system-layout.md)
# No root rights needed (mkfs.ext4 -d). The user's data on the disk survives
# rebuilds: the image is only created when missing, then the system files are
# refreshed in place with debugfs.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${KESTREL_IMAGE_DIR:-$ROOT/build/vm}   # tools/usb/build-usb.sh builds elsewhere
IMG=$OUT/kestrel.img
STAGE=$OUT/root
BIN=$1
rm -rf "$STAGE"
mkdir -p "$STAGE/system/programs" "$STAGE/system/config/permissions" "$STAGE/system/logs" \
         "$STAGE/programs" "$STAGE/users/user/appdata" \
         "$STAGE/proc" "$STAGE/sys" "$STAGE/dev" "$STAGE/tmp" "$STAGE/run"
cp "$BIN" "$STAGE/system/kestrel"
cp -P --preserve=links "$ROOT"/build/programs/*.kxe "$STAGE/system/programs/" # one program under several names stays one file
[ -d "$ROOT/build/programs/config" ] && cp "$ROOT"/build/programs/config/* "$STAGE/system/config/"
[ -d "$ROOT/build/programs/sdk" ] && cp -r "$ROOT/build/programs/sdk" "$STAGE/system/sdk"
[ -d "$ROOT/build/programs/data" ] && cp -r "$ROOT/build/programs/data" "$STAGE/system/data" # shared program data (ICU)
[ -d "$ROOT/build/programs/lang" ] && cp -r "$ROOT/build/programs/lang" "$STAGE/system/lang" # translations (KST-56)
# Wi-Fi (KST-184): wpa_supplicant, a system part like the kernel (ports/wifi);
# the test image adds hostapd as a pretend access point (KESTREL_WIFITEST)
if [ -x "$ROOT/build/wifi/wpa_supplicant" ]; then
    mkdir -p "$STAGE/system/lib"
    cp "$ROOT/build/wifi/wpa_supplicant" "$STAGE/system/lib/"
fi
# the graphics card (KST-229, E24): kgpu, the GPU helper the runtime starts
# for each program drawing with OpenGL ES, with Mesa (ports/gpu) and every
# library it loads, glibc's loader included (the disk has no Linux userland)
if [ -x "$ROOT/build/gpu/bin/kgpu" ]; then
    G=$STAGE/system/lib/gpu
    mkdir -p "$G/bin" "$G/prefix/lib"
    cp "$ROOT/build/gpu/bin/kgpu" "$G/bin/"
    LD_LIBRARY_PATH="$ROOT/build/gpu/prefix/lib" ldd "$ROOT/build/gpu/bin/kgpu" "$ROOT"/build/gpu/prefix/lib/libgallium-*.so |
        awk '/=> \//{print $3} /^\t\/.*ld-linux/{print $1}' | sort -u | while read -r f; do
        cp -L "$f" "$G/prefix/lib/"
    done
    strip --strip-unneeded "$G/bin/kgpu" "$G"/prefix/lib/*.so* 2>/dev/null || true
fi
if [ -n "${KESTREL_WIFITEST:-}" ]; then
    mkdir -p "$STAGE/system/lib/wifi-test"
    cp "$ROOT/build/wifi/hostapd" "$STAGE/system/lib/wifi-test/"
    printf 'interface=wlan1\ndriver=nl80211\nctrl_interface=/run/hostapd\nssid=Kestrel Test\nhw_mode=g\nchannel=6\nwpa=2\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\nwpa_passphrase=geheim123\n' \
        > "$STAGE/system/lib/wifi-test/hostapd.conf"
fi
# shared files of ports (the browser's style sheets, pictures, languages)
[ -d "$ROOT/build/programs/share" ] && cp -r "$ROOT/build/programs/share" "$STAGE/system/share" && rm -f "$STAGE"/system/share/*/.done
# the complete source of this Kestrel (KST-170): what it is built from, to
# read, change and rebuild inside Kestrel (screenshots of reviews left out)
mkdir -p "$STAGE/system/src"
(cd "$ROOT" && git ls-files -z --cached --others --exclude-standard | grep -zv '^docs/reviews/img/' |
    xargs -0 sh -c 'for f; do [ -f "$f" ] && printf "%s\0" "$f"; done' sh |
    tar --null -T - -cf -) | tar -xf - -C "$STAGE/system/src"
# make inside Kestrel reads GNUmakefile before the build machine's Makefile:
# it builds every program and the runtime with cc (KST-172, KST-173)
cp "$ROOT/tools/selfhost/Makefile" "$STAGE/system/src/GNUmakefile"
cp -L /etc/localtime "$STAGE/system/config/localtime" 2>/dev/null || true
# time zones for Settings (KST-166) and the name of this one
if [ -d /usr/share/zoneinfo ]; then
    mkdir -p "$STAGE/system/config/zoneinfo"
    for z in Africa America Antarctica Asia Atlantic Australia Europe Indian Pacific Etc UTC; do
        [ -e "/usr/share/zoneinfo/$z" ] && cp -rL "/usr/share/zoneinfo/$z" "$STAGE/system/config/zoneinfo/"
    done
fi
tzname=$(readlink -f /etc/localtime 2>/dev/null | sed -n 's|.*/zoneinfo/||p')
echo "${tzname:-UTC}" > "$STAGE/system/config/timezone"
cat > "$STAGE/users/user/Welcome.txt" <<'EOF'
Welcome to Kestrel.

This disk belongs to Kestrel alone: the files of the computer it runs on
are not visible here.

  /system     the operating system (programs cannot change it)
  /programs   programs you install
  /users/user your files (this folder)
EOF

# An existing disk keeps the user's state: /users (old disks: /user), the
# saved permissions and the logs are copied out and put on the new disk; the
# system part is always new. (Rebuilding beats patching the disk in place.)
KEEP=$OUT/keep
rm -rf "$KEEP"
if [ -f "$IMG" ] && [ "${FRESH:-0}" != 1 ]; then
    if pgrep -f "file=$IMG" >/dev/null; then
        echo "Kestrel is running in a VM: shut it down first (Start > Shut Down)" >&2
        exit 1
    fi
    # replay the journal / repair before reading the disk
    e2fsck -fp "$IMG" >/dev/null || { rc=$?; [ $rc -le 1 ] || { echo "disk check failed ($rc): run e2fsck -f $IMG" >&2; exit 1; }; }
    mkdir -p "$KEEP/system/config"
    for d in /users /user /system/config/permissions /system/logs /log; do
        debugfs -R "stat $d" "$IMG" >/dev/null 2>&1 || continue
        dest=$KEEP$(dirname "$d")
        mkdir -p "$dest"
        debugfs -R "rdump $d $dest" "$IMG" >/dev/null 2>&1
    done
    [ -d "$KEEP/user" ] && [ ! -d "$KEEP/users/user" ] && mkdir -p "$KEEP/users" && mv "$KEEP/user" "$KEEP/users/user"
    [ -d "$KEEP/log" ] && [ ! -d "$KEEP/system/logs" ] && mkdir -p "$KEEP/system" && mv "$KEEP/log" "$KEEP/system/logs"
    rm -rf "$KEEP/users/user/.kestrel" "$KEEP/user" "$KEEP/log"
    cp -a "$KEEP/." "$STAGE/"
    rm -rf "$KEEP"
    state="system updated, user files kept"
else
    state="new"
fi
rm -f "$IMG"
mkfs.ext4 -q -L kestrel -d "$STAGE" "$IMG" 2G # the system is about 650 MB (WebKit 218 MB, GCC 190 MB)
echo "disk: $IMG ($state)"
