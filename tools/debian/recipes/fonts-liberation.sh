# Liberation Sans, Serif and Mono: the sizes of Arial, Times New Roman and
# Courier New, so pages laid out for those keep their layout (fontconfig's
# 30-metric-aliases.conf maps the names). TTFs from Debian's verified binary
# package (FontForge sources, as fonts-dejavu).
python3 "$KROOT/tools/debian/deb.py" binary fonts-liberation kbin
mkdir -p "$OUT/data/fonts"
cp kbin/usr/share/fonts/truetype/liberation/*.ttf "$OUT/data/fonts/"
cp debian/copyright "$OUT/data/fonts/COPYING.liberation"
