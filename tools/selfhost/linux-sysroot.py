#!/usr/bin/env python3
"""The Linux C library for building Kestrel's runtime inside Kestrel (KST-173).

    python3 tools/selfhost/linux-sysroot.py   -> build/selfhost/linux

The runtime is a Linux program (static, glibc), unlike Kestrel's programs.
Inside Kestrel, cc --linux builds it with GCC 15 against these files, taken
from Debian's amd64 packages through the build service's trust chain (the
release's signed InRelease pins Packages.xz, which pins every .deb):
  libc6-dev       glibc's headers, crt1.o/crti.o/crtn.o and static libraries
  linux-libc-dev  the kernel's headers (DRM, input, framebuffer, ...)
  libgcc-15-dev   crtbeginT.o, crtend.o, libgcc.a, libgcc_eh.a (Debian forky:
                  the same GCC as inside Kestrel)
Only what a static link needs is kept: include/, the startup objects and the
.a files."""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "debian"))
import deb  # noqa: E402

PKGS = [("libc6-dev", None), ("linux-libc-dev", None), ("libgcc-15-dev", "forky")]
OUT = os.path.join(deb.ROOT, "build", "selfhost", "linux")


def packages(suite):
    old = deb.SUITE
    deb.SUITE = suite
    try:
        return deb.parse_index(deb.verified_index("main/binary-amd64/Packages.xz", f"Packages-amd64-{suite}.xz"))
    finally:
        deb.SUITE = old


def fetch(pkg, suite, dest):
    st = packages(suite or deb.SUITE).get(pkg)
    if not st:
        deb.die(f"no package '{pkg}' (amd64) in Debian {suite or deb.SUITE}")
    dl = os.path.join(deb.WORK, "dl", "binary")
    os.makedirs(dl, exist_ok=True)
    path = os.path.join(dl, os.path.basename(st["Filename"]))
    if not os.path.exists(path) or deb.sha256(path) != st["SHA256"]:
        deb.log(f"download {os.path.basename(path)}")
        deb.download(f"{deb.MIRROR}/{st['Filename']}", path)
        if deb.sha256(path) != st["SHA256"]:
            os.remove(path)
            deb.die(f"{pkg}: checksum does not match the signed index")
    subprocess.run(["dpkg-deb", "-x", path, dest], check=True)
    deb.log(f"{pkg} {st['Version']} ({suite or deb.SUITE})")


def main():
    raw = OUT + ".raw"
    shutil.rmtree(raw, ignore_errors=True)
    os.makedirs(raw)
    for pkg, suite in PKGS:
        fetch(pkg, suite, raw)
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(os.path.join(OUT, "lib"))
    shutil.copytree(os.path.join(raw, "usr", "include"), os.path.join(OUT, "include"), symlinks=False)
    libdir = os.path.join(raw, "usr", "lib", "x86_64-linux-gnu")
    for f in os.listdir(libdir):
        p = os.path.join(libdir, f)
        if (f.endswith(".a") or f in ("crt1.o", "crti.o", "crtn.o")) and os.path.isfile(p):
            shutil.copy(p, os.path.join(OUT, "lib", f))
    gcc = os.path.join(raw, "usr", "lib", "gcc", "x86_64-linux-gnu")
    ver = sorted(os.listdir(gcc))[-1]
    for f in ("crtbeginT.o", "crtend.o", "libgcc.a", "libgcc_eh.a"):
        shutil.copy(os.path.join(gcc, ver, f), os.path.join(OUT, "lib", f))
    # ld scripts (libm.a: GROUP of libm-2.41.a and libmvec.a) name the files by
    # their place in Debian: by name instead, ld finds them through -L
    for f in os.listdir(os.path.join(OUT, "lib")):
        p = os.path.join(OUT, "lib", f)
        with open(p, "rb") as fh:
            head = fh.read(16)
        if head.startswith(b"/* GNU ld script"):
            text = open(p).read().replace("/usr/lib/x86_64-linux-gnu/", "")
            open(p, "w").write(text)
    # the kernel's headers come for every architecture: x86-64's only
    inc = os.path.join(OUT, "include")
    for d in os.listdir(inc):
        if "-linux-" in d and not d.startswith("x86_64-linux-gnu"):
            shutil.rmtree(os.path.join(inc, d))
    shutil.rmtree(raw)
    open(os.path.join(OUT, ".done"), "w").close()
    deb.log(f"Linux C library for the runtime: {os.path.relpath(OUT, deb.ROOT)}")


if __name__ == "__main__":
    main()
