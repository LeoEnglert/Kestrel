#!/usr/bin/env python3
"""Kestrel's Debian build service, host side (KST-197, E23 route A).

    deb.py fetch PACKAGE     source package from Debian stable, verified
    deb.py build PACKAGE     fetch, then build it with its recipe into .kxe
    deb.py list              packages that have a recipe
    deb.py binary PACKAGE DIR  a binary package of data (fonts) from Debian
                             stable, verified the same way, unpacked in DIR

Trust chain (no step trusts the network):
  1. debian-archive-keyring is fetched with `apt-get download`, which checks
     it against the build machine's own signed archive index;
  2. Debian's InRelease is checked with gpgv against that keyring;
  3. InRelease pins the SHA-256 of main/source/Sources.xz;
  4. Sources pins the SHA-256 of every file of a source package (.dsc,
     upstream tarball, Debian changes), each checked before unpacking.
     For data that Debian builds with tools Kestrel does not have (fonts
     from FontForge sources), main/binary-all/Packages pins the .deb.

Output: build/debian/src/PKG (unpacked source), build/debian/out/PKG/
(programs as .wasm and .kxe, data files under share/), built by
tools/debian/recipes/PKG.sh with the Kestrel cross toolchain
(tools/debian/env.sh).
"""
import hashlib
import lzma
import os
import re
import shutil
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.path.join(ROOT, "build", "debian")
MIRROR = "https://deb.debian.org/debian"
SUITE = "trixie"
RECIPES = os.path.join(ROOT, "tools", "debian", "recipes")


def log(msg):
    print("deb: " + msg, flush=True)


def die(msg):
    sys.exit("deb: " + msg)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url, path):
    tmp = path + ".part"
    with urllib.request.urlopen(url, timeout=120) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, path)


def keyring():
    d = os.path.join(WORK, "keyring")
    kr = os.path.join(d, "x", "usr", "share", "keyrings", "debian-archive-keyring.gpg")
    if not os.path.exists(kr):
        os.makedirs(d, exist_ok=True)
        subprocess.run(["apt-get", "download", "debian-archive-keyring"], cwd=d, check=True)
        deb = [f for f in os.listdir(d) if f.endswith(".deb")][0]
        subprocess.run(["dpkg-deb", "-x", os.path.join(d, deb), os.path.join(d, "x")], check=True)
    return kr


# build tools the build machine lacks, as Ubuntu packages (apt checks them),
# unpacked under build/debian/tools/x and used from there: nothing installed
HOST_TOOLS = ["autotools-dev", "meson", "ninja-build", "pkgconf", "pkgconf-bin", "libpkgconf7",
              "cmake", "cmake-data", "libjsoncpp26", "librhash1", "gperf",
              "ruby3.3", "libruby3.3", "unifdef", "libglib2.0-dev-bin", "libgio-2.0-dev-bin"]


def host_tools():
    """Unpacks HOST_TOOLS once; parallel builds (make -j) wait on a lock, and
    a new set replaces the old one in one rename."""
    import fcntl
    d = os.path.join(WORK, "tools")
    x = os.path.join(d, "x")
    stamp = os.path.join(d, ".tools")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, ".lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if os.path.exists(stamp) and open(stamp).read() == " ".join(HOST_TOOLS):
            return
        dl = os.path.join(d, "debs")
        shutil.rmtree(dl, ignore_errors=True)
        os.makedirs(dl)
        subprocess.run(["apt-get", "download"] + HOST_TOOLS, cwd=dl, check=True)
        new = x + ".new"
        shutil.rmtree(new, ignore_errors=True)
        for f in sorted(os.listdir(dl)):
            subprocess.run(["dpkg-deb", "-x", os.path.join(dl, f), new], check=True)
        for f in ("config.sub", "config.guess"):
            shutil.copy(os.path.join(new, "usr", "share", "misc", f), os.path.join(d, f))
        if os.path.exists(x):
            os.rename(x, x + ".old")
        os.rename(new, x)
        shutil.rmtree(x + ".old", ignore_errors=True)
        open(stamp, "w").write(" ".join(HOST_TOOLS))


def verified_index(rel, name):
    """A file of the archive's index (rel: e.g. main/source/Sources.xz),
    checked against the signed InRelease; kept as build/debian/index/NAME."""
    d = os.path.join(WORK, "index")
    os.makedirs(d, exist_ok=True)
    inrel = os.path.join(d, "InRelease")
    path = os.path.join(d, name)
    if not os.path.exists(path):
        download(f"{MIRROR}/dists/{SUITE}/InRelease", inrel)
        r = subprocess.run(["gpgv", "--keyring", keyring(), "--output", inrel + ".txt", inrel], capture_output=True, text=True)
        if r.returncode:
            os.remove(inrel)
            die("InRelease signature check failed:\n" + r.stderr)
        want = None
        in_sha = False
        for line in open(inrel + ".txt"):
            if line.startswith("SHA256:"):
                in_sha = True
            elif in_sha and line.startswith(" "):
                h, _, name = line.split()
                if name == rel:
                    want = h
            else:
                in_sha = False
        if not want:
            die(f"InRelease names no {rel}")
        download(f"{MIRROR}/dists/{SUITE}/{rel}", path + ".new")
        if sha256(path + ".new") != want:
            os.remove(path + ".new")
            die(f"{rel} does not match InRelease")
        os.replace(path + ".new", path)
        log(f"{rel} of Debian {SUITE} verified")
    return path


def parse_index(path):
    index = {}
    with lzma.open(path, "rt", encoding="utf-8", errors="replace") as f:
        for stanza in f.read().split("\n\n"):
            fields, key = {}, None
            for line in stanza.splitlines():
                if line.startswith((" ", "\t")) and key:
                    fields[key] += "\n" + line.strip()
                elif ":" in line:
                    key, _, val = line.partition(":")
                    fields[key] = val.strip()
            if "Package" in fields:
                index[fields["Package"]] = fields
    return index


