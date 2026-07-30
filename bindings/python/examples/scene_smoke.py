"""Python binding port of tests/c_abi/smoke_test.c: create an in-process
genie session, build a small scene through scene_manager, save/reload it
from disk, and walk/mutate the reloaded tree -- using the genie Python
binding instead of raw ctypes/C calls.

Build genie_client_dll first, then run from the repository root::

    cmake -B build
    cmake --build build --target genie_client_dll
    python bindings/python/examples/scene_smoke.py
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from bison import Dynamic
from bison import instantiate as bison_instantiate
from genie import Session, find_object, get_key_field, key, set_key_field


def _params(**fields) -> Dynamic:
    """Build a scratch ``bison.Dynamic`` param object -- unlike
    ``genie.GenieObject.call()`` (which accepts a plain dict, reusing
    ``bison.rmi``'s params-marshaling convention), ``bison.Dynamic.call()``
    only accepts a ``Dynamic``/``None``, so a plain `bison_call()` on a
    scene/layer/object handle needs one built explicitly."""
    d = Dynamic()
    for k, v in fields.items():
        d[k] = v
    return d


def main() -> None:
    with Session() as s:
        # ── Build a scene through scene_manager's generic bison methods ──
        scene_mgr = s.find_manager("scene_manager")
        result = scene_mgr.call("create", {"name": "Fixture"})
        scene = result["scene"]
        assert scene is not None, "create result has a scene"

        # A layer "L" holding one object "Hero". Layer/Object are registered
        # genie classes instantiated as plain, session-untracked
        # bison.Dynamic content (bison.instantiate), then attached via
        # Layer's/Scene's own registered bison methods.
        layer = bison_instantiate("Layer", "genie")
        hero = bison_instantiate("Object", "genie")
        hero["name"] = "Hero"
        hero_id = key("hero")
        set_key_field(hero, "id", hero_id)

        layer.call("add_object", _params(name="Hero", object=hero))
        scene.call("add_layer", _params(name="L", layer=layer))
        scene.call("reindex_objects")

        # ── Save, unload, reload from disk -- a real persistence round trip ──
        s.save_scene("Fixture", "scene_smoke_fixture.bin")
        s.unload_scene("Fixture")
        assert s.find_scene("Fixture") is None, "unloaded scene is no longer findable"

        reloaded = s.load_scene("scene_smoke_fixture.bin", "Fixture2")

        # ── Walk the reloaded tree by name: layers -> "L" -> objects -> "Hero" ──
        found_hero = reloaded["layers"]["L"]["objects"]["Hero"]
        assert found_hero["name"] == "Hero", "Hero name round-tripped"
        assert get_key_field(found_hero, "id") == hero_id, "Hero id round-tripped"

        # find_object() (id-based, O(1) index lookup) resolves to the same object.
        found_by_id = find_object(reloaded, hero_id)
        assert found_by_id is not None and found_by_id["name"] == "Hero", "find_object result is Hero"

        # ── Write a field, call a mutating method, confirm its effect ──
        sidekick = bison_instantiate("Object", "genie")
        sidekick["name"] = "Sidekick"
        sidekick_id = key("sidekick")
        set_key_field(sidekick, "id", sidekick_id)

        found_hero.call("add_child", _params(name="Sidekick", child=sidekick))

        # add_child()'s structural effect is not yet queryable by id until
        # the scene's index is rebuilt.
        assert find_object(reloaded, sidekick_id) is None, "sidekick not yet indexed before reindex_objects"

        reloaded.call("reindex_objects")

        found_sidekick = find_object(reloaded, sidekick_id)
        assert found_sidekick is not None and found_sidekick["name"] == "Sidekick", (
            "sidekick indexed after reindex_objects, with the right name"
        )

        print("genie Python binding smoke test: all checks passed")


if __name__ == "__main__":
    main()
