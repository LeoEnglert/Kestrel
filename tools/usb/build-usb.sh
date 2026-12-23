#!/bin/sh
# Live USB (KST-176): one disk image that boots Kestrel from a USB stick on a
# real computer, with nothing installed on the computer.
#
#   tools/usb/build-usb.sh            -> build/usb/kestrel-usb.img
#   sudo tools/usb/write.sh           -> writes it onto the stick
#
# How it boots (UEFI; Secure Boot may stay on):
#   partition 1  EFI: the distributor's signed "shim" and GRUB (the firmware
#                trusts them) and a grub.cfg that starts the distributor's
#                signed kernel from partition 2
#   partition 2  Kestrel's disk (the same tree as the VM's) with
#                /boot/vmlinuz (that kernel) and /boot/initrd.img (the start
#                RAM disk: tools/usb/init.c and the drivers the kernel keeps
#                outside itself)
# The start RAM disk's program loads the drivers, finds the Kestrel
# partition and starts /system/kestrel on it. Files you save go to the
# stick (/users), as on the VM disk.
#
# The kernel is the one of the computer the stick is built on (the firmware
# trusts its signature); the drivers come from its module folder.
#   KESTREL_KERNEL        kernel image (default /boot/vmlinuz-<running version>)
#   KESTREL_MODULES_DIR   /lib/modules/<version> (default the running one's)
#   KESTREL_USB_SIZE      size of the Kestrel partition (default 2G: WebKit is 287 MB)
#   KESTREL_USB_MODULES   drivers to load (default: USB stick, sound, wireless)
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
OUT=${KESTREL_USB_OUT:-build/usb}
VER=$(uname -r)
KERNEL=${KESTREL_KERNEL:-/boot/vmlinuz-$VER}
MODDIR=${KESTREL_MODULES_DIR:-/lib/modules/$VER}
FW=/lib/firmware
[ -d /usr/lib/firmware/amdgpu ] && FW=/usr/lib/firmware
ROOT_SIZE=${KESTREL_USB_SIZE:-2G}
# hid-multitouch before the touchpad's bus driver (i2c-hid-acpi), so it is not taken for a plain mouse;
# usbhid: USB mice and keyboards
# iwlmvm, iwldvm: the halves of Intel Wi-Fi that iwlwifi would ask modprobe for;
# ccm, cmac, aesni_intel: the WPA2 encryption (CCMP) and protected management
# frames, which mac80211 would also ask modprobe for (the stick has none)
# rndis_host, cdc_ether, cdc_ncm, ipheth: phones shared over USB (Android, iPhone); r8152,
# ax88179_178a: USB network adapters
MODULES=${KESTREL_USB_MODULES:-hid hid-multitouch hid-generic usbhid i2c-hid-acpi usb-storage uas snd-hda-intel iwlwifi iwlmvm iwldvm ccm cmac aesni_intel rndis_host cdc_ether cdc_ncm ipheth r8152 ax88179_178a}
# the Wi-Fi test image (KESTREL_WIFITEST=1, never for a stick): two simulated
# radios, one of them a WPA2 access point (tools/vm/build-image.sh)
[ -n "${KESTREL_WIFITEST:-}" ] && MODULES="$MODULES mac80211_hwsim"
IDIR=$OUT/initrd
ESP=$OUT/esp.img
DISK=$OUT/disk/kestrel.img
IMAGE=$OUT/kestrel-usb.img

fail() { echo "usb: $*" >&2; exit 1; }
for t in zstd cpio mkfs.vfat sgdisk debugfs resize2fs gcc python3; do
    command -v $t >/dev/null || fail "missing '$t'"
done
[ -r "$KERNEL" ] || fail "cannot read the kernel $KERNEL (it is root's file: build with sudo, or set KESTREL_KERNEL)"
[ -d "$MODDIR/kernel" ] || fail "no drivers in $MODDIR"
rm -rf "$OUT"
mkdir -p "$OUT/disk" "$OUT/work"

echo "== Kestrel and its programs"
make -s build/vm/kestrel programs
sh ports/wifi/build.sh build/wifi
KESTREL_IMAGE_DIR=$PWD/$OUT/disk FRESH=1 tools/vm/build-image.sh build/vm/kestrel >/dev/null

