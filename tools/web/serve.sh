#!/bin/sh
# The web version on this computer (KST-239): http://127.0.0.1:8000/
# (build it first: tools/web/build-web.sh)
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
[ -d "$ROOT/build/web/site" ] || { echo "serve: run tools/web/build-web.sh first" >&2; exit 1; }
echo "Kestrel in the browser: http://127.0.0.1:8000/"
exec python3 -m http.server 8000 --bind 127.0.0.1 --directory "$ROOT/build/web/site"
