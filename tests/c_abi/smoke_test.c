/* MIT License © 2026 Binary Dice Games */
/**
 * @file smoke_test.c
 * @brief C ABI smoke test for genie_client_dll
 *        (spec/18_architecture_migration/PLAN.md step 12).
 *
 * Deliberately plain C, linking only against the built genie_client_dll
 * shared library and its public headers (genie_client_c.h, bison_c.h,
 * rmi_c.h) -- no genie C++ headers -- proving the C ABI surface alone is
 * sufficient to build and drive real scene-graph content, not just compile.
 *
 * Round trip exercised, entirely through RMI handles: create an empty scene
 * through the session's scene_manager, build a small object tree on the
 * server with genie_instantiate() + genie_object_call() (linking objects by
 * passing genie_object_id()s), save it to disk, unload it, reload it under a
 * new name, then read/write/mutate the reloaded live tree -- confirming each
 * step's effect is observable through the same generic surface.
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

/* Calls method on obj with {name_field: name, ref_field: id-of(ref)}. */
static genie_error link(
    genie_object_handle obj,
    const char* method,
    const char* name_field,
    bison_hash name,
    const char* ref_field,
    genie_object_handle ref) {
  bison_handle params = bison_create(0);
  bison_set_key(params, bison_key(name_field), name);
  bison_set_key(params, bison_key(ref_field), genie_object_id(ref));
  genie_error rc = genie_object_call(obj, genie_key(method), params, NULL, -1);
  bison_release(params);
  return rc;
}

static genie_error call0(genie_object_handle obj, const char* method) {
  return genie_object_call(obj, genie_key(method), NULL, NULL, -1);
}

/* Instantiates a genie Object named `name` with its "id" set to `id`. */
static genie_object_handle
make_object(genie_handle g, const char* name, bison_hash id) {
  bison_handle params = bison_create(0);
  bison_set_string(params, bison_key("name"), name);
  genie_object_handle obj =
      genie_instantiate(g, genie_key("genie"), genie_key("Object"), params);
  bison_release(params);
  if (!obj)
    return NULL;
  bison_handle patch = bison_create(0);
  bison_set_key(patch, bison_key("id"), id);
  genie_object_set(obj, patch, -1);
  bison_release(patch);
  return obj;
}

/* Reads obj's "name" field (from a get() snapshot) into buf. */
static int read_name(genie_object_handle obj, char* buf, size_t size) {
  bison_handle snap = NULL;
  size_t len = 0;
  if (genie_object_get(obj, NULL, &snap, -1) != GENIE_OK)
    return 0;
  int ok =
      bison_get_string(snap, bison_key("name"), buf, size, &len) == BISON_OK;
  bison_release(snap);
  return ok;
}

