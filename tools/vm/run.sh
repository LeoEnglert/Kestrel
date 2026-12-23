#!/bin/sh
# Boot Kestrel in QEMU/KVM. The window is the Kestrel machine's screen;
# the kernel and Kestrel log go to build/vm/serial.log.
# Keyboard: QEMU passes physical keys, Kestrel applies the German layout.
# Opens fullscreen (KESTREL_FULLSCREEN=off for a window); Ctrl+Alt+F toggles it.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$ROOT/build/vm
IMG=${KESTREL_IMAGE:-$OUT/kestrel.img} # KESTREL_IMAGE: another disk (a Kestrel built inside Kestrel: make image)
RES=${KESTREL_RES:-1280x720}
W=${RES%x*}; H=${RES#*x}
command -v qemu-system-x86_64 >/dev/null || { echo "missing QEMU: sudo apt install qemu-system-x86" >&2; exit 1; }
ACCEL="-accel kvm -cpu host"
[ -w /dev/kvm ] || { echo "note: /dev/kvm not usable, running without KVM (slow)" >&2; ACCEL="-accel tcg -cpu max"; }
# the graphics card (KST-229): virtio-gpu with virgl, the guest's OpenGL
# drawn by the host's GPU; KESTREL_GPU=off: the plain VGA card (no 3D)
if [ "${KESTREL_GPU:-on}" = on ]; then
    GPU_DEV="-device virtio-vga-gl,edid=on,xres=$W,yres=$H" GPU_GL=",gl=on"
else
    GPU_DEV="-device VGA,edid=on,xres=$W,yres=$H" GPU_GL=""
fi
exec qemu-system-x86_64 $ACCEL -machine q35,i8042=off -m 2G -smp 4 -name Kestrel \
    -kernel "$OUT/bzImage" \
    -append "root=/dev/vda rw rootfstype=ext4 init=/system/kestrel console=ttyS0 quiet loglevel=4 panic=10" \
    -drive file="$IMG",format=raw,if=virtio \
    $GPU_DEV \
    -nic user,model=virtio-net-pci \
    -device qemu-xhci -device usb-tablet -device usb-kbd \
    -serial file:"$OUT/serial.log" \
    -display gtk,zoom-to-fit=on,show-menubar=off$GPU_GL $( [ "${KESTREL_FULLSCREEN:-on}" = on ] && echo -full-screen ) \
    -no-reboot ${KESTREL_QEMU_ARGS:-}
