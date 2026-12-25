// MIT License © 2026 Binary Dice Games
/**
 * @file sprite_shader_prelude.hpp
 * @brief The generated declarations a sprite shader's body is wrapped in
 *        (spec/62_shader_thumbnails/DESIGN.md section 3.1), in the two GLSL
 *        dialects genie compiles: `#version 450` for SPIR-V
 *        (`sdl3_gpu_renderer`) and `#version 330 core` for
 *        `sdl3_gl_renderer` (rewritten to ES 3.00 by
 *        `gl_gbuffer_shaders::to_gles300()` on the GLES profile).
 *
 * Shared by the `shader` toolchain, which bakes sprite shaders, and the
 * renderer, which binds them. Pure C++: no wish, SDL or GPU dependency.
 */
#pragma once

#include "src/render/post_shader_prelude.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie::sprite_shader {

/// @brief Version of the interface between the prelude and the engine: the
///        varyings of `geometry.vert.glsl`/`kGeometryVertSrc` and the
///        G-buffer outputs. Baked manifests record it;
///        `shader_asset::load_contents()` rejects any other value.
inline constexpr int32_t kPreludeVersion = 1;

/// @brief The prelude's uniform block (`gpu_shader_desc::glsl_uniform_block`).
inline constexpr std::string_view kUniformBlock = "SpriteUniforms";

/// @brief What one shader's prelude needs.
struct options {
  std::vector<post::param_decl> params; ///< Uniform members, in block order.
  std::vector<std::string> textures;    ///< Extra samplers, bindings 2 and up.
};

/// @brief Every sampler's GLSL name in binding order: `albedo_tex`,
///        `normal_tex`, then @p textures.
std::vector<std::string> sampler_names(const std::vector<std::string>& textures);

/// @brief Whether @p name can name a parameter or texture: a GLSL identifier
///        without a reserved prefix (`genie_`, `gl_`) that the prelude does
///        not declare itself.
bool is_valid_declared_name(const std::string& name);

/// @brief Whether @p source is a complete shader of the older form: its
///        first token after comments is `#version`. Those are compiled as
///        they are, for SPIR-V only.
bool is_complete_shader(std::string_view source);

/// @brief The full fragment shader: the prelude for @p target, a `#line 1`
///        reset, then @p author_source.
std::string build_shader(post::dialect target, const options& opts, const std::string& author_source);

} // namespace bdg::genie::sprite_shader