def sources_index():
    """Verified Sources of SUITE/main: {package: stanza dict}."""
    return parse_index(verified_index("main/source/Sources.xz", "Sources.xz"))


def binary(pkg, dest):
    """An architecture-independent binary package (data: fonts), checked
    against the signed index and unpacked into dest."""
    st = parse_index(verified_index("main/binary-all/Packages.xz", "Packages-all.xz")).get(pkg)
    if not st:
        die(f"no binary package '{pkg}' (all architectures) in Debian {SUITE}")
    dl = os.path.join(WORK, "dl", "binary")
    os.makedirs(dl, exist_ok=True)
    path = os.path.join(dl, os.path.basename(st["Filename"]))
    if not os.path.exists(path) or sha256(path) != st["SHA256"]:
        log(f"download {os.path.basename(path)}")
        download(f"{MIRROR}/{st['Filename']}", path)
        if sha256(path) != st["SHA256"]:
            os.remove(path)
            die(f"{pkg}: checksum does not match the signed index")
    os.makedirs(dest, exist_ok=True)
    subprocess.run(["dpkg-deb", "-x", path, dest], check=True)


def fetch(pkg):
    st = sources_index().get(pkg)
    if not st:
        die(f"no source package '{pkg}' in Debian {SUITE}")
    ver = st["Version"]
    dl = os.path.join(WORK, "dl", pkg)
    os.makedirs(dl, exist_ok=True)
    files = []
    for line in st.get("Checksums-Sha256", "").splitlines():
        parts = line.split()
        if len(parts) == 3:
            files.append((parts[0], parts[2]))
    dsc = None
    for h, name in files:
        path = os.path.join(dl, name)
        if not os.path.exists(path) or sha256(path) != h:
            log(f"download {name}")
            download(f"{MIRROR}/{st['Directory']}/{name}", path)
            if sha256(path) != h:
                os.remove(path)
                die(f"{name}: checksum does not match the signed index")
        if name.endswith(".dsc"):
            dsc = path
    src = os.path.join(WORK, "src", pkg)
    stamp = os.path.join(src, ".kestrel-version")
    if not (os.path.exists(stamp) and open(stamp).read() == ver):
        shutil.rmtree(src, ignore_errors=True)
        os.makedirs(os.path.dirname(src), exist_ok=True)
        # hashes are already checked against the signed index
        subprocess.run(["dpkg-source", "--no-check", "-x", dsc, src], check=True, capture_output=True)
        open(stamp, "w").write(ver)
        log(f"{pkg} {ver} unpacked in {os.path.relpath(src, ROOT)}")
    return src, ver


def static_pc():
    """Every library is static: the private requirements of .pc files are
    what links them (libbrotlidec needs libbrotlicommon), so they move into
    the public ones for every consumer."""
    pcdir = os.path.join(WORK, "sysroot", "usr", "lib", "pkgconfig")
    for f in os.listdir(pcdir) if os.path.isdir(pcdir) else []:
        path = os.path.join(pcdir, f)
        lines = open(path).read().splitlines()
        priv = {k: "" for k in ("Libs", "Requires")}
        for ln in lines:
            for k in priv:
                if ln.startswith(k + ".private:"):
                    priv[k] = ln.split(":", 1)[1].strip()
        if not any(priv.values()):
            continue
        out = []
        for ln in lines:
            if ln.startswith("Libs.private:") or ln.startswith("Requires.private:"):
                continue
            for k, v in priv.items():
                if v and ln.startswith(k + ":"):
                    ln = ln + (", " if k == "Requires" and ln.split(":", 1)[1].strip() else " ") + v
                    priv[k] = ""
            out.append(ln)
        for k, v in priv.items():
            if v:
                out.append(f"{k}: {v}")
        open(path, "w").write("\n".join(out) + "\n")


def build(pkg):
    recipe = os.path.join(RECIPES, pkg + ".sh")
    if not os.path.exists(recipe):
        die(f"no recipe for '{pkg}' (tools/debian/recipes/{pkg}.sh)")
    host_tools()
    shutil.rmtree(os.path.join(WORK, "src", pkg), ignore_errors=True) # every build from fresh sources
    src, ver = fetch(pkg)
    out = os.path.join(WORK, "out", pkg)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    env = dict(os.environ, SRC=src, OUT=out, PKG=pkg, VERSION=ver, KROOT=ROOT)
    logf = os.path.join(WORK, "out", pkg + ".log")
    log(f"build {pkg} {ver} (log: {os.path.relpath(logf, ROOT)})")
    with open(logf, "w") as lf:
        r = subprocess.run(["sh", "-eu", "-c", f'. "{ROOT}/tools/debian/env.sh"; . "{recipe}"'], cwd=src, env=env,
                           stdout=lf, stderr=subprocess.STDOUT)
    if r.returncode:
        os.system(f"tail -25 '{logf}'")
        die(f"{pkg}: build failed")
    static_pc()
    kxes = sorted(f for f in os.listdir(out) if f.endswith(".kxe"))
    log(f"{pkg}: {', '.join(kxes) or 'no programs'}")


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "list":
        print("\n".join(sorted(f[:-3] for f in os.listdir(RECIPES) if f.endswith(".sh"))))
    elif len(sys.argv) == 4 and sys.argv[1] == "binary":
        binary(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 3 and sys.argv[1] == "fetch":
        fetch(sys.argv[2])
    elif len(sys.argv) >= 3 and sys.argv[1] == "build":
        for p in sys.argv[2:]:
            build(p)
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == "__main__":
    main()
