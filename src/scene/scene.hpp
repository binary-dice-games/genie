// MIT License © 2026 Binary Dice Games
/**
 * @file scene.hpp
 * @brief genie::scene -- the top-level scene graph root, registered as
 *        "Scene" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/scene_grid.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/layer.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>

namespace bdg::genie {

class scene;
using scene_ptr = std::shared_ptr<scene>;

/**
 * @brief The top-level scene graph root: a named, depth-ordered collection
 * of `layer`s.
 *
 * Fields (registered by `register_scene()`):
 *  - `"layers"` (`dynamic_ptr`) -- named collection of `layer`s, same
 *    collection pattern as `object::"children"`.
 *  - `"name"` (`std::string`) -- for lookup/debugging.
 *  - `"physics_plane"` (`key_t`, `"Floor"` or `"Vertical"`) and
 *    `"cell_size"` (`float`, default `32.0`; `"isometric_cell_width"`, `int32`,
 *    sets it from the width of an isometric diamond): every scene is the 3D scene
 *    grid (spec/56_scene_grid/DESIGN.md 3.1, 3.6).
 *  - `"nav_grid_cell_size"` (`float`, default `32.0`),
 *    `"nav_jump_height"`/`"nav_jump_distance"` (`float`, default `0.0`,
 *    vertical plane only), `"nav_agent_radius"` (`float`, default `0.0`),
 *    `"nav_bounds_margin"` (`float`, default `64.0`) -- persisted
 *    `nav_manager::bake()` parameters (spec/17_navigation/DESIGN.md), so a
 *    saved scene remembers what grid config last baked it (e.g. for the navmesh
 *    editor window to re-populate its controls from and re-bake identically)
 *    even though the baked grid itself is never serialized -- see
 *    `nav_bake_params_from_scene()`.
 */
