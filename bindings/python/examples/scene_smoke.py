"""Python binding port of tests/c_abi/smoke_test.c: start a genie session
(an in-process genie server driven over RMI), build a small scene on the
server, save/reload it from disk, and mutate the reloaded live tree -- using
the genie Python binding instead of raw ctypes/C calls.

Build genie_client_dll first, then run from the repository root::

    cmake -B build
    cmake --build build --target genie_client_dll
    python bindings/python/examples/scene_smoke.py
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from bison import Dynamic
from genie import Session, key


def make_object(s: Session, name: str, obj_id: int):
    """Instantiate a genie Object on the server with the given name and id
    ("id" is a key_t field, so it goes in a Dynamic patch via set_key)."""
    obj = s.instantiate("Object", params={"name": name})
    patch = Dynamic()
    patch.set_key("id", obj_id)
    obj.set(patch)
    patch.release()
    return obj


def main() -> None:
    with Session() as s:
        # ── Build a scene on the server through RMI ──
        scene_mgr = s.find_manager("scene_manager")
        scene = s.ref(scene_mgr.call("create", {"name": "Fixture"}), "scene")
        assert scene is not None, "create result references the new scene"

        # GenieObjects in a params dict are sent as object ids.
        layer = s.instantiate("Layer")
        hero_id = key("hero")
        hero = make_object(s, "Hero", hero_id)
        layer.call("add_object", {"name": "Hero", "object": hero})
        scene.call("add_layer", {"name": "L", "layer": layer})
        scene.call("reindex_objects")

        # ── Save, unload, reload from disk -- a real persistence round trip ──
        s.save_scene("Fixture", "scene_smoke_fixture.bin")
        s.unload_scene("Fixture")
        assert s.find_scene("Fixture") is None, "unloaded scene is no longer findable"
        reloaded = s.load_scene("scene_smoke_fixture.bin", "Fixture2")

        # ── Walk a snapshot of the reloaded tree by name ──
        snap_hero = reloaded.get()["layers"]["L"]["objects"]["Hero"]
        assert snap_hero["id"] == hero_id, "Hero id round-tripped"

        # ── find_object(): a handle to the live object ──
        found_hero = s.find_object(reloaded, hero_id)
        assert found_hero is not None and found_hero["name"] == "Hero", "find_object result is Hero"

        # ── Call a mutating method, confirm its effect ──
        sidekick_id = key("sidekick")
        sidekick = make_object(s, "Sidekick", sidekick_id)
        found_hero.call("add_child", {"name": "Sidekick", "child": sidekick})
        assert s.find_object(reloaded, sidekick_id) is None, "sidekick not yet indexed before reindex_objects"
        reloaded.call("reindex_objects")
        found_sidekick = s.find_object(reloaded, sidekick_id)
        assert found_sidekick is not None and found_sidekick["name"] == "Sidekick", "sidekick indexed"

    print("genie Python binding smoke test: all checks passed")


if __name__ == "__main__":
    main()
