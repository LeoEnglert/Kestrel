# The MIME database (file name -> type): GIO, and through it WebKit, tell an
# HTML file from a picture by it. Written from freedesktop.org's XML by
# tools/debian/mimegen.py into /system/data/mime.
mkdir -p "$OUT/data/mime"
python3 -I "$KROOT/tools/debian/mimegen.py" data/freedesktop.org.xml.in "$OUT/data/mime"
cp COPYING "$OUT/data/mime/COPYING.shared-mime-info"
