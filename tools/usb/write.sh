#!/bin/sh
# Live USB (KST-176): build the stick image (tools/usb/build-usb.sh) and
# write it onto a USB stick. Everything on that stick is replaced.
#
#   sudo tools/usb/write.sh                 the one USB stick that is plugged in
#   sudo tools/usb/write.sh /dev/sdX        this one
#   sudo tools/usb/write.sh --build-only    build the image, write nothing
#
# Only a USB stick is accepted: never a hard disk of the computer.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
[ "$(id -u)" = 0 ] || { echo "usb: run with sudo (the stick belongs to root): sudo tools/usb/write.sh" >&2; exit 1; }
USER_NAME=${SUDO_USER:-$(logname 2>/dev/null || echo root)}
IMAGE=build/usb/kestrel-usb.img

# the kernel image belongs to root: give the user's build a readable copy
TMP=$(mktemp -d build/usb-kernel.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
VER=$(uname -r)
cp "/boot/vmlinuz-$VER" "$TMP/vmlinuz"
chown "$USER_NAME" "$TMP" "$TMP/vmlinuz"

echo "== building the stick image (as $USER_NAME)"
sudo -u "$USER_NAME" env KESTREL_KERNEL="$ROOT/$TMP/vmlinuz" tools/usb/build-usb.sh
chown -R "$USER_NAME" build/usb 2>/dev/null || true
[ -s "$IMAGE" ] || { echo "usb: no image was built" >&2; exit 1; }

if [ "${1:-}" = "--build-only" ]; then
    chown -R "$USER_NAME" build/usb 2>/dev/null || true
    echo "usb: built $IMAGE; nothing was written"
    exit 0
fi

# ---- which stick ----------------------------------------------------------------------------------
if [ -n "${1:-}" ]; then
    DISK=$(readlink -f "$1")
else
    DISKS=""
    for d in /dev/disk/by-id/usb-*-0:0 /dev/disk/by-id/usb-*-scsi-0:0:0:0; do # whole USB disks
        [ -e "$d" ] || continue
        t=$(readlink -f "$d")
        case " $DISKS " in *" $t "*) continue ;; esac
        DISKS="$DISKS $t"
    done
    n=0
    for d in $DISKS; do n=$((n + 1)); done
    if [ "$n" != 1 ]; then
        echo "usb: $n USB stick(s) found; name the one to write (sudo tools/usb/write.sh /dev/sdX):" >&2
        for d in $DISKS; do echo "   $d  $(lsblk -dn -o MODEL,SIZE "$d" | tr -s ' ')" >&2; done
        exit 1
    fi
    set -- $DISKS
    DISK=$1
fi
# it must be a USB stick: the system names its USB disks in /dev/disk/by-id/usb-*
USB_LINKED=no
for l in /dev/disk/by-id/usb-*; do
    [ -e "$l" ] && [ "$(readlink -f "$l")" = "$DISK" ] && USB_LINKED=yes
done
TRAN=$(lsblk -dn -o TRAN "$DISK" 2>/dev/null | tr -d ' ')
if [ "$USB_LINKED" != yes ] || { [ -n "$TRAN" ] && [ "$TRAN" != usb ]; }; then
    echo "usb: $DISK is not a USB stick, so it is left alone" >&2
    exit 1
fi
case "$DISK" in
/dev/sd[a-z]) ;;
*) echo "usb: $DISK is not a whole disk" >&2; exit 1 ;;
esac

# ---- the desktop may have the stick's partitions open: close them -------------------------------
OPEN=""
for part in $(lsblk -nro NAME "$DISK" | grep -v "^$(basename "$DISK")\$"); do
    M=$(findmnt -nvo TARGET -S "/dev/$part" | head -1)
    [ -n "$M" ] && OPEN="${OPEN:+$OPEN
}$M"
done
if [ -n "$OPEN" ]; then
    echo "The desktop has parts of the stick open; closing them"
    printf '%s\n' "$OPEN" | sed 's/^/   /'
    printf '%s\n' "$OPEN" > "$TMP/open"
    while read -r m; do
        [ -n "$m" ] || continue
        umount "$m" || { echo "usb: cannot close $m; close it in the file manager and run again" >&2; exit 1; }
    done < "$TMP/open"
    sleep 1
fi

echo
echo "The stick:   $DISK  ($(lsblk -dn -o MODEL,SIZE "$DISK" | tr -s ' '))"
echo "On it now:"
lsblk -o NAME,SIZE,FSTYPE,LABEL "$DISK" | sed 's/^/   /'
echo
echo "EVERYTHING ON THIS STICK IS REPLACED by the Kestrel live stick."
printf 'Type ERASE to go on, anything else stops: '
read -r ANSWER
[ "$ANSWER" = "ERASE" ] || { echo "usb: nothing was written"; exit 1; }

echo "== writing $(($(stat -c %s "$IMAGE") / 1048576)) MB (this takes a minute or two)"
dd if="$IMAGE" of="$DISK" bs=4M status=progress conv=fsync
sync
blockdev --rereadpt "$DISK" 2>/dev/null || true
partprobe "$DISK" 2>/dev/null || true
echo
sgdisk -p "$DISK" | sed 's/^/   /'
echo "usb: done. Start the computer from the stick with its one-time boot menu"
echo "     (at power on: F12, F9, F11 or Esc, by maker), choose the stick under"
echo "     'UEFI'; Secure Boot can stay on. Nothing was installed on the computer."