echo "== start RAM disk"
mkdir -p "$IDIR/m" "$IDIR/lib/firmware/amdgpu" "$IDIR/dev" "$IDIR/proc" "$IDIR/sys" "$IDIR/root"
gcc -static -Os ${KESTREL_USB_DEBUG:+-DKESTREL_LIVE_DEBUG} -Wall -Wextra -Werror -o "$IDIR/init" tools/usb/init.c
: > "$IDIR/modules.list"
for m in $MODULES; do
    # each driver after the ones it needs, as resolved for this kernel
    modprobe --show-depends --dry-run "$m" 2>/dev/null | while read -r line; do
        case "$line" in
        insmod\ *)
            ko=${line#insmod } ;;
        "install /sbin/modprobe --ignore-install "*)
            # "a command that loads the driver itself first": find that driver's file
            set -- $line
            ko=$(find "$MODDIR/kernel" -name "$4.ko.zst" -o -name "$4.ko" | head -1) ;;
        *) continue ;;
        esac
        [ -n "$ko" ] || fail "cannot find the file of driver $m ($line)"
        n=$(basename "$ko" | sed 's/\.ko\(\.zst\)\?$//')
        [ -f "$IDIR/m/$n.ko" ] && continue
        zstd -dqc "$ko" > "$IDIR/m/$n.ko"
        echo "$n" >> "$IDIR/modules.list"
    done
