// MIT License © 2026 Binary Dice Games
/**
 * @file genie_shaders.hpp
 * @brief Accessors for the deferred rendering pipeline's embedded SPIR-V
 *        shader bytecode (spec/07_rendering/DESIGN.md's "Shaders" section),
 *        compiled at build time from src/imgui/shaders/*.glsl by
 *        cmake/CompileShader.cmake.
 *
 * Only compiled/linked when GENIE_ENABLE_SDL3_GPU is ON (requires `glslc`).
 * `render_viewport_deferred()` (genie_ui_renderer.cpp) only calls these
 * functions from within its own `#ifdef GENIE_SDL3_GPU_ENABLED` branch, so
 * a default build (GENIE_ENABLE_SDL3_GPU=OFF) never needs a shader
 * compiler at all.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace bdg::genie {

const std::vector<uint8_t>& geometry_vert_spv();
const std::vector<uint8_t>& geometry_frag_spv();
const std::vector<uint8_t>& geometry_filter_frag_spv();
const std::vector<uint8_t>& lighting_vert_spv();
const std::vector<uint8_t>& lighting_frag_spv();
const std::vector<uint8_t>& lighting_targets_frag_spv();
const std::vector<uint8_t>& lighting_lit_frag_spv();
const std::vector<uint8_t>& lighting_ambient_frag_spv();
const std::vector<uint8_t>& shadow_stamp_vert_spv();
const std::vector<uint8_t>& shadow_stamp_ground_frag_spv();
const std::vector<uint8_t>& shadow_stamp_receive_frag_spv();
const std::vector<uint8_t>& shadow_erase_frag_spv();
const std::vector<uint8_t>& shadow_blur_frag_spv();
/// Post-processing built-in passes (spec/34_post_processing/DESIGN.md section 4).
const std::vector<uint8_t>& post_compose_frag_spv();
const std::vector<uint8_t>& post_resolve_frag_spv();
const std::vector<uint8_t>& post_present_frag_spv();
const std::vector<uint8_t>& post_region_frag_spv();
const std::vector<uint8_t>& aux_vert_spv();
const std::vector<uint8_t>& aux_frag_spv();

} // namespace bdg::genie
