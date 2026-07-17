// MIT License © 2026 Binary Dice Games
/**
 * @file scene.hpp
 * @brief genie::scene -- the top-level scene graph root, registered as
 *        "Scene" in the "genie" bison namespace.
 */
#pragma once

#include "src/scene/layer.hpp"

#include <functional>
#include <string>

namespace bdg::genie {

/**
 * @brief The top-level scene graph root: a named, depth-ordered collection
 * of `layer`s.
 *
 * Fields (registered by `register_scene()`):
 *  - `"layers"` (`dynamic_ptr`) -- named collection of `layer`s, same
 *    collection pattern as `object::"children"`.
 *  - `"name"` (`std::string`) -- for lookup/debugging.
 *
 * `save()`/`load()` (binary (de)serialization to/from disk) land in a later
 * step -- this iteration only builds/manipulates a scene tree in memory.
 */
class scene : public bison::cloneable_dynamic<scene> {
 public:
  explicit scene(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /// @brief Attach or replace a named layer.
  void add_layer(bison::key_t name, bison::dynamic_ptr child_layer);

  /**
   * @brief Rebuild the render-order cache from each layer's `"order"`
   * field.
   *
   * Mirrors `wish::ui_element::refresh_children_order()` (see its doc
   * comment for the exact algorithm) applied to `"layers"`/`layer::"order"`
   * instead of `ui_element::"children"`/`"order"` -- `layer` isn't a
   * `ui_element`, so this is a from-scratch copy of the same caching
   * pattern rather than a call into wish's implementation (which is
   * hardcoded to `dynamic_cast<ui_element*>`; see DESIGN.md §5).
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
};

/**
 * @brief Register `scene` as `"Scene"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_scene();

} // namespace bdg::genie
