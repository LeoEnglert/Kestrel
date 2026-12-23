# DejaVu Sans and Serif: wide Unicode coverage, the web's fallback fonts.
# Debian builds the TTFs from FontForge sources (a tool Kestrel lacks); they
# come from Debian's binary package, verified like the source (deb.py binary).
python3 "$KROOT/tools/debian/deb.py" binary fonts-dejavu-core kbin
mkdir -p "$OUT/data/fonts"
cp kbin/usr/share/fonts/truetype/dejavu/*.ttf "$OUT/data/fonts/"
cp debian/copyright "$OUT/data/fonts/COPYING.dejavu"
