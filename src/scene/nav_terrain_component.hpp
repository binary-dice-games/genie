// MIT License © 2026 Binary Dice Games
/**
 * @file nav_terrain_component.hpp
 * @brief genie::nav_terrain_component -- navigation terrain-cost zone
 *        shape configuration, registered as "NavTerrainComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Authors a per-cell navigation terrain-cost zone (road vs. rough
 * terrain, see top-level `DESIGN.md`'s navigation section) by placing a
 * shaped object over the affected area -- rasterized by
 * `nav_manager::bake()` exactly like `rigidbody_component`'s blocking
 * geometry, reusing genie's existing object-placement/gizmo-resize editor
 * UX wholesale rather than a dedicated cell-painting tool.
 *
 * Fields (registered by `register_nav_terrain_component()`):
 *  - `"shape"` (`key_t`, default `"Box"_key`) -- `"Box"_key`/`"Circle"_key`,
 *    matching `rigidbody_component`/`trigger_component`'s own convention.
 *  - `"width"`/`"height"` (`float`, default `1.0`) -- box full extents.
 *    Ignored unless `"shape"` is `"Box"_key`.
 *  - `"radius"` (`float`, default `0.5`) -- circle radius. Ignored unless
 *    `"shape"` is `"Circle"_key`.
 *  - `"cost_multiplier"` (`float`, default `1.0`) -- multiplies the
 *    traversal cost of every grid cell this shape covers (`<1.0` = cheaper/
 *    "road", `>1.0` = pricier/"rough terrain"). A road tile is a placed
 *    object with `cost_multiplier` e.g. `0.5`; rough terrain, e.g. `2.0`.
 *
 * **Baked, not runtime-live.** Unlike `nav_blocking_component`, this only
 * matters at `bake()` time -- changing `"cost_multiplier"` (or moving/
 * resizing the object) at runtime has no effect until the next bake, since
 * terrain cost is authored/derived data, not a dynamic obstacle.
 *
 * **Overlapping zones don't stack multiplicatively.** When two
 * `nav_terrain_component` shapes cover the same cell, `bake()` applies
 * `max(existing, this one's multiplier)` to that cell, not the product --
 * see `nav_grid::apply_terrain_cost()`.
 */
class nav_terrain_component : public component {
 public:
  explicit nav_terrain_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `nav_terrain_component`
  ///        clone stays a `nav_terrain_component` (see `component`'s doc
  ///        comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<nav_terrain_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/**
 * @brief Register `nav_terrain_component` as `"NavTerrainComponent"` in
 *        the `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_nav_terrain_component();

} // namespace bdg::genie
