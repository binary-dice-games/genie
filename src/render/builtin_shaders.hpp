// MIT License © 2026 Binary Dice Games
/**
 * @file builtin_shaders.hpp
 * @brief The engine's own shaders as pipeline descriptions: the one place
 *        that pairs a shader's SPIR-V with its GLSL
 *        (spec/07_rendering/DESIGN.md's "Shaders" section).
 */
#pragma once

#include "src/render/deferred_renderer.hpp"

#include <cstdint>
#include <vector>

namespace bdg::genie {

enum class builtin_shader : uint8_t {
  geometry_vert,
  geometry_frag,
  geometry_filter_frag, ///< With mipmaps and pixel-art edges (spec/73_texture_filtering).
  lighting_vert,
  lighting_frag,         ///< Every output and the debug views.
  lighting_targets_frag, ///< Several targets, no debug views.
  lighting_lit_frag,     ///< The lit image only.
  lighting_ambient_frag, ///< The same with ambient lights only.
  aux_vert,
  aux_frag,
  compose_frag,
  region_frag,
  resolve_frag,
  present_frag,
  shadow_stamp_vert,
  shadow_ground_frag,
  shadow_receive_frag,
  shadow_erase_frag,
  shadow_blur_frag,
};

/// @brief The stage and code of @p shader for every compiled-in backend.
///        Sampler and uniform counts are the caller's.
gpu_shader_desc builtin_shader_desc(builtin_shader shader);

/// @brief A pipeline of two built-in shaders reading vertices of @p stride
///        bytes laid out as @p layout.
gpu_pipeline_desc builtin_pipeline_desc(
    builtin_shader vertex, builtin_shader fragment, std::vector<gpu_vertex_attr> layout, uint32_t stride);

/// @brief A pipeline drawing `kFullscreenQuad` with @p fragment.
gpu_pipeline_desc fullscreen_pipeline_desc(builtin_shader fragment);

} // namespace bdg::genie
