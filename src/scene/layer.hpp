// MIT License © 2026 Binary Dice Games
/**
 * @file layer.hpp
 * @brief genie::layer -- a depth-ordered group of objects, registered as
 *        "Layer" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sprite_item.hpp"
#include "src/scene/texture_filter_field.hpp"
#include "src/spatial/quad_tree.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class scene;

/// @brief One mesh-cell entry in a `layer`'s quad-tree culling index: cell
///        @p cell_index (row-major, see `sprite_component::local_cell_rect()`)
///        of the `sprite_component` attached to @p obj. @p obj is a
///        non-owning back-pointer, valid as long as the object is still
///        attached to this layer's tree.
struct mesh_cell_ref {
  static constexpr std::uint32_t kNoItem = 0xFFFFFFFFu;

  object* obj = nullptr;
  std::uint16_t cell_index = 0;
  /// Tile or chunk coordinates for tilemap entries (`kTilemapTileCell`,
  /// `kTilemapChunkCell` in `sort_order.hpp`); 0 otherwise.
  std::int16_t tile_x = 0;
  std::int16_t tile_y = 0;
  /// The surface of a `kTilemapWallCell` entry (`tile_face`, level).
  std::uint8_t face = 0;
  std::int16_t level = 0;
  /// A sprite cell's `layer::placement()`, valid until the layer is next indexed;
  /// `kNoItem` for every other cell.
  std::uint32_t item = kNoItem;
};

/**
 * @brief A depth-ordered group of `object`s within a `scene` (e.g. for
 * parallax layers).
 *
 * Fields (registered by `register_layer()`):
 *  - `"objects"` (`dynamic_ptr`) -- named collection of nested `object`s,
 *    same collection pattern as `object::"children"`. Layers themselves are
 *    depth-sorted via `"order"` at the `scene` level (see
 *    `scene::refresh_layers_order()`/`for_each_layer_ordered()`); objects
 *    within one layer are ordered by `"sort_mode"` below.
 *  - `"sort_mode"` (key: `"Index"`, `"YSort"`, `"Axis"`, default
 *    `"Index"`) -- how objects within the layer are ordered, by sorting
 *    group (spec/27_sprite_sorting/DESIGN.md section 4, `sort_order.hpp`).
 *  - `"sort_axis"` (`vec2`, default `{0, 1}`) -- the axis `"Axis"` mode
 *    sorts along; a larger projection is in front.
 *  - `"order"` (`int32_t`, default `0`) -- depth-sort key read by the
 *    owning `scene`; layers render back-to-front by ascending `"order"`.
 *  - `"visible"` (`bool`, default `true`) -- toggles rendering of the whole
 *    layer.
 *  - `"locked"` (`bool`, default `false`) -- editor-only lock: the editor
 *    refuses every edit to the layer and its objects while set.
 *  - `"camera_distance"` (`float`, default `1.0`) -- distance from the camera
 *    relative to the reference plane (spec/25_camera_parallax/DESIGN.md
 *    section 3.1): the layer is drawn scaled by `1 / camera_distance` around
 *    the camera centre, so it moves less (farther, `> 1`) or more (nearer,
 *    `< 1`) when the camera moves.
 *  - `"screen_space"` (`bool`, default `false`) -- the layer ignores the
 *    camera position (keeps its zoom) and `"camera_distance"`: a sky backdrop
 *    or HUD (DESIGN section 3.4).
 *  - `"texture_filter"` (`key_t`, default `"Inherit"`) -- how its images are
 *    sampled: `"Nearest"`, `"Linear"` or `"PixelArt"`; `"Inherit"` takes the
 *    project's `render.texture_filter`. A component's own setting wins
 *    (spec/73_texture_filtering/DESIGN.md).
 *  - `"haze"` (rgba, default transparent) -- the color everything in the layer
 *    is mixed towards, by its alpha: far scenery that fades into the sky and
 *    stays opaque (spec/25_camera_parallax/DESIGN.md section 3.5).
 *  - `"perspective"` (`bool`, default `true`) -- whether the active camera's
 *    ground perspective (spec/49_fake_perspective) tilts this layer. Off: the
 *    layer is drawn orthographically, e.g. a HUD or a backdrop. Screen-space
 *    layers are never tilted.
 *  - `"after_post_processing"` (`bool`, default `false`) -- a screen-space
 *    layer drawn over the finished post-processing (spec/34_post_processing
 *    DESIGN section 3.9).
 *
 * A `layer` also owns a `quad_tree<mesh_cell_ref>` spatial index over
 * every mesh cell in its object subtree (spec/07_rendering/DESIGN.md's
 * "Quad-tree culling" section), keyed by world-space AABB -- one entry per mesh
 * cell, not per object. It is a plain (non-serialized, non-`userdata`) C++
 * member, not stored in `userdata`: `cloneable_dynamic<layer>::clone_ptr()`'s
 * inherited `clone_into()` only touches `dynamic`'s own state, so a cloned
 * `layer`'s quad tree starts out empty/unbuilt like any freshly-constructed
 * `layer` and rebuilds itself from the clone's own (independently cloned)
 * objects on first query -- no explicit `clone_ptr()` override needed, and no
 * shared-tree aliasing hazard between the original and the clone.
 *
 * A `layer` similarly owns a per-component-class index
 * (spec/04_scene_graph/DESIGN.md's "Component index" section), letting
 * `for_each_component()` find every attached instance of a component class
 * directly instead of a caller walking `for_each_descendant()` and calling
 * `find_component()` on every object. Same clone-safety reasoning as the quad
 * tree above: a plain, non-`userdata` C++ member that starts unbuilt and lazily
 * rebuilds.
 */
