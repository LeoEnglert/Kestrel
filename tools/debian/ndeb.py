#!/usr/bin/env python3
"""Kestrel's Debian build service, native mode (KST-88).

    ndeb.py build PACKAGE...   the package's recipe built by kestrel-cc into
                               verified native programs and libraries; a
                               package without a recipe is built by its own
                               build system (tools/debian/native/generic.sh)
    ndeb.py auto PACKAGE...    the same after the libraries it needs (its
                               Build-Depends: the -dev packages, by their
                               source packages, recursively); writes a report
                               of what built (build/debian-native/report.txt)
    ndeb.py report             that report

Same trust chain, downloads and recipes as deb.py (tools/debian/deb.py);
sources, results and libraries go to build/debian-native (src/, out/,
sysroot/), so both modes can build at the same time. The recipes run with
tools/debian/env.sh and then tools/debian/native/env.sh. llvm-toolchain-22
(libc++) is tools/kcc/build-libcxx.sh natively.
"""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import deb  # noqa: E402

SHARED = deb.WORK                                   # build/debian: keyring, index, downloads, tools
deb.WORK = os.path.join(deb.ROOT, "build", "debian-native")
for d in ("keyring", "index", "dl", "tools"):       # deb.py finds them under its WORK
    os.makedirs(os.path.join(SHARED, d), exist_ok=True)
    link = os.path.join(deb.WORK, d)
    if not os.path.lexists(link):
        os.makedirs(deb.WORK, exist_ok=True)
        os.symlink(os.path.join(SHARED, d), link)
SKIP = {"llvm-toolchain-22": "tools/kcc/build-libcxx.sh"}
# from Debian's next release: the compiler inside Kestrel is the build
# machine's version (GCC 15: libc++ 22's headers need it, and a program built
# inside Kestrel can then be the same as the build machine's). The same
# trust chain: that release's InRelease, signed by the same archive keys.
NEXT = {"gcc-15": "forky"}


def next_release_index(suite):
    def index():
        old = deb.SUITE
        deb.SUITE = suite
        try:  # its own cached names; InRelease is fetched again when a name is missing
            return deb.parse_index(deb.verified_index("main/source/Sources.xz", f"Sources-{suite}.xz"))
        finally:
            deb.SUITE = old
    return index


AUTOTOOLS_DEBS = ["autoconf", "automake", "libtool", "autopoint", "gettext", "autoconf-archive"]


def autotools():
    """autoreconf for sources released without a generated configure (jq):
    the build machine's autoconf, automake and libtool packages unpacked
    (not installed) into build/debian-native/autotools, their paths moved
    there (KST-204). Perl and m4 are the build machine's."""
    d = os.path.join(deb.WORK, "autotools")
    x = os.path.join(d, "x")
    stamp = os.path.join(d, ".done")
    if os.path.exists(stamp) and open(stamp).read() == " ".join(AUTOTOOLS_DEBS):
        return x
    dl = os.path.join(d, "debs")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(dl)
    subprocess.run(["apt-get", "download"] + AUTOTOOLS_DEBS, cwd=dl, check=True)
    for f in sorted(os.listdir(dl)):
        subprocess.run(["dpkg-deb", "-x", os.path.join(dl, f), x], check=True)
    import re
    tools = "|".join(re.escape(f) for f in sorted(os.listdir(os.path.join(x, "usr", "bin")), key=len, reverse=True))
    share = re.compile(r"/usr/share/(autoconf|automake-[0-9.]+|aclocal-[0-9.]+|aclocal|libtool|gettext)|/usr/bin/(%s)\b" % tools)
    for top in ("usr/bin", "usr/share"):
        for root, _, files in os.walk(os.path.join(x, top)):
            for f in files:
                p = os.path.join(root, f)
                if os.path.islink(p):
                    continue
                try:
                    t = open(p, encoding="utf-8").read()
                except (UnicodeDecodeError, OSError):
                    continue
                t2 = share.sub(lambda m: x + ("/usr/share/" + m.group(1) if m.group(1) else "/usr/bin/" + m.group(2)), t)
                if t2 != t:
                    open(p, "w", encoding="utf-8").write(t2)
    b = os.path.join(x, "usr", "bin")
    for f in os.listdir(b):  # automake-1.18 -> automake
        m = re.match(r"(automake|aclocal)-[0-9.]+$", f)
        if m and not os.path.exists(os.path.join(b, m.group(1))):
            os.symlink(f, os.path.join(b, m.group(1)))
    for am in os.listdir(os.path.join(x, "usr", "share")):  # config.guess/sub: autotools-dev's, as the recipes use
        if am.startswith("automake-"):
            for f in ("config.guess", "config.sub"):
                p = os.path.join(x, "usr", "share", am, f)
                if os.path.lexists(p):
                    os.remove(p)
                shutil.copy(os.path.join(SHARED, "tools", f), p)
    open(stamp, "w").write(" ".join(AUTOTOOLS_DEBS))
    return x


