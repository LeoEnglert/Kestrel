#!/usr/bin/env python3
"""mkparts.py DISK OUTDIR CHUNK: the web disk as zstd parts (build-web.sh).

Writes OUTDIR/kestrel-web-FROM-TO.img.zst for every CHUNK bytes. The part
with the room for the signing key (MARK, see kestrel.js) is stored
uncompressed, as raw zstd blocks, so that the page can write the key into it;
OUTDIR/kestrel-key.json names it."""
import concurrent.futures, json, os, struct, subprocess, sys

MARK = b"KESTREL-WEB-SIGN-KEY"


def raw_frame(d):
    out = [b"\x28\xb5\x2f\xfd\xa0", struct.pack("<I", len(d))]  # one segment, 4-byte size
    step = 1 << 17
    for i in range(0, len(d), step):
        b = d[i:i + step]
        out += [struct.pack("<I", (i + step >= len(d)) | len(b) << 3)[:3], b]
    return b"".join(out)


def main():
    disk, out, chunk = sys.argv[1], sys.argv[2], int(sys.argv[3])
    size = os.path.getsize(disk)
    level = os.environ.get("KESTREL_WEB_ZSTD", "19")

    def part(off):
        with open(disk, "rb") as f:
            f.seek(off)
            d = f.read(chunk)
        name = "kestrel-web-%d-%d.img.zst" % (off, off + chunk)
        key = MARK in d
        z = raw_frame(d) if key else subprocess.run(["zstd", "-q", "-" + level, "-c"], input=d, stdout=subprocess.PIPE, check=True).stdout
        with open(os.path.join(out, name), "wb") as f:
            f.write(z)
        return name if key else None

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        keys = [k for k in pool.map(part, range(0, size, chunk)) if k]
    if len(keys) != 1:
        sys.exit("mkparts: the room for the signing key is in %d parts, not one" % len(keys))
    with open(os.path.join(out, "kestrel-key.json"), "w") as f:
        json.dump({"part": keys[0]}, f)
    print("mkparts: %d parts" % (size // chunk))


main()