int main(void) {
  genie_handle g = genie_create();
  CHECK(g != NULL, "genie_create");

  /* ── Build a scene on the server through RMI ─────────────────────────── */

  genie_object_handle scene_mgr = genie_find_manager(g, "scene_manager");
  CHECK(scene_mgr != NULL, "genie_find_manager(scene_manager)");

  bison_handle create_params = bison_create(0);
  bison_set_key(create_params, bison_key("name"), bison_key("Fixture"));
  bison_handle create_result = NULL;
  CHECK(genie_object_call(scene_mgr, genie_key("create"), create_params, &create_result, -1) == GENIE_OK,
        "scene_manager.create");
  bison_release(create_params);
  genie_object_handle scene =
      genie_object_ref(g, create_result, genie_key("scene"));
  bison_release(create_result);
  CHECK(scene != NULL, "create result references the new scene");

  genie_object_handle layer =
      genie_instantiate(g, genie_key("genie"), genie_key("Layer"), NULL);
  CHECK(layer != NULL, "genie_instantiate(Layer)");
  bison_hash hero_id = genie_key("hero");
  genie_object_handle hero = make_object(g, "Hero", hero_id);
  CHECK(hero != NULL, "genie_instantiate(Object)");

  CHECK(
      link(layer, "add_object", "name", bison_key("Hero"), "object", hero) ==
          GENIE_OK,
      "layer.add_object");
  CHECK(
      link(scene, "add_layer", "name", bison_key("L"), "layer", layer) ==
          GENIE_OK,
      "scene.add_layer");
  CHECK(call0(scene, "reindex_objects") == GENIE_OK, "scene.reindex_objects");
  /* The scene owns them now; releasing the handles only drops the references.
   */
  genie_object_release(hero);
  genie_object_release(layer);
  genie_object_release(scene);

  /* ── Save, unload, reload from disk -- a real persistence round trip ── */

  CHECK(genie_save_scene(g, "Fixture", "smoke_test_fixture.bin") == GENIE_OK, "genie_save_scene");
  CHECK(genie_unload_scene(g, "Fixture") == GENIE_OK, "genie_unload_scene");

  genie_object_handle reloaded = NULL;
  CHECK(genie_find_scene(g, "Fixture", &reloaded) == GENIE_OK && reloaded == NULL,
        "unloaded scene is no longer findable");

  CHECK(genie_load_scene(g, "smoke_test_fixture.bin", "Fixture2", &reloaded) == GENIE_OK && reloaded != NULL,
        "genie_load_scene");

  /* ── Walk a snapshot of the reloaded tree: layers -> "L" -> objects -> "Hero"
   * ── */

  bison_handle snap = NULL, layers = NULL, layer_l = NULL, objects = NULL,
               snap_hero = NULL;
  CHECK(
      genie_object_get(reloaded, NULL, &snap, -1) == GENIE_OK && snap != NULL,
      "get scene snapshot");
  CHECK(
      bison_get_object(snap, bison_key("layers"), &layers) == BISON_OK &&
          layers != NULL,
      "get layers");
  CHECK(bison_get_object(layers, bison_key("L"), &layer_l) == BISON_OK && layer_l != NULL, "get layer L");
  CHECK(bison_get_object(layer_l, bison_key("objects"), &objects) == BISON_OK && objects != NULL, "get objects");
  CHECK(
      bison_get_object(objects, bison_key("Hero"), &snap_hero) == BISON_OK &&
          snap_hero != NULL,
      "find Hero by name");
  bison_hash found_id = 0;
  CHECK(
      bison_get_key(snap_hero, bison_key("id"), &found_id) == BISON_OK &&
          found_id == hero_id,
      "Hero id round-tripped");
  bison_release(snap_hero);
  bison_release(objects);
  bison_release(layer_l);
  bison_release(layers);
  bison_release(snap);

  /* ── genie_find_object(): a handle to the live object ─────────────────── */

  char name_buf[32] = {0};
  genie_object_handle found_hero = NULL;
  CHECK(
      genie_find_object(g, reloaded, hero_id, &found_hero) == GENIE_OK &&
          found_hero != NULL,
      "genie_find_object(hero_id)");
  CHECK(
      read_name(found_hero, name_buf, sizeof name_buf) &&
          strcmp(name_buf, "Hero") == 0,
      "genie_find_object result is Hero");

  /* Writing through the handle changes the server's object. */
  bison_handle rename = bison_create(0);
  bison_set_string(rename, bison_key("name"), "Renamed");
  CHECK(genie_object_set(found_hero, rename, -1) == GENIE_OK, "rename Hero");
  bison_release(rename);
  genie_object_handle again = NULL;
  CHECK(
      genie_find_object(g, reloaded, hero_id, &again) == GENIE_OK &&
          again != NULL,
      "find Hero again");
  CHECK(
      read_name(again, name_buf, sizeof name_buf) &&
          strcmp(name_buf, "Renamed") == 0,
      "rename visible through a fresh handle");
  genie_object_release(again);

  /* ── Call a mutating method, confirm its effect ──────────────────────── */

  bison_hash sidekick_id = genie_key("sidekick");
  genie_object_handle sidekick = make_object(g, "Sidekick", sidekick_id);
  CHECK(sidekick != NULL, "genie_instantiate(Object) for sidekick");
  CHECK(
      link(found_hero, "add_child", "name", sidekick_id, "child", sidekick) ==
          GENIE_OK,
      "hero.add_child(sidekick)");
  genie_object_release(sidekick);

  /* add_child()'s structural effect is not yet queryable by id until the
   * scene's index is rebuilt -- confirm reindex_objects() is what makes it
   * so, not just that add_child() itself didn't fail. */
  genie_object_handle before_reindex = NULL;
  CHECK(
      genie_find_object(g, reloaded, sidekick_id, &before_reindex) ==
              GENIE_OK &&
          before_reindex == NULL,
      "sidekick not yet indexed before reindex_objects");
  CHECK(
      call0(reloaded, "reindex_objects") == GENIE_OK,
      "reloaded.reindex_objects");

  genie_object_handle found_sidekick = NULL;
  CHECK(
      genie_find_object(g, reloaded, sidekick_id, &found_sidekick) ==
              GENIE_OK &&
          found_sidekick != NULL,
      "sidekick indexed after reindex_objects");
  CHECK(
      read_name(found_sidekick, name_buf, sizeof name_buf) &&
          strcmp(name_buf, "Sidekick") == 0,
      "found sidekick has the right name");

  genie_object_release(found_sidekick);
  genie_object_release(found_hero);
  genie_object_release(reloaded);

  /* ── Error codes: saving an unknown/never-loaded name is GENIE_ERR_NOT_FOUND,
   * distinct from GENIE_ERR_EXCEPTION for a genuinely unexpected failure. ── */
  CHECK(genie_save_scene(g, "NeverLoaded", "irrelevant.bin") == GENIE_ERR_NOT_FOUND,
        "saving an unknown scene name is GENIE_ERR_NOT_FOUND");

  genie_object_release(scene_mgr);

  genie_destroy(g);

  printf("genie C ABI smoke test: all checks passed\n");
  return 0;
}
