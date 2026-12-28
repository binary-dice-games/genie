// MIT License © 2026 Binary Dice Games
/**
 * @file frame_lights.hpp
 * @brief Collects what lights one view of a scene: the lighting pass's
 *        uniforms, the shadow lights, and the occlusion and sight textures.
 */
#pragma once

#include "src/imgui/render_settings.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/viewport_pipelines.hpp"

#include <imgui.h>

#include <cstdint>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie {
class asset_manager;
class deferred_capable_renderer;
class scene;
} // namespace bdg::genie

namespace bdg::genie::viewport {

/// @brief The view to light.
struct light_request {
  const view_2d& view; ///< At render size.
  const render_settings& settings;
  uint64_t state_key = 0;           ///< Whose occlusion rows and sight window.
  asset_manager* assets = nullptr;
  float debug_view = 0.0f;          ///< `gpu_lighting_uniforms::debug_view`.
  bool sight = false;               ///< Fill the sight buffer's inputs...
  uint32_t sight_mask = 0xFFFFFFFFu; ///< ...for the viewers sharing a bit with this.
  bool white_if_unlit = false;      ///< A scene without lights gets a white ambient one.
  bool measured = false;            ///< Count into the performance monitor.
};

struct frame_lights {
  gpu_lighting_uniforms uniforms{};
  std::vector<shadow_light> shadows; ///< At most `kMaxShadowLights`.
  ImTextureID occlusion{};           ///< Null: no light is occluded.
  ImTextureID sight_window{};        ///< Null: no vision map.

  /// @brief The first light, for `PrimaryLight*` shader parameters, or null.
  const gpu_light_uniform* primary() const {
    return uniforms.light_count > 0 ? &uniforms.lights[0] : nullptr;
  }
};

/// @brief The lights of @p sc for @p request. When more are visible than the
///        pass takes, those out of view give way first, then the weakest
///        (spec/66 LGT-1).
frame_lights collect_frame_lights(deferred_capable_renderer& gpu, scene& sc, const light_request& request);

} // namespace bdg::genie::viewport

#endif
