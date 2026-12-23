#!/bin/sh
# krewrite.c must write what krewrite.py writes (KST-173), byte for byte, in
# both modes (clang's assembler and GNU as):  krewrite-check.sh FILE.s...
set -eu
T=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d)
gcc -std=gnu17 -O2 -o "$W/krewrite" "$T/krewrite.c"
bad=0
for f in "$@"; do
    for g in "" x; do
        KCC_GNU=$g python3 "$T/krewrite.py" "$f" "$W/p.s"
        KCC_GNU=$g "$W/krewrite" "$f" "$W/c.s"
        cmp -s "$W/p.s" "$W/c.s" || { echo "differs: $f ${g:+(GNU)}"; bad=1; }
    done
done
rm -rf "$W"
[ $bad = 0 ] && echo "krewrite.c = krewrite.py on $# files"
exit $bad
