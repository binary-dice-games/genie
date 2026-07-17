// MIT License © 2026 Binary Dice Games
/**
 * @file layer.hpp
 * @brief genie::layer -- a depth-ordered group of objects, registered as
 *        "Layer" in the "genie" bison namespace.
 */
#pragma once

#include "src/scene/object.hpp"

namespace bdg::genie {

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
 * A `layer` also reserves its `bison::userdata` slot for a quad-tree
 * spatial index accelerating per-layer object queries. That structure
 * doesn't exist yet (built in a later step, see DESIGN.md §7) -- this
 * iteration leaves the slot unset (`getUserdata()` returns `nullptr`).
 */
class layer : public bison::cloneable_dynamic<layer> {
 public:
  explicit layer(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /// @brief Attach or replace a named child object.
  void add_object(bison::key_t name, bison::dynamic_ptr obj);
};

/**
 * @brief Register `layer` as `"Layer"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_layer();

} // namespace bdg::genie