class scene : public bison::cloneable_dynamic<scene> {
 public:
  explicit scene(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
  /// @brief Layers kept alive elsewhere (undo history) forget this scene.
  ~scene() override;

  /// @brief A scene played in the vertical (x, z) plane
  ///        (spec/55_side_view/DESIGN.md 2.2); else the floor (x, y) plane.
  bool vertical_physics() const {
    return get_as<bison::key_t>(bison::key_t{"physics_plane"}, bison::key_t{"Floor"}) == bison::key_t{"Vertical"};
  }
  /// @brief `"cell_size"`: the edge of the scene grid's cubic cell, in
  ///        world units (32 when not positive). A level is one cell tall
  ///        (spec/56_scene_grid/DESIGN.md 3.1). With `isometric_cell_width()`
  ///        set it follows from that instead.
  float cell_size() const {
    if (const int32_t width = isometric_cell_width(); width > 0)
      return static_cast<float>(width) * view_2d::kDiagonal;
    const float h = get_as<float>(bison::key_t{"cell_size"}, 32.0f);
    return h > 0.0f ? h : 32.0f;
  }

  /**
   * @brief `"isometric_cell_width"`: how wide one cell's diamond is in an
   *        isometric view, in world units (pixels at zoom 1), or 0 when
   *        `"cell_size"` counts. Rounded to a multiple of 4, so that cell
   *        corners are whole pixels apart (spec/75_buildings/DESIGN.md 3.6).
   */
  int32_t isometric_cell_width() const {
    const int32_t width = get_as<int32_t>(bison::key_t{"isometric_cell_width"}, 0);
    return width > 0 ? std::max((width + 2) / 4 * 4, 4) : 0;
  }

  /// @brief `"gravity"`, in world units per second squared, not negative: of
  ///        every rigid body of a vertical scene (spec/55_side_view/DESIGN.md
  ///        2.2), or how fast a floor agent falling off a ledge accelerates
  ///        (spec/54_tilemap_levels/DESIGN.md 3.2), where 0 drops it at once.
  float gravity() const { return std::max(get_as<float>(bison::key_t{"gravity"}, 980.0f), 0.0f); }

  /**
   * @brief @p obj's depth coordinate (spec/56_scene_grid/DESIGN.md 3.3): the
   *        world coordinate across the physics plane -- its height
   *        (`height_of()`, the sum of `z` up its parents) in the floor plane, its depth (`y`) in
   *        the vertical plane. Requires linked parents.
   */
  float depth_coordinate(const object& obj) const;

  /**
   * @brief The slice (level, or depth row in a vertical-plane scene) of
   *        @p obj: `grid_index(depth_coordinate(obj), cell_size())`. The one
   *        rule physics, navigation, culling, lighting and occluders use to
   *        place an object (spec/56_scene_grid/DESIGN.md 3.3).
   */
  int32_t slice_of(const object& obj) const;

  /// @brief The slice holding depth coordinate @p coord (world units).
  int32_t slice_at(float coord) const { return grid_index(coord, cell_size()); }

  /// @brief The grid cell holding world point (@p x, @p y, @p z).
  grid_cell cell_of(float x, float y, float z) const {
    const float c = cell_size();
    return {grid_index(x, c), grid_index(y, c), grid_index(z, c)};
  }

  /// @brief Attach or replace a named layer.
  void add_layer(bison::key_t name, bison::dynamic_ptr child_layer);

  /// @brief Remove the named layer, if present. It forgets this scene, as a
  ///        layer kept alive elsewhere (undo history) must.
  void remove_layer(bison::key_t name);

  /// @brief What to make the key of a new layer called @p name of: the name,
  ///        or it with a number while a layer that was renamed still has that
  ///        key. `add_layer()` with a key in use would replace that layer.
  std::string free_layer_key(const std::string& name) const;

  /**
   * @brief Rebuild the render-order cache from each layer's `"order"`
   * field.
   *
   * Mirrors `wish::ui_element::refresh_children_order()` (see its doc
   * comment for the exact algorithm) applied to `"layers"`/`layer::"order"`
   * instead of `ui_element::"children"`/`"order"` -- `layer` isn't a
   * `ui_element`, so this is a from-scratch copy of the same caching
   * pattern rather than a call into wish's implementation (which is
   * hardcoded to `dynamic_cast<ui_element*>`; see
   * spec/04_scene_graph/DESIGN.md's "Core types" section).
   *
   * Called automatically after `add_layer()`; call again after mutating any
   * layer's `"order"` field at runtime.
   */
  void refresh_layers_order();

  /**
   * @brief Iterate layers back-to-front in render order.
   *
   * Uses the cache built by `refresh_layers_order()` when available; falls
   * back to hash-sorted map order otherwise.
   *
   * @param fn  Called as `fn(key, layer)` for each layer in render order.
   */
  void for_each_layer_ordered(const std::function<void(bison::key_t, layer&)>& fn) const;

  /**
   * @brief Packages linked to this scene (`"packages"`, an indexed array of
   *        names; spec/36_asset_packages section 3.4). Together with the
   *        scene's own package and the startup package they are the only
   *        packages the scene may use.
   */
  std::vector<std::string> packages() const;
  /// @brief Replace the linked packages (duplicates and empty names dropped).
  void set_packages(const std::vector<std::string>& names);

  /**
   * @brief Visit every currently-attached instance of `Comp` across every
   * *visible* layer, in render order -- the direct replacement for the
   * `for_each_layer_ordered()` + `layer::for_each_descendant()` +
   * `object::find_component()` + `dynamic_cast` pattern every per-frame
   * manager (physics, audio, particle, animation, video, navigation) used
   * to hand-roll (spec/04_scene_graph/DESIGN.md's "Component index" section).
   * Delegates to each visible layer's own `layer::for_each_component()`, so
   * results and iteration order are identical to what the old hand-rolled walk
   * produced -- just computed over each layer's pre-filtered index instead of
   * its whole object subtree.
   *
   * @tparam Comp  Concrete `component` subclass to visit.
   * @param class_key  The component's registered class key (e.g.
   *        `"RigidbodyComponent"_key`).
   * @param fn  Called as `fn(layer&, object&, Comp&)` for each match. A
   *        caller that doesn't need the owning `layer&` can ignore it.
   */
  template <typename Comp>
  void for_each_component(bison::key_t class_key, const std::function<void(layer&, object&, Comp&)>& fn) const {
    using namespace bdg::bison;
    for_each_layer_ordered([&](bison::key_t, layer& lyr) {
      if (!lyr.visible())
        return;
      lyr.for_each_component<Comp>(class_key, [&](object& obj, Comp& comp) { fn(lyr, obj, comp); });
    });
  }

  /**
   * @brief A value that changes whenever the components
   *        `for_each_component()` visits may have changed: any layer's
   *        `layer::component_generation()`, the layer set or order, or a
   *        layer's visibility (spec/59_main_loop_performance/DESIGN.md
   *        section 3.1). O(layers). Equal values mean a list built from
   *        `for_each_component()` is still current.
   */
  std::uint64_t component_generation() const;

  /**
   * @brief Serialize this scene tree to a binary file, preserving every
   *        node's concrete C++ type on a later `load()`.
   *
   * Uses `bison::stream_serializer` (self-describing mode, matching
   * `dynamic::serialize()`'s default) writing to a binary `std::ofstream`.
   * @param path          Resource-relative destination path, sandboxed the
   *                      same way `wish::file_service::resolve_path()`
   *                      sandboxes every other session file.
   * @param resource_dir  Session sandbox directory @p path is resolved
   *                      against.
   * @throws std::runtime_error if @p path escapes @p resource_dir, or if
   *         the file cannot be opened for writing.
   */
  void save(const std::string& path, const std::filesystem::path& resource_dir) const;

  /**
   * @brief Deserialize a scene tree previously written by `save()`.
   *
   * Uses `bison::dynamic::deserialize_instance()` so every node (down to
   * component instances nested in `object::"components"`) comes back as its
   * registered concrete C++ subtype, not a plain `bison::dynamic`. Calls
   * `link_parents()` (see `object.hpp`) on every object subtree reachable
   * from the loaded scene before returning, so `object::world_transform()`
   * works immediately on the result.
   * @param path          Resource-relative source path, sandboxed like
   *                      `save()`.
   * @param resource_dir  Session sandbox directory @p path is resolved
   *                      against.
   * @throws std::runtime_error if @p path escapes @p resource_dir, the file
   *         cannot be opened, the file is truncated/corrupted, or the root
   *         object deserializes to something other than a `scene`.
   */
  static scene_ptr load(const std::string& path, const std::filesystem::path& resource_dir);

  /**
   * @brief Rebuild the `"id"` -> `object*` lookup index (`find_object()`) by
   * walking every layer's full object subtree.
   *
   * Call after any structural change to this scene's object tree (an object
   * created, removed, or moved to a different parent) -- cheap relative to
   * how rarely structure changes versus how often `find_object()` is
   * expected to be called (every frame, potentially, from gameplay scripts
   * or the editor). Called once automatically by `load()`, after
   * `link_objects()`, so a freshly loaded scene is immediately queryable.
   */
  void reindex_objects();

  /// @brief reindex_objects(), only when the object tree may have changed
  ///        since the index was last known right. O(layers) otherwise. Call
  ///        between changes, never between a layer's remove_subtree() and the
  ///        erase that follows it.
  void ensure_object_index() {
    if (!object_index_current())
      reindex_objects();
  }
  /// @brief Whether the index matches component_generation().
  bool object_index_current() const {
    return indexed_generation_ == component_generation();
  }
  /// @brief For `layer`, after keeping the index right through a change.
  void mark_object_index_current() {
    indexed_generation_ = component_generation();
  }
  /// @brief How often reindex_objects() ran; for tests.
  std::uint64_t debug_index_rebuilds() const {
    return index_rebuilds_;
  }

  /// @brief What `sync_changed_image_pivots()` last saw, to notice an atlas
  ///        that loaded or a language that changed.
  struct sprite_sync_stamp {
    std::uint64_t atlas = 0;
    std::uint64_t language = 0;
  };
  sprite_sync_stamp& sprite_sync_seen() {
    return sprite_sync_seen_;
  }

  /// @brief Adds the ids of @p root and its descendants to the
  ///        `find_object()` index: the O(subtree) counterpart of
  ///        `reindex_objects()` for one attached subtree (a spawn, a network
  ///        placement). An id already indexed now names this subtree's
  ///        object.
  void index_subtree(object& root);

  /// @brief Removes the ids of @p root and its descendants from the
  ///        `find_object()` index, each only while it still names that
  ///        object. Call when detaching the subtree.
  void unindex_subtree(object& root);

  /**
   * @brief O(1) lookup of a previously-`reindex_objects()`-indexed object by
   * its stable `"id"` field (see `object::"id"`'s doc comment).
   *
   * This is the addressing mechanism for anything outside the scene graph
   * itself that needs to reference "that specific object" across frames --
   * the editor's undo/redo commands, and (by the same API) gameplay scripts
   * -- since an object's position in nested `"children"` collections is not
   * stable across a reparent, but its `"id"` is.
   *
   * @param id  Value of the target object's `"id"` field.
   * @return The object, or `nullptr` if @p id is unknown (never indexed, or
   *         removed since the last `reindex_objects()` call).
   */
  object* find_object(bison::key_t id) const;

  /// @brief Resource-relative path `load()` read this scene from; empty for
  ///        a scene built in code. Not serialized (spec/39_networking:
  ///        a network host tells joiners which file to load).
  const std::string& source_path() const { return source_path_; }
  void set_source_path(std::string path) { source_path_ = std::move(path); }

  /// @brief A number no other scene of this process has or had: the key for
  ///        state kept about a scene elsewhere (its address can be reused).
  std::uint64_t serial() const { return serial_; }

 private:
  std::unordered_map<bison::key_t, object*, bison::key_t, bison::key_t> object_index_;
  std::uint64_t indexed_generation_ = 0;
  std::uint64_t index_rebuilds_ = 0;
  sprite_sync_stamp sprite_sync_seen_;
  std::string source_path_;
  const std::uint64_t serial_ = next_serial();
  static std::uint64_t next_serial();
};

/**
 * @brief Register `scene` as `"Scene"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_scene();

} // namespace bdg::genie
