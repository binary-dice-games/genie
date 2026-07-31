// MIT License © 2026 Binary Dice Games
//
// C++ binding port of tests/c_abi/smoke_test.c: create an in-process genie
// session, build a small scene through scene_manager, save/reload it from
// disk, and walk/mutate the reloaded tree -- using genie_cpp's ergonomic
// wrapper instead of raw genie_client_c.h calls. Deliberately mirrors the C
// smoke test step-by-step so the two stay easy to compare.
#include <genie_cpp/genie.hpp>

#include <cstdio>
#include <cstdlib>

namespace genie = bdg::genie::binding;
using namespace bdg::genie::binding;  // for the "_key" literal operator

#define CHECK(cond, msg)                                                 \
  do {                                                                   \
    if (!(cond)) {                                                       \
      std::fprintf(stderr, "FAILED: %s (line %d)\n", msg, __LINE__);     \
      std::exit(1);                                                      \
    }                                                                    \
  } while (0)

int main() {
  genie::session s;

  // ── Build a scene through scene_manager's generic bison methods ──────
  genie::object scene_mgr = s.find_manager("scene_manager");

  genie::value create_params;
  create_params["name"_key] = std::string{"Fixture"};
  genie::value create_result = scene_mgr.call("create"_key, create_params);
  auto scene = create_result.get_object("scene"_key);
  CHECK(scene.has_value(), "create result has a scene");

  // A layer "L" holding one object "Hero", built directly via
  // value::instantiate() (plain, untracked object creation) and attached
  // via Layer's/Scene's own registered bison methods.
  genie::value layer = genie::value::instantiate("genie"_key, "Layer"_key);

  genie::value hero = genie::value::instantiate("genie"_key, "Object"_key);
  hero.set_string("name"_key, "Hero");
  genie::key_t hero_id = "hero"_key;
  hero.set_key("id"_key, hero_id);

  genie::value add_object_params;
  add_object_params["name"_key] = std::string{"Hero"};
  add_object_params.set_object("object"_key, hero);
  layer.call("add_object"_key, add_object_params);

  genie::value add_layer_params;
  add_layer_params["name"_key] = std::string{"L"};
  add_layer_params.set_object("layer"_key, layer);
  scene->call("add_layer"_key, add_layer_params);

  scene->call("reindex_objects"_key);

  // ── Save, unload, reload from disk -- a real persistence round trip ──
  s.save_scene("Fixture", "scene_smoke_fixture.bin");
  s.unload_scene("Fixture");

  auto unloaded = s.find_scene("Fixture");
  CHECK(!unloaded.has_value(), "unloaded scene is no longer findable");

  genie::value reloaded = s.load_scene("scene_smoke_fixture.bin", "Fixture2");

  // ── Walk the reloaded tree by name: layers -> "L" -> objects -> "Hero" ──
  auto layers = reloaded.get_object("layers"_key);
  CHECK(layers.has_value(), "get layers");
  auto layer_l = layers->get_object("L"_key);
  CHECK(layer_l.has_value(), "get layer L");
  auto objects = layer_l->get_object("objects"_key);
  CHECK(objects.has_value(), "get objects");
  auto found_hero = objects->get_object("Hero"_key);
  CHECK(found_hero.has_value(), "find Hero by name");

  // ── Read fields ────────────────────────────────────────────────────
  CHECK(found_hero->get_string("name"_key) == "Hero", "Hero name round-tripped");
  CHECK(found_hero->get_key("id"_key) == hero_id, "Hero id round-tripped");

  // genie::find_object() (id-based, O(1) index lookup) resolves to the same object.
  auto found_by_id = genie::find_object(reloaded, hero_id);
  CHECK(found_by_id.has_value() && found_by_id->get_string("name"_key) == "Hero",
        "find_object result is Hero");

  // ── Write a field, call a mutating method, confirm its effect ────────
  genie::value sidekick = genie::value::instantiate("genie"_key, "Object"_key);
  sidekick.set_string("name"_key, "Sidekick");
  genie::key_t sidekick_id = "sidekick"_key;
  sidekick.set_key("id"_key, sidekick_id);

  genie::value add_child_params;
  add_child_params["name"_key] = std::string{"Sidekick"};
  add_child_params.set_object("child"_key, sidekick);
  found_hero->call("add_child"_key, add_child_params);

  // add_child()'s structural effect is not yet queryable by id until the
  // scene's index is rebuilt.
  CHECK(!genie::find_object(reloaded, sidekick_id).has_value(),
        "sidekick not yet indexed before reindex_objects");

  reloaded.call("reindex_objects"_key);

  auto found_sidekick = genie::find_object(reloaded, sidekick_id);
  CHECK(found_sidekick.has_value() && found_sidekick->get_string("name"_key) == "Sidekick",
        "sidekick indexed after reindex_objects, with the right name");

  std::printf("genie C++ binding smoke test: all checks passed\n");
  return 0;
}
