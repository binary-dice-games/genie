// MIT License © 2026 Binary Dice Games
/**
 * @file material_component.hpp
 * @brief genie::material_component -- references a material_asset by name,
 *        registered as "MaterialComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/scene/component.hpp"

#include <string>

namespace bdg::genie {

/**
 * @brief References a `material_asset` by lookup name.
 *
 * Field (registered by `register_material_component()`):
 *  - `"material_name"` (`std::string`, default `""`) -- the same lookup
 *    name passed as `path`/`name` to `asset_manager::load()`/`find()` for
 *    the `"MaterialAsset"_key` class.
 *
 * This is deliberately **not** a `dynamic_ptr` to the `material_asset`
 * itself. `asset_manager` caches exactly one `material_asset` instance per
 * name -- that cache is the only reason two `material_component`s
 * referencing "the same material" actually share state (e.g. a tint change
 * is visible everywhere it's used). Storing the asset directly in a
 * `dynamic_ptr` field would break that: bison's `dynamic_ptr` is owned by
 * whatever `dynamic` holds it, so (de)serializing or `clone_ptr()`-ing a
 * `material_component` would produce its own private copy of the material
 * instead of a shared reference. See spec/04_scene_graph/DESIGN.md's
 * "Referencing assets from the scene tree" section for the general rule this
 * follows.
 *
 * `resolved_material()` resolves the name to the actual `material_asset`
 * lazily, caching the result in a non-serialized, non-cloned C++ member
 * (`resolved_material_`) so steady-state per-frame render code doesn't call
 * `asset_manager::find()` every frame. The cache is invalidated by
 * `set_material_name()`; changing `"material_name"` through the raw field
 * (bypassing the setter) leaves a stale cache.
 */
class material_component : public component {
 public:
  explicit material_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `material_component` clone
  ///        stays a `material_component` (see `component`'s doc comment).
  ///        `resolved_material_` is intentionally not copied: it's a lazy
  ///        cache, not part of the component's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<material_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the material lookup name and invalidate the cached pointer.
  void set_material_name(const std::string& name);

  /// @brief The referenced `material_asset`, resolving and caching it via
  ///        @p manager on first access (or after `set_material_name()`
  ///        changes the name).
  /// @return The resolved asset, or `nullptr` if `"material_name"` is empty
  ///         or `manager` has no matching entry.
  material_asset* resolved_material(asset_manager& manager);

 private:
  std::shared_ptr<material_asset> resolved_material_;

  mutable bison::field* material_name_field_ = nullptr;
};

/**
 * @brief Register `material_component` as `"MaterialComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_material_component();

} // namespace bdg::genie