class layer : public bison::cloneable_dynamic<layer> {
 public:
  explicit layer(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /// @brief The scene this layer was last added to or iterated by (never
  ///        serialized; null until then). Tilemaps read the scene grid
  ///        through it (spec/56_scene_grid/DESIGN.md 3.4).
  const scene* owning_scene() const { return owning_scene_; }
  /// @brief Set by `scene::add_layer()` and `scene::for_each_layer_ordered()`.
  void set_owning_scene(const scene* sc) const { owning_scene_ = sc; }

  /// @brief Cached `get_as<bool>("visible"_key, true)`. Every render pass
  ///        (forward, deferred, picking, text/particle overlays) and
  ///        `nav_manager::bake()` check this once per layer per frame --
  ///        see `component.hpp`'s "Hot field pointer cache" section.
  bool visible() const { return cached_field_or<bool>(*this, visible_field_, bison::key_t{"visible"}, true); }

  /// @brief Cached `"locked"` (default `false`): the editor refuses every
  ///        edit to this layer and its objects (spec/09_editor/DESIGN.md
  ///        section 3, "Layer visibility and lock"). Read per layer per
  ///        frame by viewport picking and the gizmo.
  bool locked() const { return cached_field_or<bool>(*this, locked_field_, bison::key_t{"locked"}, false); }

  /// @brief Smallest distance `camera_distance()` returns.
  static constexpr float kMinCameraDistance = 0.01f;

  /// @brief `"camera_distance"` clamped to `[kMinCameraDistance, FLT_MAX]`;
  ///        NaN reads as `1`. Never makes `parallax_scale()` infinite or NaN.
  ///        Cached like `visible()`: read once per layer per frame.
  float camera_distance() const;

  /// @brief `"perspective"` (default `true`): the camera's ground
  ///        perspective applies to this layer (`layer_view()`).
  bool perspective_enabled() const {
    return cached_field_or<bool>(*this, perspective_field_, bison::key_t{"perspective"}, true);
  }
  /// @brief Cached `"texture_filter"`: how the images of the layer's objects
  ///        are sampled unless their components say; none (`"Inherit"`): as the project.
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(*this, texture_filter_field_);
  }
  /// @brief Cached `"haze"`, each channel in 0..1: the color the layer is
  ///        mixed towards, by its alpha.
  color4 haze() const;

