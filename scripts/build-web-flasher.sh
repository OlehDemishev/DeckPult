#!/usr/bin/env bash
# Builds the page that installs DeckPult from the browser (D-044), with the firmware for all boards:
#
#   scripts/build-web-flasher.sh <version> <empty folder>
#
# The folder is a complete static site: any web server with https can serve it. Nothing is published or flashed.
set -euo pipefail
fail() { echo "error: $*" >&2; exit 1; }
VERSION=${1:-} OUT=${2:-}
[[ $VERSION =~ ^[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}$ && -n $OUT ]] || fail "usage: $0 <version, such as 1.0.0> <empty folder>"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
[[ -z $(ls -A "$OUT") ]] || fail "$OUT is not empty"
cd "$(dirname "$0")/.."
(cd web-flasher && npm ci --no-audit --no-fund && npm run build)
cp -R web-flasher/dist/. "$OUT/"
scripts/build-board-images.sh "$VERSION" "$OUT/firmware"
echo "The page is in $OUT"
