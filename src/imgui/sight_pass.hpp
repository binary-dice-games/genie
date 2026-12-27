// MIT License © 2026 Binary Dice Games
/**
 * @file sight_pass.hpp
 * @brief What the lighting pass needs to draw the `sight` buffer
 *        (spec/52_visibility/DESIGN.md section 3.6): the viewers that feed the
 *        picture, their occlusion rows and the ground window texture holding
 *        the vision map over the view. Render thread only.
 */
#pragma once

#include "src/imgui/occlusion_pass.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace bdg::genie {

class asset_manager;
class frame_occluders;
class scene;

/// @brief Most viewers that feed the picture, nearest the camera first.
inline constexpr int kMaxSightViewers = 4;

/// @brief Mirrors `sight_viewer` of `lighting.frag.glsl` (std140).
struct gpu_sight_viewer {
  float pos_x, pos_y, range, near_radius;
  float facing_x, facing_y, cos_half_fov, requires_light;
  float occ_row, occ_softness, occ_reach, light_threshold;
};

/// @brief Mirrors the sight members closing `LightingUniforms` (std140).
struct gpu_sight_uniforms {
  int32_t enabled = 0;      ///< Write the third output.
  int32_t viewer_count = 0;
  int32_t has_map = 0;      ///< The ground window holds a vision map.
  int32_t taps = 1;
  float window_x = 0, window_y = 0, window_w = 1, window_h = 1;
  gpu_sight_viewer viewers[kMaxSightViewers] = {};
};
static_assert(sizeof(gpu_sight_uniforms) % 16 == 0, "std140 groups");

/// @brief Which `occlusion_light` each viewer's row comes from.
struct sight_rows {
  int light_index[kMaxSightViewers] = {-1, -1, -1, -1};
};

/**
 * @brief Fills @p out with the viewers of @p sc sharing a bit with @p mask and
 *        appends to @p lights one entry per viewer that has occluders.
 *
 * Positions are in the reference-plane view space of @p base, like lights.
 * @param row_kept  Asked with a viewer's entry before its edges are gathered:
 *                  true when its row is still the one built (its edges then
 *                  stay empty). Empty: always gather.
 */
sight_rows gather_sight_viewers(
    scene& sc,
    asset_manager* assets,
    const view_2d& base,
    uint32_t mask,
    std::vector<occlusion_light>& lights,
    gpu_sight_uniforms& out,
    frame_occluders& occluders,
    const std::function<bool(const occlusion_light&)>& row_kept = {});

/// @brief Writes the rows built for the appended lights into @p out.
void apply_sight_rows(
    const sight_rows& rows,
    const std::vector<occlusion_light>& lights,
    const occlusion_result& built,
    gpu_sight_uniforms& out);

/**
 * @brief Resamples the first vision map of @p mask over the view of @p base
 *        (red = explored, green = recency) and sets the window of @p out.
 *
 * Re-uploads only when the map, the window or the recency step changed.
 * @return The texture, or null (without a map, or before it is ready).
 */
ImTextureID update_sight_window(
    deferred_capable_renderer& gpu,
    uint64_t state_key,
    scene& sc,
    asset_manager* assets,
    const view_2d& base,
    uint32_t mask,
    gpu_sight_uniforms& out);

} // namespace bdg::genie