  /// @brief Cached `"screen_space"` (default `false`).
  bool screen_space() const {
    return cached_field_or<bool>(*this, screen_space_field_, bison::key_t{"screen_space"}, false);
  }

  /// @brief `"backdrop"` (default `false`): planar coordinates in either view
  ///        pitch (spec/55_side_view).
  bool backdrop() const { return get_as<bool>(bison::key_t{"backdrop"}, false); }

  /// @brief Whether this layer is drawn after the camera's post-processing:
  ///        `"after_post_processing"` on a screen-space layer
  ///        (spec/34_post_processing/DESIGN.md section 3.9); the flag is
  ///        ignored on world layers.
  bool after_post_processing() const {
    return screen_space() && get_as<bool>(bison::key_t{"after_post_processing"}, false);
  }

  /// @brief `1 / camera_distance()`, or `1` for a screen-space layer.
  float parallax_scale() const { return screen_space() ? 1.0f : 1.0f / camera_distance(); }

  /// @brief `"sort_mode"` as a key (`"Index"`, `"YSort"` or `"Axis"`;
  ///        default `"Index"`), cached. See `sort_order.hpp`'s
  ///        `layer_sort_mode()` for the parsed enum.
  bison::key_t sort_mode_key() const {
    return cached_field_or<bison::key_t>(*this, sort_mode_field_, bison::key_t{"sort_mode"}, bison::key_t{"Index"});
  }

  /// @brief `"sort_axis"` normalized; a zero, non-finite or malformed value
  ///        reads as `{0, 1}`.
  vec2 sort_axis() const;

  /// @brief Where layer point @p point appears on the reference plane for a
  ///        camera at @p camera: `camera + (point - camera) * s`, or
  ///        `camera + point` for a screen-space layer.
  vec2 layer_to_view(vec2 point, vec2 camera) const;

  /// @brief Inverse of `layer_to_view()`.
  vec2 view_to_layer(vec2 point, vec2 camera) const;

  /// @brief Attach or replace a named top-level object. Links only the new
  ///        subtree (parents and this layer as its owner) and adds it to a
  ///        built component index (`attach_subtree()`); a replaced object
  ///        is forgotten first (`remove_subtree()`). O(subtree), not
  ///        O(layer) (spec/59_main_loop_performance/DESIGN.md section 3.4).
  ///        A subtree that was linked to a layer before (a move, a re-add)
  ///        invalidates the component index instead, as every attach did.
  ///        Does not relink other objects or mark the new object's cells
  ///        dirty: callers do.
  void add_object(bison::key_t name, bison::dynamic_ptr obj);

  /// @brief Records @p root's subtree, already linked under this layer, as
  ///        attached: its components join a built component index. The
  ///        subtree must not be in the index already (a fresh object);
  ///        (appended, so they come after the existing entries until the
  ///        next full rebuild) and the component generation moves. The
  ///        attach counterpart of `remove_subtree()`. Called by
  ///        `add_object()` and `object::add_child()`.
  void attach_subtree(object& root);

  /// @brief Whether the component index is built (false until the first
  ///        `for_each_component()` and after every invalidation). For
  ///        tests of the incremental attach and detach paths.
  bool component_index_built() const { return component_index_built_; }

  /// @brief False for a layer that holds no objects (`sketch_layer`);
  ///        `add_object()` then throws `std::logic_error`.
  virtual bool accepts_objects() const { return true; }

  /// @brief (Re)links every top-level object in `"objects"` (and, via
  ///        `link_parents()`, its full descendant subtree) so each object
  ///        knows this layer as its owning layer -- required before
  ///        `pose_component`'s setters can find this layer to mark cells
  ///        dirty. O(layer): for bulk loads and raw collection writes
  ///        (e.g. after `scene::load()` deserializes objects directly into
  ///        the `"objects"` field); `add_object()` links only its subtree.
  void link_objects();

