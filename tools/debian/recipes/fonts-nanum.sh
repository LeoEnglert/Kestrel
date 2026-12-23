# Nanum Gothic: Korean (Hangul) text, which Droid Sans Fallback lacks
# (KST-213); SIL Open Font License. TTF from Debian's verified binary package.
python3 "$KROOT/tools/debian/deb.py" binary fonts-nanum kbin
mkdir -p "$OUT/data/fonts"
cp kbin/usr/share/fonts/truetype/nanum/NanumGothic.ttf "$OUT/data/fonts/"
cp debian/copyright "$OUT/data/fonts/COPYING.nanum"
