#!/usr/bin/env python3
"""mkpage.py INDEX.html: puts Kestrel's part (kestrel.js, host.js, tablet.js, kestrel.css) into the
emulator's page (build-web.sh). Stops when the page is not the known one."""
import sys

p = sys.argv[1]
s = open(p, encoding="utf-8").read()
for old, new in (
        ('<script src="build/v86_all.js', '<script src="kestrel.js"></script>\n<script src="kgl_ops.js"></script>\n<script src="host.js"></script>\n<script src="build/v86_all.js'),
        ('v86_all.js?98e7110c2"></script>', 'v86_all.js?98e7110c2"></script>\n<script src="tablet.js"></script>'),
        ('<link rel="stylesheet" href="v86.css">',
         '<link rel="stylesheet" href="v86.css">\n<link rel="stylesheet" href="kestrel.css">'),
        ("<title>v86_64</title>", "<title>Kestrel OS</title>")):
    if s.count(old) != 1:
        sys.exit("mkpage: %s has changed: %s" % (p, old))
    s = s.replace(old, new)
open(p, "w", encoding="utf-8").write(s)