  /// @brief Marks @p obj's own mesh cells, plus every descendant's in its
  ///        `"children"` subtree, dirty for the next `rebuild_quad_tree()`/
  ///        `query()` call (the dirty-propagation rule in
  ///        spec/07_rendering/DESIGN.md's "Quad-tree culling" section: a moved
  ///        object's world transform change also invalidates every descendant's
  ///        world AABB). Called by `pose_component`'s dedicated setters, not by
  ///        plain field writes.
  void mark_dirty(object& obj);

  /// @brief Marks only chunks @p chunks of tilemap object @p obj dirty: the
  ///        next `rebuild_quad_tree()` swaps their entries alone instead of
  ///        re-inserting every chunk of the map (a tile edit on a large map).
  ///        Falls back to re-inserting the whole map when its structure's
  ///        height changed, which grows every chunk's entry.
  void mark_tilemap_chunks_dirty(object& obj, const std::vector<tile_coord>& chunks);

  /// @brief Incrementally reinserts every dirty mesh cell (accumulated via
  ///        `mark_dirty()`) at its current world AABB, or -- on the very
  ///        first call for this `layer` -- walks the whole object subtree
  ///        and builds the index from scratch. A no-op if nothing is dirty
  ///        and the tree has already been built at least once. Called
  ///        automatically by `query()`; exposed separately for tests.
  void rebuild_quad_tree();

  /// @brief Evicts @p obj's own mesh cells, plus every descendant's, from
  ///        this layer's quad-tree culling index -- with no reinsert. The
  ///        removal counterpart to `mark_dirty()`/`rebuild_quad_tree()`'s
  ///        reinsert-only dirty loop, which was designed only for "object
  ///        moved," never "object removed." Call this *before* erasing
  ///        @p obj from its parent's `"children"`/this layer's `"objects"`
  ///        collection, so `query()` never returns a dangling
  ///        `mesh_cell_ref::obj` afterward.
  void remove_subtree(object& obj);

  /// @brief Overlapping mesh cells for @p world_rect. Lazily builds/
  ///        rebuilds the index first (see `rebuild_quad_tree()`).
  std::vector<mesh_cell_ref> query(const rect& world_rect);

  /// @brief Appends the objects whose text box (`TextComponent`) may meet
  ///        @p world_rect to @p out, from a culling index of their own. A box
  ///        is rebuilt by `mark_dirty()`, like a sprite's: after writing its
  ///        `"width"`, `"height"` or `"pivot"` call
  ///        `component::mark_owner_dirty()`.
  void query_texts(const rect& world_rect, std::vector<object*>& out);

  /// @brief Where `occluders_of_layer()` keeps this layer's occluder edges.
  std::shared_ptr<class occluder_index>& occluder_cache() { return occluder_cache_; }

  /// @brief `query()` into @p out (cleared first), so a per-frame caller can
  ///        reuse its storage. Results come in index order, not hierarchy
  ///        order: callers sort them (`sort_order.hpp`).
  void query(const rect& world_rect, std::vector<mesh_cell_ref>& out);

  /// @brief @p world_rect grown so that `query()` also finds what is raised
  ///        into it on screen (`view_2d::raised_reach()` over the heights of
  ///        the indexed objects). Unchanged when @p view does not draw heights.
  rect cull_rect(const view_2d& view, const rect& world_rect);

  /// @brief How far the largest box in the culling index reaches from the
  ///        floor point of its object, in world units: what a point query
  ///        has to look around (spec/66 REN-9). Never shrinks until the
  ///        index is built again.
  float widest_extent() {
    rebuild_quad_tree();
    return widest_extent_;
  }

  /// @brief Number of objects in this layer's subtree, maintained with the
  ///        component index (no walk while the structure is unchanged).
  std::size_t object_count() {
    rebuild_component_index();
    return object_count_;
  }

  /// @brief Number of objects with mesh cells in the culling index, as of
  ///        the last `query()`.
  std::size_t mesh_object_count() const { return object_entries_.size(); }

