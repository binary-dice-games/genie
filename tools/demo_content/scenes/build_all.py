"""Re-bootstrap every demo scene (overwrites editor changes to them -- see
genie_scene.py). Run from the repository root with the Python binding on
the path, as described in genie_scene.py."""
import importlib
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import genie_scene as gs  # noqa: E402

SCENES = ["hub", "sprites", "lighting", "particles", "animation", "physics", "triggers", "audio", "input",
          "navigation", "scripting", "prefabs", "camera", "text_ui", "video", "tilemap", "tilemap_platformer",
          "tilemap_iso", "tilemap_hex", "tilemap_shadows", "loading", "multiplayer", "persistence", "ui_draw_modes", "ui"]

if __name__ == "__main__":
    for name in sys.argv[1:] or SCENES:
        gs.build(name, importlib.import_module(name).build)
