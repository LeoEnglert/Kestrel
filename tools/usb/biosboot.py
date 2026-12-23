#!/usr/bin/env python3
"""Make a GPT disk image start in legacy (BIOS) mode with GRUB, as
grub-bios-setup does, but on an image file and without root (KST-176).

    biosboot.py IMAGE BOOT.IMG CORE.IMG FIRST_SECTOR

BOOT.IMG (GRUB's first stage, 512 bytes) goes into the first sector, without
touching its partition table; CORE.IMG (grub-mkimage -O i386-pc) is written
from FIRST_SECTOR on (the BIOS boot partition, type EF02) and the first
stage is told where it is."""
import struct
import sys

KERNEL_SECTOR = 0x5C   # boot.img: LBA of core.img's first sector (8 bytes)
BOOT_DRIVE = 0x64      # boot.img: 0xff = the drive the BIOS started from
DRIVE_CHECK = 0x66     # boot.img: a jump that only lets floppies through: made two NOPs
BLOCKLIST = 512 - 12   # core.img sector 0 (diskboot): start (8), length (2), segment (2)


def main(image, boot_img, core_img, first):
    first = int(first)
    boot = bytearray(open(boot_img, 'rb').read())
    core = bytearray(open(core_img, 'rb').read())
    assert len(boot) == 512, 'boot.img must be one sector'
    nsec = (len(core) + 511) // 512
    core += b'\0' * (nsec * 512 - len(core))
    with open(image, 'r+b') as f:
        # the partition 3 must hold it: sectors first..2047 (GPT entries end at 33)
        assert first >= 34 and first + nsec <= 2048, f'core.img ({nsec} sectors) does not fit'
        start, length, seg = struct.unpack_from('<QHH', core, BLOCKLIST)
        struct.pack_into('<QHH', core, BLOCKLIST, first + 1, nsec - 1, seg or 0x820)
        f.seek(first * 512)
        f.write(core)
        f.seek(0)
        mbr = bytearray(f.read(512))
        mbr[:440] = boot[:440]  # code only: keep the disk signature and the (protective) partition table
        struct.pack_into('<Q', mbr, KERNEL_SECTOR, first)
        mbr[BOOT_DRIVE] = 0xFF
        mbr[DRIVE_CHECK:DRIVE_CHECK + 2] = b'\x90\x90'
        f.seek(0)
        f.write(mbr)
    print(f'   legacy start: GRUB in sectors {first}..{first + nsec - 1}')


if __name__ == '__main__':
    main(*sys.argv[1:])