  /// @brief Visits every object in this layer's subtree (all root objects
  ///        under `"objects"`, recursively through `"children"`),
  ///        regardless of whether it carries a `sprite_component`. Used by
  ///        the deferred lighting pass (spec/07_rendering/DESIGN.md's "Lighting
  ///        pass" section) to collect `light_component`s, which -- unlike mesh
  ///        cells -- are never inserted into this layer's quad-tree culling
  ///        index.
  void for_each_descendant(const std::function<void(object&)>& fn) const;

  /// @brief Visits every currently-attached instance of `Comp` (found by
  ///        its registered class key @p class_key) in this layer's object
  ///        subtree -- the component-index counterpart to
  ///        `rebuild_quad_tree()`/`query()`, letting a per-frame manager
  ///        (physics, audio, ...) find the small subset of objects
  ///        carrying a given component in O(matches) instead of walking
  ///        every object via `for_each_descendant()` + `find_component()`.
  ///        Lazily rebuilds the index first if it has been invalidated
  ///        since the last visit (see `invalidate_component_index()`).
  ///
  ///        Recovers each match's owning `object&` from the index entry
  ///        itself (captured directly during `rebuild_component_index()`'s
  ///        walk), not via a component's `component_owner` userdata --
  ///        that userdata is deliberately never serialized (`component.hpp`),
  ///        so it is null for any component loaded from disk that hasn't
  ///        had `set_component()` called on it again since; relying on it
  ///        here would silently skip every such component.
  /// @tparam Comp  Concrete `component` subclass to visit.
  /// @param class_key  The component's registered class key (e.g.
  ///        `"RigidbodyComponent"_key`).
  /// @param fn  Called as `fn(object&, Comp&)` for each match.
  template <typename Comp>
  void for_each_component(bison::key_t class_key, const std::function<void(object&, Comp&)>& fn) {
    rebuild_component_index();
    auto it = component_index_.find(class_key);
    if (it == component_index_.end())
      return;
    for (const component_entry& entry : it->second) {
      // Removed while this loop runs: the entry is still listed.
      if (!removed_components_.empty() && removed_components_.count(entry.comp) != 0)
        continue;
      if (auto* typed = dynamic_cast<Comp*>(entry.comp))
        fn(*entry.obj, *typed);
    }
  }

  /// @brief Marks the component index stale, forcing the next
  ///        `for_each_component()` call to rebuild it from scratch. Called
  ///        by `link_objects()` (every structural attach/reparent-in) and
  ///        by `object::set_component()`/`object::remove_component()` when
  ///        the edited object can find this layer via its owning-layer
  ///        back-pointer. Coarse (whole-layer) by design -- see
  ///        spec/04_scene_graph/DESIGN.md's "Component index" section for why
  ///        attach-side invalidation doesn't try to be precise the way
  ///        `remove_subtree()` is.
  /// @param resync_sprites  Every sprite of the layer is synchronized again
  ///        (queue_all_sprite_sync()). False when the caller knows the one
  ///        object that changed and queues it itself.
  void invalidate_component_index(bool resync_sprites = true);

  // ── Sprite synchronization (spec/27_sprite_sorting DESIGN 6.5) ─────────

  /// @brief Objects whose sprite must be synchronized again with what it
  ///        shows (`sync_changed_image_pivots()`). Every `mark_dirty()`
  ///        queues its subtree; structural changes queue what they touch.
  void queue_sprite_sync(object& obj) {
    forget_surface(obj);
    if (!sprite_sync_all_)
      sprite_sync_.insert(&obj);
  }
  /// @brief Queues every sprite of the layer.
  void queue_all_sprite_sync() {
    ++surface_epoch_;
    sprite_sync_all_ = true;
    sprite_sync_.clear();
  }
  /// @brief Empties the queue into @p out (cleared first).
  /// @return True when every sprite of the layer is queued; @p out is then
  ///         empty.
  bool take_sprite_sync(std::vector<object*>& out) {
    out.assign(sprite_sync_.begin(), sprite_sync_.end());
    sprite_sync_.clear();
    return std::exchange(sprite_sync_all_, false);
  }

