// MIT License © 2026 Binary Dice Games
/**
 * @file material_asset.hpp
 * @brief genie::material_asset -- a textured-quad tint/reference bundle,
 *        registered as "MaterialAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/shader_asset.hpp"

#include <memory>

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
 *  - `"shader_name"` (`std::string`, default `""`) -- lookup name of an
 *    optional `shader_asset` (resolved the same way `"material_name"` on
 *    `material_component` is), customizing the deferred geometry pass's
 *    fragment stage for this material (DESIGN.md's material/shader system
 *    section). Empty means the built-in fixed geometry shader, exactly
 *    today's behavior.
 *
 * Two further fields are instance-only -- deliberately **not** declared on
 * the registered class prototype (so they don't show up as a generic
 * `dynamic_ptr` field in the fixed-field iteration every other component/
 * asset field goes through; the Inspector reflects them itself, one level
 * in, per DESIGN.md's material/shader system section) -- synthesized and
 * kept in sync by `resolved_shader()`/`set_shader_name()`:
 *  - `"shader_params"` (`dynamic_ptr` to an anonymous `dynamic`) -- one
 *    field per `Custom`-usage `shader_param_desc` the current shader
 *    declares, named after the slot, tagged `attr<ShaderParam>()`.
 *  - `"shader_textures"` (`dynamic_ptr` to an anonymous `dynamic`) -- one
 *    `dynamic_ptr` field per additional `shader_texture_desc` the current
 *    shader declares (beyond this material's own fixed `"texture"`/
 *    `"normal_texture"`/`"depth_texture"`, always sampled first), named
 *    after the slot, tagged `attr<ShaderTexture>()`.
 */
class material_asset : public asset {
 public:
  explicit material_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `material_asset` clone stays
  ///        a `material_asset` (see `texture_asset::clone_ptr()`'s comment).
  ///        `resolved_shader_`/`last_bound_shader_`/`last_bound_shader_state_`
  ///        are intentionally not copied: they're a lazy cache, not part of
  ///        the material's data (the clone naturally re-resolves and
  ///        re-binds on its own first `resolved_shader()` call).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<material_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the shader lookup name and invalidate the cached pointer.
  ///        Unlike `material_component::set_material_name()`, this resolves
  ///        (and rebuilds `"shader_params"`/`"shader_textures"`) right away
  ///        via `resolved_shader()` -- the caller (e.g. the Inspector) needs
  ///        the new field shape immediately, not lazily next frame.
  /// @param manager  Used to resolve @p name to a `shader_asset` (via
  ///                 `find()` -- the shader is expected to already be
  ///                 known/loading, e.g. via a prior `asset_manager::load()`
  ///                 from a drag-and-drop assignment).
  void set_shader_name(const std::string& name, asset_manager& manager);

  /**
   * @brief The referenced `shader_asset`, resolving and caching it via
   *        @p manager on first access (or after `set_shader_name()`
   *        changes the name), and rebuilding `"shader_params"`/
   *        `"shader_textures"` whenever the resolved shader (or its
   *        `"state"`, so a still-loading shader's params/textures are
   *        picked up once loading finishes) differs from what they were
   *        last built from.
   * @return The resolved asset, or `nullptr` if `"shader_name"` is empty or
   *         unresolved -- meaning the built-in fixed geometry shader
   *         applies, same as today.
   */
  shader_asset* resolved_shader(asset_manager& manager);

 private:
  /// @brief Rebuilds `"shader_params"`/`"shader_textures"` wholesale from
  ///        @p shader's declared `Custom`-usage slots (or clears both to
  ///        empty if @p shader is `nullptr`), carrying forward same-named,
  ///        same-shaped values from whatever they held before -- see this
  ///        file's class doc comment and DESIGN.md's material/shader system
  ///        section for why a wholesale replace is used instead of
  ///        removing individual stale fields (bison has no named-field
  ///        erase).
  void rebuild_shader_bindings(shader_asset* shader);

  std::shared_ptr<shader_asset> resolved_shader_;
  shader_asset* last_bound_shader_ = nullptr;
  bison::key_t last_bound_shader_state_{0U};
};

/**
 * @brief Register `material_asset` as `"MaterialAsset"` in the `"genie"`
 *        bison namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_material_asset();

} // namespace bdg::genie
