#!/bin/sh
# Build a release source tarball suitable for Void xbps-src / GitHub Releases.
# Usage: packaging/void/mk-release-tarball.sh [REF]
# Uses version= from packaging/void/template; output: ./starship-fast-<version>.tar.gz
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
TEMPLATE="$ROOT/packaging/void/template"
VERSION=$(sed -n 's/^version=//p' "$TEMPLATE" | head -1)
[ -n "$VERSION" ] || { echo "version not found in $TEMPLATE" >&2; exit 1; }
REF="${1:-HEAD}"
OUT="$ROOT/starship-fast-${VERSION}.tar.gz"
cd "$ROOT"
# Ensure required tracked generated/runtime files are in the commit being archived
for f in Makefile data/assets.bin src/defaults.inc src/mod_index.inc src/assets.inc; do
    if ! git cat-file -e "${REF}:${f}" 2>/dev/null; then
        echo "missing required file in ${REF}: $f" >&2
        exit 1
    fi
done
git archive --format=tar.gz --prefix="starship-fast-${VERSION}/" -o "$OUT" "$REF"
echo "wrote $OUT"
sha256sum "$OUT" 2>/dev/null || true
