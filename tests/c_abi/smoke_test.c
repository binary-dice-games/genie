/* MIT License © 2026 Binary Dice Games */
/**
 * @file smoke_test.c
 * @brief C ABI smoke test for genie_client_dll (MIGRATION_PLAN.md step 12).
 *
 * Deliberately plain C, linking only against the built genie_client_dll
 * shared library and its public headers (genie_client_c.h, bison_c.h,
 * rmi_c.h) -- no genie C++ headers -- proving the C ABI surface alone is
 * sufficient to build and drive real scene-graph content, not just compile.
 *
 * Round trip exercised: create an empty scene through the session's
 * scene_manager, build a small object tree on it via generic bison_call(),
 * save it to disk, unload it, reload it back from disk under a new name,
 * then walk/read/write/mutate that reloaded tree -- confirming every step's
 * effect is actually observable through the same generic surface.
 */
#include "genie_client_c.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond, msg) \
  do { \
    if (!(cond)) { \
      fprintf(stderr, "FAILED: %s (line %d)\n", msg, __LINE__); \
      return 1; \
    } \
  } while (0)

int main(void) {
  genie_handle g = genie_create();
  CHECK(g != NULL, "genie_create");

  /* ── Build a scene through scene_manager's generic bison methods ────── */

  genie_object_handle scene_mgr = genie_find_manager(g, "scene_manager");
  CHECK(scene_mgr != NULL, "genie_find_manager(scene_manager)");

  bison_handle create_params = bison_create(0);
  bison_set_key(create_params, bison_key("name"), bison_key("Fixture"));
  bison_handle create_result = NULL;
  CHECK(genie_object_call(scene_mgr, genie_key("create"), create_params, &create_result, -1) == GENIE_OK,
        "scene_manager.create");
  bison_release(create_params);

  bison_handle scene = NULL;
  CHECK(bison_get_object(create_result, bison_key("scene"), &scene) == BISON_OK && scene != NULL,
        "create result has a scene");
  bison_release(create_result);

  /* One layer "L" holding one object "Hero", built directly via
   * bison_instantiate() (plain, untracked object creation -- the "Object"
   * class is registered by genie the same as any other, no genie-specific
   * ABI needed for this part) and attached via Layer's/Scene's own
   * registered bison methods. */
  bison_handle layer = bison_instantiate(genie_key("genie"), genie_key("Layer"));
  CHECK(layer != NULL, "bison_instantiate(Layer)");

  bison_handle hero = bison_instantiate(genie_key("genie"), genie_key("Object"));
  CHECK(hero != NULL, "bison_instantiate(Object)");
  CHECK(bison_set_string(hero, bison_key("name"), "Hero") == BISON_OK, "set hero name");
  bison_hash hero_id = genie_key("hero");
  CHECK(bison_set_key(hero, bison_key("id"), hero_id) == BISON_OK, "set hero id");

  bison_handle add_object_params = bison_create(0);
  bison_set_key(add_object_params, bison_key("name"), bison_key("Hero"));
  bison_set_object(add_object_params, bison_key("object"), hero);
  bison_handle add_object_result = NULL;
  CHECK(bison_call(layer, bison_key("add_object"), add_object_params, &add_object_result) == BISON_OK,
        "layer.add_object");
  bison_release(add_object_params);
  bison_release(add_object_result);
  bison_release(hero);

  bison_handle add_layer_params = bison_create(0);
  bison_set_key(add_layer_params, bison_key("name"), bison_key("L"));
  bison_set_object(add_layer_params, bison_key("layer"), layer);
  bison_handle add_layer_result = NULL;
  CHECK(bison_call(scene, bison_key("add_layer"), add_layer_params, &add_layer_result) == BISON_OK,
        "scene.add_layer");
  bison_release(add_layer_params);
  bison_release(add_layer_result);
  bison_release(layer);

  bison_handle reindex_params = bison_create(0);
  bison_handle reindex_result = NULL;
  CHECK(bison_call(scene, bison_key("reindex_objects"), reindex_params, &reindex_result) == BISON_OK,
        "scene.reindex_objects");
  bison_release(reindex_params);
  bison_release(reindex_result);
  bison_release(scene);

  /* ── Save, unload, reload from disk -- a real persistence round trip ── */

  CHECK(genie_save_scene(g, "Fixture", "smoke_test_fixture.bin") == GENIE_OK, "genie_save_scene");
  CHECK(genie_unload_scene(g, "Fixture") == GENIE_OK, "genie_unload_scene");

  bison_handle reloaded = NULL;
  CHECK(genie_find_scene(g, "Fixture", &reloaded) == GENIE_OK && reloaded == NULL,
        "unloaded scene is no longer findable");

  CHECK(genie_load_scene(g, "smoke_test_fixture.bin", "Fixture2", &reloaded) == GENIE_OK && reloaded != NULL,
        "genie_load_scene");

  /* ── Walk the reloaded tree by name: layers -> "L" -> objects -> "Hero" ── */

  bison_handle layers = NULL, layer_l = NULL, objects = NULL, found_hero = NULL;
  CHECK(bison_get_object(reloaded, bison_key("layers"), &layers) == BISON_OK && layers != NULL, "get layers");
  CHECK(bison_get_object(layers, bison_key("L"), &layer_l) == BISON_OK && layer_l != NULL, "get layer L");
  CHECK(bison_get_object(layer_l, bison_key("objects"), &objects) == BISON_OK && objects != NULL, "get objects");
  CHECK(bison_get_object(objects, bison_key("Hero"), &found_hero) == BISON_OK && found_hero != NULL,
        "find Hero by name");

  /* ── Read a field ─────────────────────────────────────────────────────── */

  char name_buf[32] = {0};
  size_t name_len = 0;
  CHECK(bison_get_string(found_hero, bison_key("name"), name_buf, sizeof name_buf, &name_len) == BISON_OK,
        "get Hero name");
  CHECK(strcmp(name_buf, "Hero") == 0, "Hero name round-tripped");

  bison_hash found_id = 0;
  CHECK(bison_get_key(found_hero, bison_key("id"), &found_id) == BISON_OK, "get Hero id");
  CHECK(found_id == hero_id, "Hero id round-tripped");

  /* genie_find_object() (id-based, O(1) index lookup) resolves to the same object. */
  bison_handle found_by_id = NULL;
  CHECK(genie_find_object(reloaded, hero_id, &found_by_id) == GENIE_OK && found_by_id != NULL,
        "genie_find_object(hero_id)");
  CHECK(bison_get_string(found_by_id, bison_key("name"), name_buf, sizeof name_buf, &name_len) == BISON_OK &&
            strcmp(name_buf, "Hero") == 0,
        "genie_find_object result is Hero");

  /* ── Write a field, call a mutating method, confirm its effect ───────── */

  bison_handle sidekick = bison_instantiate(genie_key("genie"), genie_key("Object"));
  CHECK(sidekick != NULL, "bison_instantiate(Object) for sidekick");
  CHECK(bison_set_string(sidekick, bison_key("name"), "Sidekick") == BISON_OK, "set sidekick name");
  bison_hash sidekick_id = genie_key("sidekick");
  CHECK(bison_set_key(sidekick, bison_key("id"), sidekick_id) == BISON_OK, "set sidekick id");

  bison_handle add_child_params = bison_create(0);
  bison_set_key(add_child_params, bison_key("name"), sidekick_id);
  bison_set_object(add_child_params, bison_key("child"), sidekick);
  bison_handle add_child_result = NULL;
  CHECK(bison_call(found_hero, bison_key("add_child"), add_child_params, &add_child_result) == BISON_OK,
        "hero.add_child(sidekick)");
  bison_release(add_child_params);
  bison_release(add_child_result);
  bison_release(sidekick);

  /* add_child()'s structural effect is not yet queryable by id until the
   * scene's index is rebuilt -- confirm reindex_objects() is what makes it
   * so, not just that add_child() itself didn't throw. */
  bison_handle before_reindex = NULL;
  genie_find_object(reloaded, sidekick_id, &before_reindex);
  CHECK(before_reindex == NULL, "sidekick not yet indexed before reindex_objects");

  bison_handle reindex2_params = bison_create(0);
  bison_handle reindex2_result = NULL;
  CHECK(bison_call(reloaded, bison_key("reindex_objects"), reindex2_params, &reindex2_result) == BISON_OK,
        "reloaded.reindex_objects");
  bison_release(reindex2_params);
  bison_release(reindex2_result);

  bison_handle found_sidekick = NULL;
  CHECK(genie_find_object(reloaded, sidekick_id, &found_sidekick) == GENIE_OK && found_sidekick != NULL,
        "sidekick indexed after reindex_objects");
  CHECK(bison_get_string(found_sidekick, bison_key("name"), name_buf, sizeof name_buf, &name_len) == BISON_OK &&
            strcmp(name_buf, "Sidekick") == 0,
        "found sidekick has the right name");

  bison_release(found_sidekick);
  bison_release(before_reindex);
  bison_release(found_by_id);
  bison_release(found_hero);
  bison_release(objects);
  bison_release(layer_l);
  bison_release(layers);
  bison_release(reloaded);

  /* ── Error codes: saving an unknown/never-loaded name is GENIE_ERR_NOT_FOUND,
   * distinct from GENIE_ERR_EXCEPTION for a genuinely unexpected failure. ── */
  CHECK(genie_save_scene(g, "NeverLoaded", "irrelevant.bin") == GENIE_ERR_NOT_FOUND,
        "saving an unknown scene name is GENIE_ERR_NOT_FOUND");

  genie_object_release(scene_mgr);

  genie_destroy(g);

  printf("genie C ABI smoke test: all checks passed\n");
  return 0;
}