def build(pkg):
    if pkg in SKIP:
        deb.log(f"{pkg}: native through {SKIP[pkg]}")
        return
    recipe = os.path.join(deb.RECIPES, pkg + ".sh")
    if not os.path.exists(recipe):  # KST-204: its own build system
        recipe = os.path.join(deb.ROOT, "tools", "debian", "native", "generic.sh")
        deb.log(f"{pkg}: no recipe, its build system builds it")
    deb.host_tools()
    shutil.rmtree(os.path.join(deb.WORK, "src", pkg), ignore_errors=True)
    if pkg in NEXT:
        trixie = deb.sources_index
        deb.sources_index = next_release_index(NEXT[pkg])
        try:
            src, ver = deb.fetch(pkg)
        finally:
            deb.sources_index = trixie
    else:
        src, ver = deb.fetch(pkg)
    out = os.path.join(deb.WORK, "out", pkg)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    env = dict(os.environ, SRC=src, OUT=out, PKG=pkg, VERSION=ver, KROOT=deb.ROOT, KNATIVE="1",
               KGENERIC_ARGS=OPTIONS.get(pkg, ""))
    if any(os.path.exists(os.path.join(src, f)) for f in ("configure.ac", "configure.in")):
        env["KAUTOTOOLS"] = autotools() + "/usr/bin"
    logf = os.path.join(deb.WORK, "out", pkg + ".log")
    deb.log(f"native build {pkg} {ver} (log: {os.path.relpath(logf, deb.ROOT)})")
    with open(logf, "w") as lf:
        r = subprocess.run(["sh", "-eu", "-c", f'. "{deb.ROOT}/tools/debian/env.sh"; . "{deb.ROOT}/tools/debian/native/env.sh"; '
                            f'. "{recipe}"'], cwd=src, env=env, stdout=lf, stderr=subprocess.STDOUT)
    if r.returncode:
        os.system(f"tail -25 '{logf}'")
        deb.die(f"{pkg}: native build failed")
    deb.static_pc()
    kxes = sorted(f for f in os.listdir(out) if f.endswith(".kxe"))
    open(os.path.join(out, ".ok"), "w").write(ver + "\n")
    deb.log(f"{pkg}: {', '.join(kxes) or 'no programs'}")
    return ver, kxes


# ---- KST-204: what a package needs, built first -------------------------------
# what the SDK, kestrel-cc or the build machine give: never built for a package
PROVIDED = {"libc6-dev", "linux-libc-dev", "libc-dev", "libstdc++-dev", "libc++-dev", "libc++abi-dev"}
PROVIDED_PREFIX = ("libstdc++-", "libgcc-", "libc++-", "libc++abi-", "gcc-", "g++-", "libclang", "llvm-")
# Linux's own parts Kestrel does not have or use (SELinux, the console
# mouse, systemd, audit, AppArmor) and build tools that end in -dev: the
# package's configure finds them missing and goes without
NOT_FOR_KESTREL = {"libselinux1-dev", "libselinux-dev", "libsepol-dev", "libacl1-dev", "libattr1-dev", "libgpm-dev", "libsystemd-dev", "libudev-dev", "libaudit-dev",
                   "libapparmor-dev", "libcap-ng-dev", "libseccomp-dev", "dpkg-dev", "python3-dev", "python3-all-dev",
                   "libpython3-dev", "libpython3-all-dev", "libsemanage-dev", "libdbus-1-dev"}
REPORT = os.path.join(deb.WORK, "report.txt")
# options a package's own build system needs for Kestrel -- one line instead
# of a recipe (KGENERIC_ARGS of tools/debian/native/generic.sh)
OPTIONS = {
    "xz-utils": "--disable-clmul-crc --disable-arm64-crc32 --disable-doc",  # x86 intrinsics
    "xxhash": "DISPATCH=0",  # x86 code chosen at run time
}


