#!/bin/sh
# MIT License © 2026 Binary Dice Games
#
# Assembles the browser player's site (docs/releases.md, "The engine in the
# browser") from a wasm player build and a packed demo:
#
#   sh web-site.sh <build-wasm/app> <demo.data> <out dir>
#
# OUT gets index.html (the player page; genie.html is the same page, for
# links made against a local build), genie.js, genie.wasm, the service
# worker that makes GitHub Pages cross-origin isolated, and demo.data, the
# game the page plays without ?package=. Fails if a file is missing.

set -eu
app=$1
demo=$2
out=$3

fail() {
  echo "web site: $*" >&2
  exit 1
}

rm -rf "$out"
mkdir -p "$out"
for f in genie.html genie.js genie.wasm coi-serviceworker.js; do
  [ -f "$app/$f" ] || fail "missing $app/$f"
  cp "$app/$f" "$out/$f"
done
# Older Emscripten releases start pthreads from a separate worker script.
if [ -f "$app/genie.worker.js" ]; then cp "$app/genie.worker.js" "$out/"; fi
cp "$out/genie.html" "$out/index.html"
[ -f "$demo" ] || fail "missing $demo"
cp "$demo" "$out/demo.data"
# GitHub Pages runs Jekyll on the site unless told not to.
touch "$out/.nojekyll"
ls -l "$out"
