#!/bin/sh
# MIT License © 2026 Binary Dice Games
#
# Checks an engine archive the way a user meets it (docs/releases.md):
# unpacked somewhere else than the build, run from another directory.
#
#   sh release-smoke.sh <genie-X.Y.Z-<platform>.tar.gz|.zip> <X.Y.Z> <work dir>
#
#   1. genie --version names the version;
#   2. with no --project it finds the demo project beside the executable;
#   3. the demo ships baked: building it bakes nothing (so needs no glslc);
#   4. --new_project makes a project that the archive's own asset baker
#      bakes and --build packs;
#   5. Linux: that game plays offscreen for 30 frames (exit code 4, no
#      renderer on this machine, skips this step).
# Leaves the unpacked engine in <work dir>/genie-X.Y.Z-<platform>/.

set -eu
archive=$1
version=$2
work=$3

fail() {
  echo "release smoke: $*" >&2
  exit 1
}

rm -rf "$work"
mkdir -p "$work"
name=$(basename "$archive")
case $name in
  *.zip)
    if command -v unzip > /dev/null; then unzip -q "$archive" -d "$work"
    else python -m zipfile -e "$archive" "$work"; fi # Git Bash on Windows
    name=${name%.zip} ;;
  *.tar.gz) tar -xzf "$archive" -C "$work"; name=${name%.tar.gz} ;;
  *) fail "not a .zip or .tar.gz: $archive" ;;
esac
root="$work/$name"
exe="$root/genie"
[ -f "$exe.exe" ] && exe="$exe.exe"
[ -f "$exe" ] || fail "no genie executable in $root"
cd "$work" # not the archive's directory: files are found beside the executable

out=$("$exe" --version 2>&1) || true
echo "$out"
echo "$out" | grep -q "$version" || fail "--version does not name $version"

out=$("$exe" --list_scenes) || fail "--list_scenes failed"
echo "$out" | grep -q 'scenes/hub.scene' || fail "the demo project is not found beside the executable:
$out"

out=$("$exe" --project="$root/projects/demo" --build 2>&1) || fail "building the demo failed:
$out"
echo "$out" | grep -q ' 0 baked,' || fail "the shipped demo was baked again (it should be up to date):
$out"

out=$("$exe" --new_project="$work/my_game" --build 2>&1) || fail "--new_project --build failed:
$out"
echo "$out"
[ -f "$work/my_game/resources/scenes/main.scene" ] || fail "the new project was not baked"
[ -f "$work/my_game/build/packages/main.package" ] || fail "the new project was not built"

if [ "$(uname -s)" = Linux ]; then
  rc=0
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "$exe" --project="$work/my_game/build" --mode=game \
    --renderer=sdl3_gl --exit_after_frames=30 || rc=$?
  case $rc in
    0) ;;
    4) echo "release smoke: no renderer here; the game was not played" ;;
    *) fail "playing the new project's build exited with $rc" ;;
  esac
fi
echo "release smoke: $name OK"
