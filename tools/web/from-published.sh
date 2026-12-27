#!/bin/sh
# Rebuild the web version where the whole system cannot be built (macOS):
# takes Kestrel's system files and kernel from the published site (branch
# gh-pages) instead of `make vm`, and builds cc with Zig (web-cc.sh). The
# page, the compiler and what goes on the disk are then as in this folder;
# the runtime and the other programs stay as they were published.
#
#   tools/web/from-published.sh && tools/web/build-web.sh && tools/web/serve.sh
#
# Needs: zstd, zig, e2fsprogs (brew install zstd zig e2fsprogs).
set -eu
cd "$(dirname "$0")/../.."
PATH=$PATH:/opt/homebrew/opt/e2fsprogs/sbin:/usr/local/opt/e2fsprogs/sbin
VM=build/vm
if [ -d "$VM/root/system" ] && [ ! -f "$VM/.from-published" ]; then
    echo "from-published: $VM/root is a system built here (make vm): use tools/web/build-web.sh" >&2
    exit 1
fi
REF=${1:-origin/gh-pages}
TMP=build/web/published
rm -rf "$TMP" && mkdir -p "$TMP" "$VM"
git archive "$REF" v86/images | tar -xf - -C "$TMP"
for p in $(ls "$TMP"/v86/images/kestrel-web-*.zst | sed 's/.*kestrel-web-\([0-9]*\)-.*/\1 &/' | sort -n | cut -d' ' -f2); do
    zstd -dc "$p"
done > "$TMP/disk.img"
touch "$VM/.from-published"
rm -rf "$VM/root" && mkdir -p "$VM/root"
# "changing ownership" messages: the files belong to whoever builds, as in make vm
debugfs -R "rdump / $VM/root" "$TMP/disk.img" 2>&1 | grep -v -e '^debugfs' -e 'changing ownership' || true
rm -rf "$VM/root/lost+found"
[ -f "$VM/root/system/kestrel" ] && [ -f "$VM/root/system/programs/shell.kxe" ] || {
    echo "from-published: the disk of $REF cannot be read" >&2; exit 1; }
cp "$TMP/v86/images/bzImage" "$VM/bzImage"
rm -rf "$TMP"
tools/web/web-cc.sh
echo "from-published: $VM/root from $(git rev-parse --short "$REF"); now tools/web/build-web.sh"
