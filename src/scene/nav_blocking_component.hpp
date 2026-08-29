// MIT License © 2026 Binary Dice Games
/**
 * @file nav_blocking_component.hpp
 * @brief genie::nav_blocking_component -- dynamic navigation-obstacle
 *        shape configuration, registered as "NavBlockingComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Marks the owning `object` as a *dynamic* navigation obstacle --
 * a door, an enemy, or any other runtime-changing blocker that should mark/
 * unmark navigation grid cells as blocked without a full `nav_manager::bake()`
 * (see top-level `DESIGN.md`'s navigation section).
 *
 * Fields (registered by `register_nav_blocking_component()`):
 *  - `"shape"` (`key_t`, default `"Box"_key`) -- `"Box"_key`/`"Circle"_key`,
 *    matching `rigidbody_component`/`trigger_component`'s own convention.
 *  - `"width"`/`"height"` (`float`, default `1.0`) -- box full extents.
 *    Ignored unless `"shape"` is `"Box"_key`.
 *  - `"radius"` (`float`, default `0.5`) -- circle radius. Ignored unless
 *    `"shape"` is `"Circle"_key`.
 *  - `"blocking"` (`bool`, default `true`) -- whether this obstacle
 *    currently blocks navigation. A script flips this directly (e.g. a
 *    door sets it `false` on open, `true` on close) -- there is no
 *    separate command/request-id indirection the way
 *    `rigidbody_component::set_linear_velocity()` needs, since unlike
 *    Box2D, `nav_manager` isn't a single-threaded native simulation this
 *    field would race with; it is simply read once per `nav_manager::tick()`.
 *
 * **Holds zero live engine state**, the same principle
 * `rigidbody_component`/`trigger_component` follow: `nav_manager` owns the
 * per-cell reference-count overlay derived from every currently-blocking
 * instance of this component, never stored here.
 *
 * **Ref-counted overlay, not a per-object bool-to-cell mapping.** Two
 * overlapping obstacles covering the same cell must not have one's removal
 * (or `"blocking"` flip to `false`) unblock a cell the other still
 * occupies -- see `nav_manager::tick()`'s doc comment.
 *
 * `blocking()` is a cached read accessor (`component.hpp`'s "Hot field
 * pointer cache" section) -- `nav_manager::tick()` re-reads it from every
 * NavBlockingComponent every tick. `"shape"`/`"width"`/`"height"`/`"radius"`
 * stay plain `get_as()` calls: `nav_manager.cpp`'s `shape_world_aabb()`/
 * `point_in_shape_local()` read them generically off a `const bison::
 * dynamic&`, shared across this class, `nav_terrain_component`, and
 * `rigidbody_component` (whose shape config is otherwise cold, read only at
 * Box2D body creation) -- not worth a three-way typed split for one hot
 * caller.
 */
class nav_blocking_component : public component {
 public:
  explicit nav_blocking_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `nav_blocking_component`
  ///        clone stays a `nav_blocking_component` (see `component`'s doc
  ///        comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<nav_blocking_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `get_as<bool>("blocking"_key, true)`.
  bool blocking() const { return cached_field_or<bool>(*this, blocking_field_, bison::key_t{"blocking"}, true); }

 private:
  mutable bison::field* blocking_field_ = nullptr;
};

/**
 * @brief Register `nav_blocking_component` as `"NavBlockingComponent"` in
 *        the `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_nav_blocking_component();

} // namespace bdg::genie