def build_deps(stanza):
    """The -dev packages a source package needs to build (no test-only ones)."""
    deps = []
    for field in ("Build-Depends", "Build-Depends-Arch"):
        for item in stanza.get(field, "").replace("\n", " ").split(","):
            alt = item.split("|")[0].strip()
            if not alt or "<!nocheck>" in alt or "<!nodoc>" in alt:
                continue
            arch = alt[alt.find("[") + 1:alt.find("]")] if "[" in alt else ""
            if arch and "!" not in arch and not any(a in arch for a in ("linux-any", "amd64", "any-amd64")):
                continue  # only for other systems
            name = alt.split()[0].split(":")[0]
            if name.endswith("-dev") and name not in PROVIDED and name not in NOT_FOR_KESTREL \
                    and not name.startswith(PROVIDED_PREFIX):
                deps.append(name)
    return deps


def is_built(src):
    out = os.path.join(deb.WORK, "out", src)
    return os.path.exists(os.path.join(out, ".ok")) or (
        os.path.isdir(out) and os.path.exists(os.path.join(deb.RECIPES, src + ".sh")) and os.listdir(out))


def auto(pkgs):
    sources = deb.sources_index()
    by_binary = {}
    for name, st in sources.items():
        for b in st.get("Binary", "").replace("\n", " ").split(","):
            by_binary.setdefault(b.strip(), name)
    results, state = {}, {}

    def visit(src, chain):
        if src in state:
            return state[src]
        if src in SKIP or src in NEXT or (is_built(src) and src not in pkgs):
            state[src] = "ok"
            return "ok"
        st = sources.get(src)
        if not st:
            state[src] = "failed"
            results[src] = ("?", "not in Debian " + deb.SUITE, [])
            return "failed"
        state[src] = "building"
        missing = []
        for dev in build_deps(st):
            dsrc = by_binary.get(dev)
            if not dsrc:
                missing.append(dev + " (no source package)")
            elif dsrc in chain or state.get(dsrc) == "building":
                continue  # a cycle: Debian builds those with a bootstrap profile; try without
            elif visit(dsrc, chain + [src]) != "ok":
                missing.append(dev)
        if missing:
            state[src] = "failed"
            results[src] = (st["Version"], "needs " + ", ".join(missing), [])
            return "failed"
        try:
            ver, kxes = build(src)
            results[src] = (ver, "built", kxes)
            state[src] = "ok"
        except SystemExit:
            results[src] = (st["Version"], "failed (see out/%s.log)" % src, [])
            state[src] = "failed"
        return state[src]

    for p in pkgs:
        visit(sources[p]["Package"] if p in sources else by_binary.get(p, p), [])
    old = {}
    if os.path.exists(REPORT):
        for line in open(REPORT):
            if line.strip() and not line.startswith("#"):
                old[line.split("\t")[0]] = line.rstrip("\n")
    for src, (ver, what, kxes) in results.items():
        old[src] = "\t".join([src, ver, what, " ".join(k[:-4] for k in kxes)])
    with open(REPORT, "w") as f:
        f.write("# package\tversion\tresult\tprograms (KST-204: ndeb.py auto)\n")
        for k in sorted(old):
            f.write(old[k] + "\n")
    report()
    return all(results.get(p, ("", "built"))[1] == "built" for p in pkgs)


def report():
    if not os.path.exists(REPORT):
        print("no report yet (ndeb.py auto PACKAGE...)")
        return
    rows = [l.rstrip("\n").split("\t") for l in open(REPORT) if l.strip() and not l.startswith("#")]
    built = sum(1 for r in rows if len(r) > 2 and r[2] == "built")
    for r in rows:
        print(f"{r[0]:<24} {r[1]:<22} {r[2]:<40} {r[3] if len(r) > 3 else ''}")
    print(f"{built} of {len(rows)} built")


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "build":
        for p in sys.argv[2:]:
            build(p)
    elif len(sys.argv) >= 3 and sys.argv[1] == "auto":
        sys.exit(0 if auto(sys.argv[2:]) else 1)
    elif len(sys.argv) == 2 and sys.argv[1] == "report":
        report()
    else:
        print(__doc__)
        sys.exit(2)
