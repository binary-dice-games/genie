"""Tests for genie.Session -- the genie Python binding.

Unlike wish's own Python binding tests (client-only, no standalone/in-process
mode on that ABI), constructing a genie.Session boots a full in-process
genie::standalone synchronously, so these tests exercise the binding
end-to-end against only genie_client_dll's C ABI -- the same surface a real
host application would use -- with no extra server fixture needed.

Build genie_client_dll first, then run from the repository root::

    cmake -B build
    cmake --build build --target genie_client_dll
    python -m pytest bindings/python/tests/test_session.py -v
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from bison import Dynamic
from bison import instantiate as bison_instantiate
from genie import GenieError, Session, find_object, key
from genie.session import _n


def _params(**fields) -> Dynamic:
    d = Dynamic()
    for k, v in fields.items():
        d[k] = v
    return d


class TestKeyHashing(unittest.TestCase):
    def test_key_matches_bison_key(self):
        from bison import key as bison_key

        self.assertEqual(key("scene_manager"), bison_key("scene_manager"))

    def test_key_deterministic(self):
        self.assertEqual(key("hello"), key("hello"))
        self.assertNotEqual(key("hello"), key("world"))

    def test_key_is_the_cached_bison_function(self):
        # genie.key is bison.dynamic.key itself (memoized via lru_cache) --
        # not a separate, uncached genie_key()/bison_key() FFI call per use
        # -- see genie/_native.py's module docstring.
        from bison.dynamic import key as bison_dynamic_key

        self.assertIs(key, bison_dynamic_key)

    def test_key_typed_fields_work_via_plain_bison_dynamic(self):
        # bison_set_key/get_key/add_field_key are core bison_c.h entry
        # points, not something genie's own binding has to add on top --
        # any bison.Dynamic instantiated through genie (e.g. via
        # bison.instantiate()) already has Dynamic.set_key()/item-access
        # fallback for free, once genie._native.get_lib() has bound the
        # shared library (see genie/_native.py's module docstring).
        with Session():  # ensures the shared library is loaded
            d = Dynamic()
            try:
                d.set_key("id", "hero")
                self.assertEqual(d["id"], key("hero"))
            finally:
                d.release()


class TestSessionLifecycle(unittest.TestCase):
    def test_create_and_destroy(self):
        s = Session()
        self.assertTrue(s._handle)
        s.destroy()
        self.assertFalse(s._handle)
        # Idempotent.
        s.destroy()

    def test_destroy_via_del_does_not_raise(self):
        s = Session()
        del s

    def test_last_error_empty_before_any_operation(self):
        with Session() as s:
            self.assertEqual(s.last_error(), "")

    def test_context_manager_destroys_on_exit(self):
        with Session() as s:
            pass
        self.assertFalse(s._handle)


class TestGenericObjectModel(unittest.TestCase):
    def test_find_manager_unknown_name_fails(self):
        with Session() as s:
            with self.assertRaises(GenieError) as ctx:
                s.find_manager("not_a_real_manager")
            self.assertEqual(ctx.exception.code, _n.GENIE_ERR_NOT_FOUND)

    def test_instantiate_unregistered_class_fails(self):
        with Session() as s:
            with self.assertRaises(GenieError) as ctx:
                s.instantiate("NotARealClass", "genie")
            self.assertEqual(ctx.exception.code, _n.GENIE_ERR_EXCEPTION)

    def test_find_manager_returns_same_singleton_each_time(self):
        with Session() as s:
            a = s.find_manager("scene_manager")
            b = s.find_manager("scene_manager")
            a.set({"__probe": 1})
            # Both handles are proxies onto the same underlying
            # session-scoped singleton instance, so a field set through one
            # is visible through the other.
            self.assertEqual(b.get()["__probe"], 1)


class TestSceneRoundTrip(unittest.TestCase):
    """Python port of tests/c_abi/smoke_test.c's scene round trip."""

    def test_build_save_reload_walk_mutate(self):
        with Session() as s:
            scene_mgr = s.find_manager("scene_manager")
            result = scene_mgr.call("create", {"name": "Fixture"})
            scene = result["scene"]
            self.assertIsNotNone(scene)

            layer = bison_instantiate("Layer", "genie")
            hero = bison_instantiate("Object", "genie")
            hero["name"] = "Hero"
            hero_id = key("hero")
            hero.set_key("id", hero_id)

            layer.call("add_object", _params(name="Hero", object=hero))
            scene.call("add_layer", _params(name="L", layer=layer))
            scene.call("reindex_objects")

            fixture_path = "genie_python_binding_test_fixture.bin"
            s.save_scene("Fixture", fixture_path)
            s.unload_scene("Fixture")
            self.assertIsNone(s.find_scene("Fixture"))

            reloaded = s.load_scene(fixture_path, "Fixture2")

            found_hero = reloaded["layers"]["L"]["objects"]["Hero"]
            self.assertEqual(found_hero["name"], "Hero")
            self.assertEqual(found_hero["id"], hero_id)

            found_by_id = find_object(reloaded, hero_id)
            self.assertIsNotNone(found_by_id)
            self.assertEqual(found_by_id["name"], "Hero")

    def test_save_unknown_scene_name_is_not_found(self):
        with Session() as s:
            s.find_manager("scene_manager")  # ensure the session is fully up
            with self.assertRaises(GenieError) as ctx:
                s.save_scene("NeverLoaded", "irrelevant.bin")
            self.assertEqual(ctx.exception.code, _n.GENIE_ERR_NOT_FOUND)

    def test_find_object_before_reindex_is_none(self):
        with Session() as s:
            result = s.find_manager("scene_manager").call("create", {"name": "ReindexFixture"})
            scene = result["scene"]

            obj = bison_instantiate("Object", "genie")
            obj["name"] = "Solo"
            obj_id = key("solo")
            obj.set_key("id", obj_id)

            layer = bison_instantiate("Layer", "genie")
            layer.call("add_object", _params(name="Solo", object=obj))
            scene.call("add_layer", _params(name="L", layer=layer))

            # Not yet indexed -- reindex_objects() hasn't run.
            self.assertIsNone(find_object(scene, obj_id))

            scene.call("reindex_objects")
            found = find_object(scene, obj_id)
            self.assertIsNotNone(found)
            self.assertEqual(found["name"], "Solo")


if __name__ == "__main__":
    unittest.main()