  // ── Kept sprites (spec/66_performance_and_cleanup_review REN-3) ────────

  /// @brief Where the sprite @p index (`mesh_cell_ref::item`) stands, as of
  ///        the last `rebuild_quad_tree()`.
  const item_placement& placement(std::uint32_t index) const {
    item_placement& at = placements_[index].at;
    if (!at.ordered)
      read_order(at);
    return at;
  }

  /// @brief Sprite @p index with its surface as @p view shows it, read again
  ///        only when something changed it. With `checks_sprite_items()` both
  ///        halves are compared with the object's fields.
  /// @throws std::logic_error when that check fails.
  sprite_item surfaced_item(std::uint32_t index, asset_manager& assets, const view_2d& view);

  /// @brief The next `surfaced_item()` of @p obj's sprite reads it again.
  ///        `queue_sprite_sync()` and `mark_dirty()` do this.
  void forget_surface(object& obj) {
    if (const auto it = object_entries_.find(&obj); it != object_entries_.end() && it->second.item != kNoItem)
      if (const std::uint32_t surface = placements_[it->second.item].surface; surface != kNoItem)
        surfaces_[surface].epoch = 0;
  }

  /// @brief Whether some component of class @p class_key is attached in this
  ///        layer.
  bool has_component(bison::key_t class_key) {
    rebuild_component_index();
    const auto it = component_index_.find(class_key);
    return it != component_index_.end() && !it->second.empty();
  }

  /// @brief Changes whenever the set of components `for_each_component()`
  ///        visits may have changed: on every `invalidate_component_index()`
  ///        and on every `remove_subtree()` (spec/59_main_loop_performance/
  ///        DESIGN.md section 3.1). A consumer that keeps a list built from
  ///        `for_each_component()` rebuilds it only when this changed. Never
  ///        serialized. Values come from one process-wide counter, so no two
  ///        layers, even at one address, ever show the same one.
  std::uint64_t component_generation() const { return component_generation_; }

 private:
  mutable const scene* owning_scene_ = nullptr;

  void insert_object_cells(object& obj);
  void insert_subtree(object& obj);
  void mark_subtree_dirty(object& obj);
  void remove_subtree_cells(object& obj);
  void rebuild_component_index();
  void remove_subtree_components(object& obj);
  void drop_removed_components();
  void append_subtree_components(object& obj);
  static std::uint64_t next_component_generation();
  /// Bumps the generation around a change that leaves the owning scene's id
  /// index right once @p index_change has run.
  template <typename Fn>
  void change_structure(Fn index_change);

  using entry_id = quad_tree<mesh_cell_ref>::id_t;

  // A world-space bound generous enough for any genie scene
  // (spec/04_scene_graph/DESIGN.md doesn't specify a scene size limit); entries
  // falling outside it are still handled correctly (just stored at the root
  // node), so this is a performance tuning knob, not a correctness requirement.
  static constexpr float kWorldExtent = 1'000'000.0f;