done
[ -s "$IDIR/modules.list" ] || fail "no drivers found in $MODDIR"
# Every driver for input (touchpads, keyboards, mice: PS/2, I2C, SMBus, USB),
# the buses they sit on (Intel LPSS, I2C, pin controllers) and USB disks and
# network adapters. The start program loads those that match the computer's
# hardware (modules.alias, as udev does): one stick for every laptop.
HW_SETS="drivers/input drivers/hid drivers/i2c drivers/pinctrl drivers/mfd drivers/dma drivers/net/usb drivers/net/wireless drivers/usb/storage drivers/usb/host drivers/gpio"
python3 tools/usb/hwdrivers.py "$MODDIR" "$IDIR" $HW_SETS
cp -a "$FW"/amdgpu/* "$IDIR/lib/firmware/amdgpu/"
for f in "$FW"/regulatory.db*; do
    [ -e "$f" ] && cp -L "$f" "$IDIR/lib/firmware/"
done
# the firmware every Wi-Fi driver on the stick asks for (Intel, Qualcomm
# Atheros, Realtek, MediaTek, Broadcom ...; its "firmware:" list, patterns
# included): a Wi-Fi chip without its firmware is no adapter at all
find "$IDIR/m" -path '*/net/wireless/*' -name '*.ko' -exec modinfo -F firmware {} + 2>/dev/null | sort -u |
while read -r want; do
    for f in "$FW"/$want "$FW"/$want.zst "$FW"/$want.xz; do
        [ -e "$f" ] || continue
        rel=${f#"$FW"/}
        mkdir -p "$IDIR/lib/firmware/$(dirname "$rel")"
        cp -L "$f" "$IDIR/lib/firmware/$rel"
    done
done
echo "   Wi-Fi firmware: $(du -sm "$IDIR/lib/firmware" | cut -f1) MB with the graphics firmware"
(cd "$IDIR" && find . | cpio -o -H newc --quiet | gzip -6) > "$OUT/initrd.img"
echo "   $(wc -l < "$IDIR/modules.list") drivers, $(( $(stat -c %s "$OUT/initrd.img") / 1048576 )) MB"

echo "== the Kestrel partition ($ROOT_SIZE) with the kernel"
truncate -s "$ROOT_SIZE" "$DISK"
resize2fs "$DISK" "$ROOT_SIZE" >/dev/null 2>&1
cat > "$OUT/work/debugfs.cmd" <<EOF
mkdir /boot
cd /boot
write $KERNEL vmlinuz
write $PWD/$OUT/initrd.img initrd.img
EOF
debugfs -w -f "$OUT/work/debugfs.cmd" "$DISK" >/dev/null 2>&1
UUID=$(debugfs -R stats "$DISK" 2>/dev/null | grep 'Filesystem UUID' | cut -d: -f2 | tr -d ' ')
[ -n "$UUID" ] || fail "cannot read the Kestrel partition's id"
debugfs -R "ls -l /boot" "$DISK" 2>/dev/null | grep -E "vmlinuz|initrd" | tr -s ' ' | sed 's,^,   ,'

echo "== EFI partition: the signed start loader"
SHIM=${KESTREL_SHIM:-/usr/lib/shim/shimx64.efi.signed}
GRUB=${KESTREL_GRUB:-/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed}
[ -r "$SHIM" ] && [ -r "$GRUB" ] || fail "missing the signed boot loader (packages shim-signed, grub-efi-amd64-signed)"
{
    echo "# Kestrel live stick (tools/usb/build-usb.sh)"
    echo "set timeout=3"
    echo "set default=0"
    echo "menuentry 'Kestrel' {"
    echo "	search --no-floppy --fs-uuid --set=root $UUID"
    echo "	linux /boot/vmlinuz console=tty0 console=ttyS0 quiet loglevel=4 panic=10"
    echo "	initrd /boot/initrd.img"
    echo "}"
} > "$OUT/work/grub.cfg"
rm -f "$ESP"
mkfs.vfat -C "$ESP" -F 16 -n KESTREL_ESP 32768 >/dev/null 2>&1 || fail "cannot make the EFI partition"
cp "$SHIM" "$OUT/work/BOOTX64.EFI"
cp "$GRUB" "$OUT/work/GRUBX64.EFI"
python3 tools/usb/fatput.py "$ESP" \
    "EFI/BOOT/BOOTX64.EFI=$OUT/work/BOOTX64.EFI" "EFI/BOOT/GRUBX64.EFI=$OUT/work/GRUBX64.EFI" \
    "EFI/BOOT/grub.cfg=$OUT/work/grub.cfg"

echo "== the stick image"
ROOT_SECTORS=$(( ($(stat -c %s "$DISK") + 511) / 512 ))
TOTAL=$(( (2048 + 32 * 2048 + ROOT_SECTORS) * 512 ))
# whole MB: the second copy of the partition table (33 sectors) must fit after the Kestrel partition
TOTAL=$(( (TOTAL + 33 * 512 + 1048575) / 1048576 * 1048576 ))
rm -f "$IMAGE"
truncate -s $TOTAL "$IMAGE"
dd if="$ESP" of="$IMAGE" bs=512 seek=2048 conv=notrunc status=none
dd if="$DISK" of="$IMAGE" bs=512 seek=$(( 2048 + 32 * 2048 )) conv=notrunc status=none
sgdisk --zap-all "$IMAGE" >/dev/null
sgdisk -n 1:2048:+32M -t 1:EF00 -c 1:KESTREL_ESP -A 1:set:2 \
       -n 2:$(( 2048 + 32 * 2048 )):+$ROOT_SECTORS -t 2:8300 -c 2:kestrel-root \
       -n 3:34:2047 -t 3:EF02 -c 3:bios-boot "$IMAGE" >/dev/null
sgdisk -p "$IMAGE" | sed 's/^/   /'

# ---- the legacy (BIOS) start, for computers set to "Legacy" boot -------------------------
# GRUB for BIOS (Ubuntu's grub-pc-bin, fetched, not installed) in the small partition 3,
# its first stage in the disk's first sector. It starts the same kernel from partition 2.
echo "== legacy (BIOS) start"
PC=$OUT/grub-pc/usr/lib/grub/i386-pc
if [ ! -f "$PC/boot.img" ]; then
    mkdir -p "$OUT/grub-pc"
    (cd "$OUT/grub-pc" && apt-get download grub-pc-bin >/dev/null 2>&1 && dpkg-deb -x grub-pc-bin_*.deb .) || true
fi
if [ -f "$PC/boot.img" ] && command -v grub-mkimage >/dev/null; then
    {
        echo "search --no-floppy --fs-uuid --set=root $UUID"
        echo "set gfxpayload=1920x1080x32,1600x900x32,1366x768x32,1280x800x32,1280x720x32,1024x768x32,auto"
        echo "linux /boot/vmlinuz console=tty0 quiet loglevel=4 panic=10"
        echo "initrd /boot/initrd.img"
        echo "boot"
    } > "$OUT/work/bios.cfg"
    grub-mkimage -O i386-pc -d "$PC" -o "$OUT/work/core.img" -p /boot/grub -c "$OUT/work/bios.cfg" \
        biosdisk part_gpt ext2 search search_fs_uuid linux vbe video boot echo
    python3 tools/usb/biosboot.py "$IMAGE" "$PC/boot.img" "$OUT/work/core.img" 34
    echo "   the stick starts in UEFI and in Legacy (BIOS) mode"
else
    echo "   (GRUB for BIOS not available: the stick starts in UEFI mode only)"
fi
echo "usb: $IMAGE ($((TOTAL / 1048576)) MB) built; write it onto the stick with: sudo tools/usb/write.sh"
