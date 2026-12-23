# Droid Sans Fallback: Chinese, Japanese and Korean characters (and more) in
# one font of about 4 MB (Apache 2.0), so pages in those languages show text
# instead of boxes (KST-213); fontconfig falls back to it for characters the
# other fonts lack. TTF from Debian's verified binary package.
python3 "$KROOT/tools/debian/deb.py" binary fonts-droid-fallback kbin
mkdir -p "$OUT/data/fonts"
cp kbin/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf "$OUT/data/fonts/"
cp debian/copyright "$OUT/data/fonts/COPYING.droid"
