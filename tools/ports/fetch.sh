#!/bin/sh
# fetch.sh URL ALGO:HASH DIR: downloads URL into DIR/dl (once), checks its
# hash (ALGO = sha256 or sha3_256, as Python's hashlib names them) and
# unpacks it (.zip, .tar.*) into DIR. A file with the wrong hash is deleted
# and the build stops: ports build only from the exact sources pinned here.
set -eu
url=$1 want=$2 dir=$3
algo=${want%%:*} hash=${want#*:}
file=$dir/dl/$(basename "$url")
mkdir -p "$dir/dl"
if [ ! -f "$file" ]; then
    echo "fetching $url"
    curl -fsSL -o "$file.part" "$url" || { rm -f "$file.part"; echo "fetch.sh: cannot download $url (offline? build without ports: make PORTS=0)" >&2; exit 1; }
    mv "$file.part" "$file"
fi
got=$(python3 -I -c 'import hashlib,sys; print(hashlib.new(sys.argv[1], open(sys.argv[2],"rb").read()).hexdigest())' "$algo" "$file")
if [ "$got" != "$hash" ]; then
    rm -f "$file"
    echo "fetch.sh: $url: $algo is $got, expected $hash" >&2
    exit 1
fi
case "$file" in
    *.zip) unzip -q -o "$file" -d "$dir" ;;
    *.tar.*|*.tgz) tar -xf "$file" -C "$dir" ;;
esac
