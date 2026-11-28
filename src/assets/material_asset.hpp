// MIT License © 2026 Binary Dice Games
/**
 * @file material_asset.hpp
 * @brief genie::material_asset -- a textured-quad tint/reference bundle,
 *        registered as "MaterialAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/math/color.hpp"

#include <memory>

namespace bdg::genie {

/**
 * @brief A material: a texture-atlas image reference plus a tint.
 *
 * Fields (registered by `register_material_asset()`):
 *  - `"image"` (`std::string`, default `""`) -- a `"<atlas path>#<image
 *    name>"` reference (`atlas_asset.hpp`'s `split_atlas_reference()`),
 *    naming one logical image inside a texture atlas. Every present channel
 *    of that image (albedo always; normal/depth only if the atlas has them)
 *    shares this one reference -- there is no separate normal/depth
 *    reference field, unlike before this material system's atlas refactor:
 *    an atlas image's normal/depth variants (if any) always live at the
 *    same UV rect as its albedo, on their own channel pages, so one name
 *    resolves all three. A name, not a `dynamic_ptr`, for the same reason
 *    `material_component::"material_name"` is (spec/04_scene_graph/DESIGN.md's
 *    "Referencing assets from the scene tree" section) -- two materials
 *    referencing "the same atlas image" share the *atlas asset's* one cached
 *    instance, not independent copies.
 *  - `"r"`/`"g"`/`"b"`/`"a"` (`float`, default `1.0` each) -- tint applied
 *    over the texture.
 *  - `"shader_name"` (`std::string`, default `""`) -- lookup name of an
 *    optional `shader_asset` (resolved the same way `"material_name"` on
 *    `material_component` is), customizing the deferred geometry pass's
 *    fragment stage for this material (spec/03_assets/DESIGN.md's "Material
 *    shaders" section). Empty means the built-in fixed geometry shader, exactly
 *    today's behavior.
 *
 * Two further fields are instance-only -- deliberately **not** declared on
 * the registered class prototype (so they don't show up as a generic
 * `dynamic_ptr` field in the fixed-field iteration every other component/
 * asset field goes through; the Inspector reflects them itself, one level
 * in, per spec/03_assets/DESIGN.md's "Material shaders" section) -- synthesized
 * and kept in sync by `resolved_shader()`/`set_shader_name()`:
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
  ///        `resolved_shader_`/`last_bound_shader_`/`last_bound_shader_state_`/
  ///        `resolved_atlas_` are intentionally not copied: they're a lazy
  ///        cache, not part of the material's data (the clone naturally
  ///        re-resolves and re-binds on its own first `resolved_shader()`/
  ///        `resolved_atlas()` call).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<material_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /**
   * @brief Load this material's fields from a `.mat` JSON file.
   *
   * The file is a JSON object with any of `"image"` (atlas image reference,
   * see `set_image()`), `"color"` (`[r, g, b, a]`, see `set_color()`),
   * `"shader_name"` (see `set_shader_name()`) and `"emissive"` (a number,
   * clamped to [0, 1]); a missing key keeps the
   * field's default. This is how a client process authors materials: it
   * uploads `.mat` files into the session sandbox and `asset_manager::load()`s
   * them, since the in-process setters above aren't reachable over RMI.
   *
   * Runs under `write_lock()` (see `asset::load_contents()`); the lazily
   * resolved atlas/shader caches stay empty until their first
   * `resolved_atlas()`/`resolved_shader()` call after loading.
   * @return `false` if the file is missing, empty, not a JSON object, or
   *         `"color"` isn't a 4-element array.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /**
   * @brief Write this material to @p resolved_path as a `.mat` JSON file
   *        (`"image"`, `"color"`, `"shader_name"`, `"emissive"`), the format
   *        `load_contents()` reads back. Creates missing parent directories.
   *        Per-shader `"shader_params"`/`"shader_textures"` are not saved.
   * @return `false` if the file could not be written.
   */
  bool save_contents(const std::filesystem::path& resolved_path);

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

  /// @brief Set the `"image"` reference and invalidate the cached
  ///        `atlas_asset` pointer. A raw field write to `"image"` (e.g. a
  ///        naive `set_asset_field_command` on the field directly) would
  ///        leave `resolved_atlas_` pointed at the *old* atlas -- mirrors
  ///        `set_shader_name()`'s exact rationale, and is why the editor
  ///        commits an `"image"` edit through `set_material_image_command`
  ///        rather than `set_asset_field_command` (`src/editor/
  ///        editor_command.hpp`).
  void set_image(const std::string& reference, asset_manager& manager);

  /**
   * @brief Drop the lazily resolved atlas/shader so the next
   *        `resolved_atlas()`/`resolved_shader()` re-resolves them.
   *
   * Called by the registered `"__setter"` hook when an RMI `set` changes
   * `"image"` or `"shader_name"` directly (a client has no
   * `asset_manager&` to call `set_image()`/`set_shader_name()` with). Runs
   * under the dispatching session's write lock, which the render thread's
   * readers of these caches also take.
   */
  void invalidate_resolved_caches() {
    resolved_atlas_.reset();
    resolved_shader_.reset();
  }

  /// @brief Set the `"color"` tint field. A dedicated setter (rather than a
  ///        raw `(*this)["color"_key]` field write at each call site) so
  ///        every write goes through `write_lock()` -- see `asset`'s
  ///        "Thread safety" doc comment.
  void set_color(const color4& value);

  /// @brief `"emissive"` in [0, 1]: 0 = lit, 1 = unlit full albedo
  ///        (spec/07_rendering/DESIGN.md "Lighting pass").
  float emissive() const { return get_as<float>(bison::key_t{"emissive"}, 0.0f); }

  /**
   * @brief The `atlas_asset` named by the part of `"image"` before `#`,
   *        resolving and caching it via @p manager on first access (or
   *        after `set_image()` changes `"image"`).
   *
   * Unlike `resolved_shader()`/`material_component::resolved_material()`,
   * this resolves via `asset_manager::load()`, not `find()`: those two
   * expect the referenced asset to already be cached via a prior explicit
   * `load()` elsewhere (a scene builder loading a `material_asset` by path,
   * or a dynamic_ptr-field drag-and-drop that itself calls `load()` before
   * assigning). An atlas reference is set by writing a plain string (the
   * editor's Asset window drag payload for an atlas image never calls
   * `load()` itself -- see `inspector_window.cpp`'s `"AtlasImage"`-class
   * drop handling), so nothing else would ever prime the cache; `load()`
   * here is what makes a freshly-dragged reference actually resolve without
   * requiring some other code path to load the atlas first.
   * @return The resolved asset, or `nullptr` if `"image"` is empty, has no
   *         `#`, or the atlas path doesn't resolve.
   */
  atlas_asset* resolved_atlas(asset_manager& manager);

  /// @brief The image name (the part of `"image"` after `#`), the key to
  ///        pass to `resolved_atlas()->find_image()`. Empty if `"image"` is
  ///        unset or malformed.
  std::string image_name() const;

  /// @brief The atlas path (the part of `"image"` before `#`) -- also the
  ///        sandboxed base path `atlas_page_relative_path()` derives each
  ///        channel page's path from. Empty if `"image"` is unset or
  ///        malformed.
  std::string atlas_path() const;

 private:
  /// @brief Rebuilds `"shader_params"`/`"shader_textures"` wholesale from
  ///        @p shader's declared `Custom`-usage slots (or clears both to
  ///        empty if @p shader is `nullptr`), carrying forward same-named,
  ///        same-shaped values from whatever they held before -- see this
  ///        file's class doc comment and spec/03_assets/DESIGN.md's "Material
  ///        shaders" section for why a wholesale replace is used instead of
  ///        removing individual stale fields (bison has no named-field erase).
  void rebuild_shader_bindings(shader_asset* shader);

  std::shared_ptr<shader_asset> resolved_shader_;
  shader_asset* last_bound_shader_ = nullptr;
  bison::key_t last_bound_shader_state_{0U};

  std::shared_ptr<atlas_asset> resolved_atlas_;
};

/**
 * @brief Register `material_asset` as `"MaterialAsset"` in the `"genie"`
 *        bison namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_material_asset();

} // namespace bdg::genie
