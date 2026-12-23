#!/usr/bin/env python3
"""Put files (and the folders they are in) into a mkfs.fat made FAT16 image.

No root is needed for this; tools/usb/build-usb.sh uses it for the start
files of the stick's EFI partition.

    fatput.py IMAGE PATH_IN_IMAGE=FILE ...     e.g. EFI/BOOT/BOOTX64.EFI=shim.efi
"""
import os
import struct
import sys


def entry(block, slot, name, attr, first, size):
    """one 32-byte entry (short names only: up to 8 letters, a dot, 3)"""
    base, _, ext = (name.partition(".") + ("",))[:3] if "." in name else (name, "", "")
    assert len(base) <= 8 and len(ext) <= 3 and "." not in base, name
    block[slot * 32:(slot + 1) * 32] = struct.pack("<11sBBBHHHHHHHI", (base.ljust(8) + ext.ljust(3)).encode(),
                                                 attr, 0, 0, 0, 0, 0, 0, 0, 0, first, size)


def free_slot(block):
    slot = 0
    while block[slot * 32] not in (0, 0xE5):
        slot += 1
        assert slot * 32 + 32 <= len(block), "folder full"
    return slot


def put(img, files):
    with open(img, "rb+") as f:
        b = f.read(512)
        bps, = struct.unpack_from("<H", b, 11)         # bytes per sector
        spc = b[13]                                    # sectors per cluster
        res, = struct.unpack_from("<H", b, 14)        # reserved sectors
        nf = b[16]                                     # copies of the allocation table
        root_ents, = struct.unpack_from("<H", b, 17)
        fatsz, = struct.unpack_from("<H", b, 22)       # sectors per copy
        fat0 = res * bps
        root = fat0 + nf * fatsz * bps                 # the top level: a fixed area
        data = root + root_ents * 32
        cl_bytes = spc * bps
        nclus = (os.path.getsize(img) - data) // cl_bytes
        assert nclus < 65524, "FAT16 only"
        f.seek(fat0)
        fat = bytearray(f.read(fatsz * bps))
        assert fat[0:4] == b"\xf8\xff\xff\xff", "not a hard-disk FAT"
        free = [c for c in range(2, nclus + 2) if fat[2 * c:2 * c + 2] == b"\x00\x00"]

        def chain(need):
            """take `need` free clusters; their number in the table is the first"""
            if not need:
                return 0
            got, free[:need] = free[:need], []
            for i, c in enumerate(got):
                fat[2 * c:2 * c + 2] = struct.pack("<H", got[i + 1] if i + 1 < need else 0xFFF8)
            return got[0]

        def write_clusters(first, raw):
            c, left = first, raw
            while 2 <= c < 0xFFF8:
                f.seek(data + (c - 2) * cl_bytes)
                f.write(left[:cl_bytes].ljust(cl_bytes, b"\x00"))
                left = left[cl_bytes:]
                c, = struct.unpack_from("<H", fat, 2 * c)
            assert not left, "the chain is too short"

        f.seek(root)
        top = bytearray(f.read(root_ents * 32))
        dirs = {(): (0, top)}                          # folder -> (first cluster, its entries)

        def folder(path):
            if path in dirs:
                return dirs[path]
            parent, name = path[:-1], path[-1]
            pfirst, pblock = folder(parent)
            c = chain(1)
            block = bytearray(cl_bytes)
            block[0:32] = struct.pack("<11sBBBHHHHHHHI", name.encode().ljust(11), 0x10, 0, 0, 0, 0, 0, 0, 0, 0, c, 0)
            block[32:64] = struct.pack("<11sBBBHHHHHHHI", b" " * 11, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, pfirst, 0)
            entry(pblock, free_slot(pblock), name, 0x10, c, 0)
            dirs[path] = (c, block)
            return dirs[path]

        for spec in files:
            target, local = spec.split("=", 1)
            parts = tuple(p for p in target.split("/") if p)
            _, block = folder(parts[:-1])
            raw = open(local, "rb").read()
            c = chain(max(1, (len(raw) + cl_bytes - 1) // cl_bytes))
            write_clusters(c, raw)
            entry(block, free_slot(block), parts[-1], 0x20, c, len(raw))

        f.seek(root)
        f.write(top)
        for path, (c, block) in dirs.items():
            if path:
                write_clusters(c, bytes(block))
        for k in range(nf):
            f.seek(fat0 + k * fatsz * bps)
            f.write(fat)
    print("fatput:", ", ".join(s.split("=", 1)[0] for s in files))


if __name__ == "__main__":
    put(sys.argv[1], sys.argv[2:])
