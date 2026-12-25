// MIT License © 2026 Binary Dice Games
/**
 * @file post_shader_prelude.hpp
 * @brief The generated declarations every post-processing pass shader is
 *        wrapped in (spec/34_post_processing/DESIGN.md section 5.4), in the
 *        two GLSL dialects genie compiles: `#version 450` for SPIR-V
 *        (`sdl3_gpu_renderer`) and `#version 330 core` for
 *        `sdl3_gl_renderer` (rewritten to ES 3.00 by
 *        `gl_gbuffer_shaders::to_gles300()` on the GLES profile).
 *
 * Shared by the `postfx` toolchain (which bakes effects) and the renderer
 * (which packs the matching uniform block and builds the engine's own
 * passes). Pure C++: no wish, SDL or GPU dependency.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::post {

/// @brief Version of the prelude's uniform-block layout. Baked manifests
///        record it; `post_effect_asset::load_contents()` rejects any other
///        value so a stale bake never reads shifted uniforms.
inline constexpr int32_t kPreludeVersion = 1;

/// @brief Lights in the uniform block (`pp_lights`), as in the lighting pass.
inline constexpr int kMaxPostLights = 16;

/// @brief Samplers one pass may bind (DESIGN section 3.1 limits).
inline constexpr int kMaxPassInputs = 16;

/// @brief Passes one effect may declare.
inline constexpr int kMaxEffectPasses = 8;

/// @brief The GLSL dialect a pass shader is generated for.
enum class dialect { glsl450, glsl330 };

/// @brief One declared effect parameter: 1-4 floats, std140-packed after
///        the built-in block members in declaration order.
struct param_decl {
  std::string name;
  int32_t components = 1;
};

/**
 * @brief The built-in part of the uniform block, as std140 bytes. Field
 *        order and meaning mirror the `PostUniforms` block the prelude
 *        declares; every member is a `vec4` so the C++ and GLSL layouts
 *        match without padding rules. The effect's parameters follow at
 *        `sizeof(frame_uniforms)`.
 */
struct frame_uniforms {
  float output_size[4];    ///< pp_output_size: w, h, 1/w, 1/h of this pass's target.
  float source_size[4];    ///< pp_source_size: of the `source` input.
  float scene_size[4];     ///< pp_scene_size: of the scene (internal resolution).
  float viewport_size[4];  ///< pp_viewport_size: of the Viewport on screen.
  float time[4];           ///< pp_time: game seconds, real seconds, delta, frame index.
  float camera[4];         ///< pp_camera: x, y, zoom, orthographic size.
  float prev_camera[4];    ///< pp_prev_camera: last frame's pp_camera.
  float pointer[4];        ///< pp_pointer: uv x, uv y, buttons bitmask, inside (0/1).
  float misc[4];           ///< pp_misc: slot weight, history valid, random seed, hdr (0/1).
  float distance_range[4]; ///< pp_distance_range: near, far, 0, 0.
  float light_count[4];    ///< pp_light_count: x = number of valid pp_lights entries.
  /// pp_lights[2 * i]: uv x, uv y, radius (uv, of height), type (0 point,
  /// 1 directional, 2 ambient); pp_lights[2 * i + 1]: rgb * intensity, 0.
  float lights[2 * kMaxPostLights][4];
};
static_assert(sizeof(frame_uniforms) % 16 == 0, "frame_uniforms must stay a whole number of std140 vec4s");

/// @brief Byte offset of each parameter in the uniform block (after
///        `frame_uniforms`), std140: float 4-aligned, vec2 8, vec3/vec4 16.
std::vector<size_t> param_offsets(const std::vector<param_decl>& params);

/// @brief Total uniform block size for @p params, rounded up to 16 bytes.
size_t uniform_block_size(const std::vector<param_decl>& params);

/// @brief Whether @p name is a built-in frame input (DESIGN section 3.3):
///        `source`, `scene`, `albedo`, `normal`, `light`, `motion`,
///        `depth`, `mask`, `history0`..`history3`, `feedback`.
bool is_builtin_input(const std::string& name);

/// @brief Whether @p name names an earlier pass (`pass:<name>`).
bool is_pass_input(const std::string& name);

/// @brief The sampler's GLSL name: `pass:glow` -> `pass_glow`, others as is.
std::string sampler_glsl_name(const std::string& input);

/// @brief Whether @p name is usable as a parameter, texture or pass name: a
///        GLSL identifier not starting with the reserved `pp_`, `genie_`,
///        `gl_` prefixes and not a built-in input name.
bool is_valid_declared_name(const std::string& name);

/// @brief Whether @p name is a plain GLSL identifier of at most 48
///        characters, free of the reserved `__`.
bool is_glsl_identifier(const std::string& name);

/// @brief `float`, `vec2`, `vec3` or `vec4` for 1-4 @p components.
const char* glsl_type(int32_t components);

/// @brief GLSL helpers every prelude offers, here and in
///        `sprite_shader_prelude.hpp`: `genie_luma`, `genie_hash`,
///        `genie_noise`.
const char* shared_helpers();

/// @brief What one pass's prelude needs.
struct pass_options {
  /// Sampler names in binding order (built-in inputs, `pass:<name>`, or a
  /// declared texture's name).
  std::vector<std::string> inputs;
  std::vector<param_decl> params;
  /// The effect's last pass: `pp_finish()` applies the slot weight against
  /// `source`, which this pass must therefore bind (see
  /// `with_required_inputs()`).
  bool last_pass = true;
};

/// @brief @p inputs plus `source` appended when @p last_pass and absent
///        (`pp_finish()` samples it). The toolchain stores the result as the
///        pass's binding list, so the renderer binds exactly these.
std::vector<std::string> with_required_inputs(std::vector<std::string> inputs, bool last_pass);

/// @brief The full fragment shader for one pass: the prelude for
///        @p target, a `#line 1` reset, then @p author_source.
std::string build_pass_shader(dialect target, const pass_options& options, const std::string& author_source);

/// @brief Number of lines the prelude adds before @p author_source in
///        `build_pass_shader()` (diagnostics). Includes the `#line` line.
int prelude_line_count(dialect target, const pass_options& options);

} // namespace bdg::genie::post
