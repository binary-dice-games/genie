// MIT License © 2026 Binary Dice Games
/**
 * @file layer.hpp
 * @brief genie::layer -- a depth-ordered group of objects, registered as
 *        "Layer" in the "genie" bison namespace.
 */
#pragma once

#include "src/scene/object.hpp"
#include "src/spatial/quad_tree.hpp"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

/// @brief One mesh-cell entry in a `layer`'s quad-tree culling index: cell
///        @p cell_index (row-major, see `mesh_component::local_cell_rect()`)
///        of the `mesh_component` attached to @p obj. @p obj is a
///        non-owning back-pointer, valid as long as the object is still
///        attached to this layer's tree.
struct mesh_cell_ref {
  object* obj = nullptr;
  std::uint16_t cell_index = 0;
};

/**
 * @brief A depth-ordered group of `object`s within a `scene` (e.g. for
 * parallax layers).
 *
 * Fields (registered by `register_layer()`):
 *  - `"objects"` (`dynamic_ptr`) -- named collection of nested `object`s,
 *    same collection pattern as `object::"children"`. Objects within one
 *    layer render in no particular guaranteed order -- only layers
 *    themselves are depth-sorted (via `"order"`, at the `scene` level; see
 *    `scene::refresh_layers_order()`/`for_each_layer_ordered()`).
 *  - `"order"` (`int32_t`, default `0`) -- depth-sort key read by the
 *    owning `scene`; layers render back-to-front by ascending `"order"`.
 *  - `"visible"` (`bool`, default `true`) -- toggles rendering of the whole
 *    layer.
 *
 * A `layer` also owns a `quad_tree<mesh_cell_ref>` spatial index over
 * every mesh cell in its object subtree (DESIGN.md §7.2-7.3), keyed by
 * world-space AABB -- one entry per mesh cell, not per object. It is a
 * plain (non-serialized, non-`userdata`) C++ member, not stored in
 * `userdata`: `cloneable_dynamic<layer>::clone_ptr()`'s inherited
 * `clone_into()` only touches `dynamic`'s own state, so a cloned `layer`'s
 * quad tree starts out empty/unbuilt like any freshly-constructed `layer`
 * and rebuilds itself from the clone's own (independently cloned) objects
 * on first query -- no explicit `clone_ptr()` override needed, and no
 * shared-tree aliasing hazard between the original and the clone.
 */
class layer : public bison::cloneable_dynamic<layer> {
 public:
  explicit layer(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /// @brief Attach or replace a named child object, then re-run
  ///        `link_objects()` so the new subtree knows this layer as its
  ///        owner.
  void add_object(bison::key_t name, bison::dynamic_ptr obj);

  /// @brief (Re)links every top-level object in `"objects"` (and, via
  ///        `link_parents()`, its full descendant subtree) so each object
  ///        knows this layer as its owning layer -- required before
  ///        `pose_component`'s setters can find this layer to mark cells
  ///        dirty. Called automatically by `add_object()`; safe and cheap
  ///        to call again (e.g. after `scene::load()` deserializes objects
  ///        directly into the `"objects"` field).
  void link_objects();

  /// @brief Marks @p obj's own mesh cells, plus every descendant's in its
  ///        `"children"` subtree, dirty for the next `rebuild_quad_tree()`/
  ///        `query()` call (DESIGN.md §7.3's dirty-propagation rule: a
  ///        moved object's world transform change also invalidates every
  ///        descendant's world AABB). Called by `pose_component`'s
  ///        dedicated setters, not by plain field writes.
  void mark_dirty(object& obj);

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

  /// @brief Visits every object in this layer's subtree (all root objects
  ///        under `"objects"`, recursively through `"children"`),
  ///        regardless of whether it carries a `mesh_component`. Used by
  ///        the deferred lighting pass (DESIGN.md §12) to collect
  ///        `light_component`s, which -- unlike mesh cells -- are never
  ///        inserted into this layer's quad-tree culling index.
  void for_each_descendant(const std::function<void(object&)>& fn) const;

 private:
  void insert_object_cells(object& obj);
  void insert_subtree(object& obj);
  void mark_subtree_dirty(object& obj);
  void remove_subtree_cells(object& obj);

  using entry_id = quad_tree<mesh_cell_ref>::id_t;

  // A world-space bound generous enough for any genie scene (DESIGN.md
  // doesn't specify a scene size limit); entries falling outside it are
  // still handled correctly (just stored at the root node), so this is a
  // performance tuning knob, not a correctness requirement.
  static constexpr float kWorldExtent = 1'000'000.0f;

  quad_tree<mesh_cell_ref> quad_tree_{rect{{-kWorldExtent, -kWorldExtent}, {kWorldExtent, kWorldExtent}}};
  std::unordered_map<object*, std::vector<entry_id>> object_entries_;
  std::unordered_set<object*> dirty_objects_;
  bool built_ = false;
};

/**
 * @brief Register `layer` as `"Layer"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_layer();

} // namespace bdg::genie
