#!/usr/bin/env python3
"""Generate the demo asset pack into projects/demo/assets/
(spec/26_genie_app_and_demos DESIGN.md section 5.7).

    python3 tools/demo_content/generate.py                 # everything
    python3 tools/demo_content/generate.py --only art      # art | audio | font | video
    python3 tools/demo_content/generate.py --only art --atlas terrain
    python3 tools/demo_content/generate.py --check         # verify committed output

Outputs are deterministic and committed; builds never run this. ``--check``
regenerates into a temporary copy of the assets directory and fails if any
generated file differs from the committed one.
"""

import argparse
import filecmp
import importlib
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "sprites"))

try:
    import pixelkit  # noqa: E402  (needs numpy + Pillow)
except ImportError as e:  # pragma: no cover
    print(f"skipped: {e}")
    sys.exit(77)  # ctest SKIP_RETURN_CODE

ATLASES = ["terrain", "environment", "characters", "enemies", "fx", "items", "ui", "tiles", "town"]
GROUPS = ["art", "font", "audio", "video"]


def run(only, atlas):
    groups = [only] if only else GROUPS
    if "art" in groups:
        pixelkit.write_palette_json()
        for name in ([atlas] if atlas else ATLASES):
            module = importlib.import_module(name)
            print(f"[art] {name}")
            module.build()
    if "font" in groups:
        importlib.import_module("font").build()
    if "audio" in groups:
        sys.path.insert(0, os.path.join(HERE, "audio"))
        importlib.import_module("synth_all").build()
    if "video" in groups:
        sys.path.insert(0, os.path.join(HERE, "video"))
        importlib.import_module("portal").build()


def check(only, atlas) -> int:
    """Regenerate into a temp copy and compare. Video is left out unless
    asked for: its bytes depend on the local ffmpeg build."""
    real = pixelkit.ASSETS
    with tempfile.TemporaryDirectory() as tmp:
        copy = os.path.join(tmp, "assets")
        shutil.copytree(real, copy)
        pixelkit.ASSETS = copy
        for mod in list(sys.modules.values()):
            if getattr(mod, "ASSETS", None) == real:
                mod.ASSETS = copy
        try:
            run(only, atlas) if only else [run(g, atlas) for g in ("art", "font", "audio")]
        except ImportError as e:
            print(f"skipped: {e}")
            return 77
        diffs = []
        for root, _, files in os.walk(copy):
            for f in files:
                p = os.path.join(root, f)
                rel = os.path.relpath(p, copy)
                q = os.path.join(real, rel)
                if not os.path.exists(q) or not filecmp.cmp(p, q, shallow=False):
                    diffs.append(rel)
        for d in diffs:
            print("differs:", d)
        print(f"{len(diffs)} differing file(s)")
        return 1 if diffs else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", choices=GROUPS)
    ap.add_argument("--atlas", choices=ATLASES)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    if a.check:
        sys.exit(check(a.only, a.atlas))
    run(a.only, a.atlas)


if __name__ == "__main__":
    main()
