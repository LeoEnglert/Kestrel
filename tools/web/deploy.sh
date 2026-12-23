#!/bin/sh
# Puts build/web/site on the gh-pages branch (KST-239) and pushes it.
#
#   tools/web/build-web.sh && tools/web/deploy.sh
#
# gh-pages holds one commit, replaced on every deploy (push --force): the disk
# parts (about 40 MB) never pile up in the history. Once, on GitHub:
# Settings > Pages > Deploy from a branch > gh-pages, / (root). The site is
# then https://<user>.github.io/<repo>/.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SITE=$ROOT/build/web/site
[ -f "$SITE/index.html" ] || { echo "deploy: run tools/web/build-web.sh first" >&2; exit 1; }
cd "$ROOT"
IDX=$ROOT/build/web/.gh-pages-index
rm -f "$IDX"
# -f: the repository's .gitignore (build/, *.log) must not drop the site's own build/ folder
GIT_INDEX_FILE=$IDX git --work-tree="$SITE" add -f -A .
tree=$(GIT_INDEX_FILE=$IDX git write-tree)
rm -f "$IDX"
src=$(git rev-parse --short HEAD)
commit=$(git commit-tree "$tree" -m "Kestrel in the browser, built from $src (tools/web/build-web.sh)")
git update-ref refs/heads/gh-pages "$commit"
echo "deploy: gh-pages = $(git rev-parse --short gh-pages) ($(git ls-tree -r gh-pages | wc -l) files)"
[ "${1:-}" = "--no-push" ] && exit 0
git push --force origin gh-pages
