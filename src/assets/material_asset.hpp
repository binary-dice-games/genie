// MIT License © 2026 Binary Dice Games
/**
 * @file material_asset.hpp
 * @brief genie::material_asset -- a textured-quad tint/reference bundle,
 *        registered as "MaterialAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"

namespace bdg::genie {

/**
 * @brief A material: a texture reference plus a tint.
 *
 * Fields (registered by `register_material_asset()`):
 *  - `"texture"` (`dynamic_ptr`) -- reference to a `texture_asset`, resolved
 *    by name via `asset_manager` at load time (Step 5). Defaults to null
 *    (no texture set).
 *  - `"normal_texture"` (`dynamic_ptr`, default null) -- optional reference
 *    to a `texture_asset` supplying per-pixel normals for the deferred
 *    lighting pass (DESIGN.md §12). Null means a flat `(0,0,1)` normal.
 *  - `"depth_texture"` (`dynamic_ptr`, default null) -- optional reference
 *    to a `texture_asset` supplying a per-pixel depth offset added to this
 *    quad's `pose_component::"depth"` in the deferred geometry pass. Null
 *    means a zero offset.
 *  - `"r"`/`"g"`/`"b"`/`"a"` (`float`, default `1.0` each) -- tint applied
 *    over the texture.
 *  - `"shader"` (`key_t`) -- placeholder for this iteration: there is no
 *    real shader system yet, every material renders as an alpha-blended
 *    textured quad in the forward path, or through one fixed pair of
 *    geometry/lighting shaders in the deferred path (DESIGN.md §12).
 *    Reserved as the extension point for a future per-material shader
 *    variant system; unused this iteration.
 */
class material_asset : public asset {
 public:
  explicit material_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `material_asset` clone stays
  ///        a `material_asset` (see `texture_asset::clone_ptr()`'s comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<material_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/**
 * @brief Register `material_asset` as `"MaterialAsset"` in the `"genie"`
 *        bison namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_material_asset();

} // namespace bdg::genie
