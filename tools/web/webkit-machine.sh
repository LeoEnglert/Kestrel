#!/bin/sh
# Makes one of GitHub's Ubuntu 26.04 machines ready for tools/web/webkit.sh
# (.github/workflows/browser.yml). It installs packages and deletes big
# software of the image to make room: not for your own computer.
set -eu
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "webkit-machine: only for GitHub's machines" >&2; exit 1; }
. /etc/os-release
[ "$VERSION_ID" = 26.04 ] || { echo "webkit-machine: Ubuntu $VERSION_ID, not 26.04" >&2; exit 1; }
sudo rm -rf /usr/share/dotnet /usr/local/lib/android /opt/ghc /usr/local/.ghcup /usr/share/swift /opt/hostedtoolcache/CodeQL
sudo apt-get update -q
# the second line is deb.py's HOST_TOOLS: it unpacks its own, but they need
# the libraries that come with them
sudo DEBIAN_FRONTEND=noninteractive apt-get install -qy --no-install-recommends \
    clang-21 lld-21 llvm-21 gcc g++ make bison flex bc patch file curl unzip zstd xz-utils ccache gpgv dpkg-dev python3 m4 \
    autotools-dev meson ninja-build pkgconf cmake gperf ruby3.3 unifdef libglib2.0-dev-bin libgio-2.0-dev-bin > /dev/null
# the versions Kestrel is built with, whatever else the image has
B=$HOME/kestrel-bin
mkdir -p "$B"
for t in clang clang++ ld.lld wasm-ld llvm-ar llvm-nm llvm-ranlib; do ln -sf "/usr/lib/llvm-21/bin/$t" "$B/$t"; done
for t in gcc g++; do ln -sf "/usr/bin/$t-15" "$B/$t"; done
ln -sf gcc "$B/cc" && ln -sf g++ "$B/c++"
for t in "$B"/*; do [ -x "$t" ] || { echo "webkit-machine: no $t" >&2; exit 1; }; done
echo "$B" >> "$GITHUB_PATH"
"$B/clang" --version | head -1
"$B/gcc" --version | head -1
"$B/gcc" -Q --help=target | grep -E '^ *-(march|mtune)=' # what it makes code for by itself
nproc && free -g | head -2 && df -h / "$GITHUB_WORKSPACE"
