// MIT License © 2026 Binary Dice Games
//
// C++ binding port of tests/c_abi/smoke_test.c: start a genie session (an
// in-process genie::server driven over RMI), build a small scene on the
// server, save/reload it from disk, and mutate the reloaded live tree --
// using genie_cpp's ergonomic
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

// {name_field: name, ref_field: target's object id} -- how an object is
// passed to a method over RMI.
static genie::value ref_params(
    genie::key_t name_field,
    genie::key_t name,
    genie::key_t ref_field,
    const genie::object& target) {
  genie::value p;
  p.set_key(name_field, name);
  p.set_key(ref_field, target.id());
  return p;
}

static genie::object
make_object(genie::session& s, const char* name, genie::key_t id) {
  genie::object obj = s.instantiate("Object"_key, "genie"_key);
  genie::value fields;
  fields.set_string("name"_key, name);
  fields.set_key("id"_key, id);
  obj.set(fields);
  return obj;
}

int main() {
  genie::session s;

  // ── Build a scene on the server through RMI ──────────────────────────
  genie::object scene_mgr = s.find_manager("scene_manager");

  genie::value create_params;
  create_params.set_key("name"_key, "Fixture"_key);
  auto scene = s.ref(scene_mgr.call("create"_key, create_params), "scene"_key);
  CHECK(scene.has_value(), "create result references the new scene");

  genie::object layer = s.instantiate("Layer"_key, "genie"_key);
  genie::key_t hero_id = "hero"_key;
  genie::object hero = make_object(s, "Hero", hero_id);
  layer.call(
      "add_object"_key, ref_params("name"_key, "Hero"_key, "object"_key, hero));
  scene->call(
      "add_layer"_key, ref_params("name"_key, "L"_key, "layer"_key, layer));
  scene->call("reindex_objects"_key);

  // ── Save, unload, reload from disk ───────────────────────────────────
  s.save_scene("Fixture", "scene_smoke_fixture.bin");
  s.unload_scene("Fixture");
  CHECK(
      !s.find_scene("Fixture").has_value(),
      "unloaded scene is no longer findable");
  genie::object reloaded = s.load_scene("scene_smoke_fixture.bin", "Fixture2");

  // ── Walk a snapshot of the reloaded tree by name ─────────────────────
  genie::value snap = reloaded.get();
  auto snap_hero = snap.get_object("layers"_key)
                       ->get_object("L"_key)
                       ->get_object("objects"_key)
                       ->get_object("Hero"_key);
  CHECK(
      snap_hero.has_value() && snap_hero->get_key("id"_key) == hero_id,
      "Hero id round-tripped");

  // ── find_object(): a handle to the live object ───────────────────────
  auto found_hero = s.find_object(reloaded, hero_id);
  CHECK(
      found_hero.has_value() &&
          found_hero->get().get_string("name"_key) == "Hero",
      "find_object result is Hero");

  // ── Call a mutating method, confirm its effect ───────────────────────
  genie::key_t sidekick_id = "sidekick"_key;
  genie::object sidekick = make_object(s, "Sidekick", sidekick_id);
  found_hero->call(
      "add_child"_key,
      ref_params("name"_key, sidekick_id, "child"_key, sidekick));
  CHECK(
      !s.find_object(reloaded, sidekick_id).has_value(),
      "sidekick not yet indexed before reindex_objects");
  reloaded.call("reindex_objects"_key);
  auto found_sidekick = s.find_object(reloaded, sidekick_id);
  CHECK(
      found_sidekick.has_value() &&
          found_sidekick->get().get_string("name"_key) == "Sidekick",
      "sidekick indexed after reindex_objects");

  std::printf("genie C++ binding smoke test: all checks passed\n");
  return 0;
}
