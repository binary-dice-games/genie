// MIT License © 2026 Binary Dice Games
/**
 * @file shader_asset.hpp
 * @brief genie::shader_asset -- a sprite's fragment shader resource,
 *        registered as "ShaderAsset" in the "genie" bison namespace, plus
 *        the declarative parameter/texture slot descriptors
 *        (`shader_param_desc`/`shader_texture_desc`) and the two new bison
 *        attributes (`ShaderParam`/`ShaderTexture`) that mark which
 *        `sprite_component` fields are bound to a shader's declared slots.
 */
#pragma once

#include "src/core/revision.hpp"
#include "src/assets/asset.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Pure-marker bison attribute tagging a mesh's per-instance field
 *        as a shader-bound scalar/vector uniform parameter.
 *
 * Attached (via `attr<ShaderParam>()`) by `rebuild_shader_bindings()`
 * (`shader_bindings.hpp`) to every field it synthesizes into
 * `"shader_params"` for a `Custom`-usage `shader_param_desc` slot
 * (spec/03_assets/DESIGN.md's "Sprite shaders" section). Lets render/tooling code reflect "which fields on this object are
 * shader inputs" without hardcoding field names -- the same role
 * `DisplayName`/`Description`/`Category` already play for other metadata, via
 * the same `bison::attribute`/`attr<T>()` extension point (no bison/wish change
 * needed).
 */
class ShaderParam : public bison::attribute {
 public:
  ShaderParam() = default;
};

/**
 * @brief Pure-marker bison attribute tagging a mesh's per-instance field
 *        as a shader-bound texture path.
 *
 * Same role as `ShaderParam`, for each `shader_texture_desc` slot
 * synthesized into `"shader_textures"` -- the image's fixed albedo/normal
 * textures are untagged
 * (they're not shader-declared slots; see `shader_texture_desc`'s doc
 * comment on why they're always sampled first, unconditionally).
 */
class ShaderTexture : public bison::attribute {
 public:
  ShaderTexture() = default;
};

/// @brief How a declared shader parameter slot's value is obtained.
///
/// `Custom` values are authored on the mesh (via `"shader_params"`);
/// every other value is computed fresh each frame by the renderer from
/// current scene/render state -- no mesh field is synthesized for
/// those. Backed by `shader_param_desc::"usage"` (`int32_t`, with an
/// `attr<Enum>()` for Inspector-friendly display).
enum class ShaderParamUsage : int32_t {
  Custom = 0,
  Time = 1,
  CameraPosition = 2,
  ViewportSize = 3,
  PrimaryLightPosition = 4,
  PrimaryLightColor = 5,
  PrimaryLightIntensity = 6,
  ImageRect = 7, ///< The sprite's image on its atlas page: min u, min v, max u, max v.
};

/**
 * @brief One declared scalar/vector uniform parameter slot on a
 *        `shader_asset`, registered as `"ShaderParamDesc"` (no parent --
 *        a plain data record, not an `asset`).
 *
 * Fields (registered by `register_shader_param_desc()`):
 *  - `"name"` (`std::string`) -- the slot's name; also the field key
 *    `rebuild_shader_bindings()` synthesizes on `"shader_params"`
 *    for a `Custom`-usage slot, and the uniform name the authoring shader
 *    source is expected to use.
 *  - `"component_count"` (`int32_t`, 1-4) -- float/vec2/vec3/vec4.
 *  - `"default_value"` (`std::vector<float>`, sized `component_count`).
 *  - `"usage"` (`int32_t`, a `ShaderParamUsage`, default `Custom`).
 *
 * A `shader_asset`'s `"params"` array's *order* defines both this slot's
 * position and the std140 uniform-block member order the geometry pass's
 * fragment shader is expected to declare its parameters in -- see
 * spec/03_assets/DESIGN.md's "Sprite shaders" section.
 */
class shader_param_desc : public bison::cloneable_dynamic<shader_param_desc> {
 public:
  explicit shader_param_desc(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
};

/**
 * @brief One declared *additional* texture sampler slot on a
 *        `shader_asset`, registered as `"ShaderTextureDesc"` (no parent).
 *
 * Every sprite's geometry-pass fragment shader always samples the
 * image's albedo and normal pages first, at fixed sampler bindings
 * 0/1 -- unconditionally, whether or not a shader is assigned, matching the
 * built-in fixed geometry shader's contract exactly
 * (spec/28_unified_deferred_rendering/DESIGN.md section 3.7).
 * `shader_texture_desc` entries declare *further* samplers beyond those
 * two, appended in order starting at binding 2, each authored on the
 * mesh via `"shader_textures"` as a texture path.
 *
 * This fixed-then-custom split (rather than letting a shader freely reorder
 * or omit the standard two) is deliberate: a sprite can fall back to the
 * built-in fragment shader (a shader that fails to compile, or a complete
 * `#version` shader on `sdl3_gl`) by dropping what follows them.
 *
 * Fields (registered by `register_shader_texture_desc()`):
 *  - `"name"` (`std::string`) -- the slot's name; also the field key
 *    synthesized on `"shader_textures"`.
 *
 * A `shader_asset`'s `"textures"` array's *order* defines the sampler
 * binding order (starting at 2) the geometry pass's fragment shader is
 * expected to declare its additional samplers in.
 */
class shader_texture_desc : public bison::cloneable_dynamic<shader_texture_desc> {
 public:
  explicit shader_texture_desc(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
};

/**
 * @brief A sprite shader: a geometry-pass fragment shader resource, registered
 *        as `"ShaderAsset"` in the `"genie"` bison namespace.
 *
 * Customizes only the deferred geometry pass's **fragment** stage --
 * spec/07_rendering/DESIGN.md's "Geometry pass" section's vertex shader/vertex
 * layout and 3-color-target output contract (albedo = rgb + coverage,
 * normal = x, y, emissive, coverage; facing; no depth output --
 * spec/28_unified_deferred_rendering/DESIGN.md sections 3.2 and 3.7) stay
 * fixed and shared. The author writes the body; the generated prelude
 * (`src/render/sprite_shader_prelude.hpp`) declares the interface. Has no effect on the shared lighting
 * pass. Fields (registered by `register_shader_asset()`):
 *  - `"fragment_spv_path"` (`std::string`) -- path, relative to this
 *    manifest's own directory, to pre-compiled SPIR-V for
 *    `sdl3_gpu_renderer`'s fragment stage. The content author compiles this
 *    offline via `glslc` (the same tool genie's own build already requires
 *    for its built-in shaders) -- genie never invokes a shader compiler at
 *    runtime. Empty means this shader has no effect on the SDL3
 *    GPU backend (falls back to the built-in fixed geometry fragment
 *    shader there).
 *  - `"params"` (numeric-indexed array of `shader_param_desc` children) --
 *    declared uniform parameter slots, in binding order.
 *  - `"textures"` (numeric-indexed array of `shader_texture_desc`
 *    children) -- declared texture sampler slots, in binding order.
 *
 * The resolved shader byte/text content (`fragment_spv`) is deliberately **not** a bison field -- like
 * `texture_asset::texture_id_`, it's loaded content, not authoring data,
 * and a large binary payload has no business flowing through bison's
 * generic field/attribute machinery. Held as a plain C++ member instead.
 */
class shader_asset : public asset {
 public:
  explicit shader_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `shader_asset` clone stays a
  ///        `shader_asset` (see `texture_asset::clone_ptr()`'s comment on
  ///        why `cloneable_dynamic<asset>`'s mixin alone isn't enough).
  ///        The C++-only loaded-content members are intentionally not
  ///        copied: they're re-derived from this object's own bison fields
  ///        (the *_path fields), not independent state.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<shader_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /**
   * @brief Decode the binary baked `.shader` manifest at @p resolved_path
   *        (`src/baked/baked_shader.hpp`, written by the `shader` toolchain)
   *        and load its referenced SPIR-V plus the `"params"`/`"textures"`
   *        descriptor arrays.
   *
   * Each `*_path` in the manifest is resolved relative to @p
   * resolved_path's own containing directory (this asset kind has no
   * access to the session's `wish::file_service`/resource_dir from within
   * `load_contents()` -- see `asset::load_contents()`'s doc comment); a
   * sub-path containing `".."` or an absolute root is rejected rather than
   * silently escaping that directory.
   *
   * @return `true` if the manifest decoded and its SPIR-V loaded; `false`
   *         (logged) for a stale or corrupt manifest.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief Pre-compiled SPIR-V bytecode for the SDL3 GPU backend's
  ///        fragment stage, or empty if this shader has no effect there (or
  ///        it hasn't finished loading yet -- see `asset`'s "Thread safety"
  ///        doc comment). Returned by value (not reference) since the
  ///        underlying member may only safely be read under `read_lock()`.
  std::vector<uint8_t> fragment_spv() const {
    auto lk = read_lock();
    return fragment_spv_;
  }

  /// @brief The fragment stage as `#version 330 core` text for
  ///        `sdl3_gl_renderer`, or empty for a complete `#version` shader of
  ///        the older form, which that backend draws with the built-in one
  ///        (spec/63_shader_thumbnails/DESIGN.md section 3.1).
  std::string fragment_glsl() const {
    auto lk = read_lock();
    return fragment_glsl_;
  }

  /// @brief Changes whenever the contents are loaded (pipeline cache key).
  uint64_t revision() const {
    auto lk = read_lock();
    return revision_;
  }

  /// @brief Number of declared parameter slots in `"params"`.
  size_t param_count() const;

  /// @brief The declared parameter slot at index @p i (in declared/binding
  ///        order), or `nullptr` if `"params"` is unset, @p i is
  ///        out-of-range, or the entry isn't a `shader_param_desc`.
  shader_param_desc* param_at(size_t i) const;

  /// @brief Number of declared texture slots in `"textures"`.
  size_t texture_count() const;

  /// @brief The declared texture slot at index @p i (in declared/binding
  ///        order), or `nullptr` if `"textures"` is unset, @p i is
  ///        out-of-range, or the entry isn't a `shader_texture_desc`.
  shader_texture_desc* texture_at(size_t i) const;

 private:
  std::vector<uint8_t> fragment_spv_;
  std::string fragment_glsl_;
  uint64_t revision_ = next_revision();
};

/**
 * @brief Register `shader_param_desc` as `"ShaderParamDesc"` (no parent) in
 *        the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_shader_param_desc();

/**
 * @brief Register `shader_texture_desc` as `"ShaderTextureDesc"` (no
 *        parent) in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_shader_texture_desc();

/**
 * @brief Register `shader_asset` as `"ShaderAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`). Calls
 * `register_shader_param_desc()`/`register_shader_texture_desc()` first.
 */
void register_shader_asset();

} // namespace bdg::genie
