#!/bin/sh
# MIT License © 2026 Binary Dice Games
#
# The release's version check (docs/releases.md): prints "version=",
# "tag=" and "prerelease=" lines (for $GITHUB_OUTPUT).
#
#   sh release-check.sh <tag or empty>
#
# The project VERSION in CMakeLists.txt must be X.Y.Z. With a tag (a tag
# push), it must be v<X.Y.Z> or v<X.Y.Z>-<pre>; without one (a dry run) the
# tag is v<X.Y.Z>. Exits 1 with one line on standard error otherwise.

set -eu
tag=${1:-}

fail() {
  echo "release check: $*" >&2
  exit 1
}

version=$(sed -n 's/^  VERSION \([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)$/\1/p' CMakeLists.txt | head -n 1)
[ -n "$version" ] || fail "no project VERSION X.Y.Z in CMakeLists.txt"

prerelease=false
if [ -n "$tag" ]; then
  case $tag in
    "v$version") ;;
    "v$version"-*)
      suffix=${tag#"v$version"-}
      printf '%s' "$suffix" | grep -Eq '^[0-9A-Za-z.]+$' || fail "tag $tag: bad prerelease suffix"
      prerelease=true
      ;;
    *) fail "tag $tag does not match the project VERSION $version in CMakeLists.txt" ;;
  esac
fi

echo "version=$version"
echo "tag=${tag:-v$version}"
echo "prerelease=$prerelease"