  quad_tree<mesh_cell_ref> quad_tree_{rect{{-kWorldExtent, -kWorldExtent}, {kWorldExtent, kWorldExtent}}};
  static constexpr std::uint32_t kNoItem = mesh_cell_ref::kNoItem;
  struct object_entry {
    std::vector<entry_id> ids;
    std::uint32_t item = kNoItem; ///< Of its sprite.
  };
  std::unordered_map<object*, object_entry> object_entries_;
  struct kept_placement {
    item_placement at;
    std::uint32_t surface = kNoItem; ///< In `surfaces_`, once it was drawn.
  };
  struct kept_surface {
    item_surface value;
    std::uint64_t epoch = 0; ///< `surface_epoch_` when it was read; 0: never, or changed since.
    int turn = -1;           ///< The view turn it was read for.
  };
  mutable std::vector<kept_placement> placements_;
  std::vector<std::uint32_t> free_placements_;
  std::deque<kept_surface> surfaces_; ///< Only of sprites that were drawn: they are large.
  std::vector<std::uint32_t> free_surfaces_;
  std::uint64_t surface_epoch_ = 1; ///< Surfaces read under an older one are out of date.
  std::uint64_t atlas_loads_ = 0;   ///< `atlas_asset::load_count()` when last asked.
  quad_tree<object*> text_tree_{rect{{-kWorldExtent, -kWorldExtent}, {kWorldExtent, kWorldExtent}}};
  std::unordered_map<object*, quad_tree<object*>::id_t> text_entries_;
  bool texts_stale_ = false; ///< Components were written over: index every text again.
  void insert_text(object& obj);
  std::shared_ptr<class occluder_index> occluder_cache_;
  std::unordered_set<object*> dirty_objects_;
  std::unordered_set<object*> sprite_sync_;
  bool sprite_sync_all_ = true;
  /// A tilemap object's chunk entries, by chunk, and the rise they were
  /// grown by (`tilemap_rise_levels()`).
  struct tilemap_entries {
    int32_t rise_levels = 0;
    std::map<std::pair<int32_t, int32_t>, entry_id> chunks;
  };
  std::unordered_map<object*, tilemap_entries> tilemap_entries_;
  std::unordered_map<object*, std::set<std::pair<int32_t, int32_t>>> dirty_chunks_;
  void forget_object_entries(object& obj);
  void update_tilemap_chunks(object& obj, const std::set<std::pair<int32_t, int32_t>>& chunks);
  bool built_ = false;
  /// Range of `placed_height()` over the indexed objects, always holding 0.
  /// It only grows between full rebuilds.
  float lowest_height_ = 0.0f;
  float widest_extent_ = 0.0f;
  float highest_height_ = 0.0f;

  mutable bison::field_cache visible_field_;
  mutable bison::field_cache locked_field_;
  mutable bison::field_cache camera_distance_field_;
  mutable bison::field_cache screen_space_field_;
  mutable bison::field_cache perspective_field_;
  mutable bison::field_cache texture_filter_field_;
  mutable bison::field_cache sort_mode_field_;
  mutable bison::field_cache sort_axis_field_;
  mutable bison::field_cache haze_field_;

  // One component_index_ entry: the component instance plus its owning
  // object, captured together at rebuild_component_index() time -- not
  // recovered later via component_owner userdata, which is deliberately
  // never serialized (see for_each_component()'s doc comment).
  struct component_entry {
    object* obj = nullptr;
    component* comp = nullptr;
  };

  // Component-type index (spec/04_scene_graph/DESIGN.md's "Component index"
  // section): class key -> every currently-attached instance of that class in
  // this layer's subtree. Unlike the quad tree above, invalidation is
  // wholesale, not per-object -- a component add/remove is a much rarer,
  // coarser-grained event than the per-frame position edits the quad tree's
  // dirty-object set is tuned for.
  std::unordered_map<bison::key_t, std::vector<component_entry>, bison::key_t, bison::key_t> component_index_;
  size_t object_count_ = 0;
  bool component_index_built_ = false;
  /// Components of removed subtrees whose entries are still in
  /// `component_index_`: dropped together, keeping the order, before the
  /// index is next read or added to (spec/66 CPU-8).
  std::unordered_set<const component*> removed_components_;
  std::uint64_t component_generation_ = next_component_generation();
};

/**
 * @brief The view @p lyr is drawn with, given a viewport's base view @p base
 *        (spec/25_camera_parallax/DESIGN.md section 3.2): `fixed_to_camera()`
 *        for a screen-space layer, else `for_scale(parallax_scale())`. The
 *        only place a layer's fields turn into a view.
 */
view_2d layer_view(const view_2d& base, const layer& lyr);

/// @brief The layer's display name: its `"name"` field (kept current by a
///        rename), else the name registered for its collection @p key. The
///        key-name registry never changes a name once registered, so after a
///        rename only the field is current.
std::string layer_display_name(const layer& lyr, bison::key_t key);

/**
 * @brief Register `layer` as `"Layer"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_layer();

} // namespace bdg::genie
