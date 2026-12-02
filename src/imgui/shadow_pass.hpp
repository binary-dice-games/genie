// MIT License © 2026 Binary Dice Games
/**
 * @file shadow_pass.hpp
 * @brief The shadow pass of spec/33_2d_shadows/DESIGN.md: casters and
 *        receivers recorded while the geometry draw list is built, rendered
 *        into a half-resolution shadow mask (one channel per shadow light),
 *        optionally blurred, then sampled by the lighting pass.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/shadow_projection.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

class mesh_component;

/// @brief Most lights that cast shadows in one viewport (one mask channel each).
inline constexpr int kMaxShadowLights = 4;

/// @brief Runtime shadow quality (`render.shadow_quality`).
enum class shadow_quality : uint8_t { Off, Hard, Soft };

/// @brief Parses `render.shadow_quality` (`"off"`, `"hard"`, `"soft"`);
///        anything else is `Soft`.
shadow_quality parse_shadow_quality(const std::string& text);

/// @brief A sprite card that casts a shadow: its silhouette and its place on
///        the floor (DESIGN 3.1). Lengths are world units after the object's
///        scale.
struct shadow_caster {
  const void* owner = nullptr; ///< The owning object (identity, for "no self shadow").
  vec2 base{};                 ///< The pivot on the floor.
  float u0 = 0, u1 = 0;        ///< Lateral extent of the card around the base.
  float z_bottom = 0, z_top = 0; ///< Card height range, `0 <= z_bottom < z_top`.
  float uv_u0 = 0, uv_u1 = 1;  ///< Texture u at `u0` / `u1`.
  float uv_v_bottom = 1, uv_v_top = 0; ///< Texture v at `z_bottom` / `z_top`.
  ImTextureID albedo{};        ///< Image whose alpha is the silhouette.
};

/// @brief A drawn sprite cell, recorded in draw order. Upright cells hide the
///        floor shadow behind them and, when they receive, get their own.
struct shadow_receiver {
  const void* owner = nullptr;
  transform2d world{};         ///< Object world transform.
  rect local{};                ///< The cell's local rect.
  vec2 uv_min{}, uv_max{};     ///< The cell's uv rect in @p albedo.
  ImTextureID albedo{};
  bool receives = true;
  bool flat = false;           ///< Floor decal: receives floor stamps only, hides nothing.
};

/// @brief Everything recorded for one layer, in that layer's draw order.
struct shadow_layer {
  view_2d view;                       ///< The layer's view (world -> clip).
  std::vector<shadow_caster> casters; ///< Casters in reach of the viewport.
  std::vector<shadow_receiver> cells; ///< Drawn cells, back to front.
};

/// @brief A selected shadow light.
struct shadow_light {
  shadow::light_desc desc;   ///< Position/height/direction in layer world space.
  int channel = 0;           ///< Mask channel 0-3.
  float softness_world = 0;  ///< Penumbra width, world units.
};

/// @brief Per-frame settings of the shadow pass.
struct shadow_pass_params {
  int width = 0;             ///< Full viewport size in pixels.
  int height = 0;
  float scale = 0.5f;        ///< Mask resolution relative to the viewport.
  float zoom = 1.0f;         ///< Base camera zoom (world -> pixel).
  shadow_quality quality = shadow_quality::Soft;
  int max_casters = 256;     ///< Per light and layer; the nearest are kept.
};

/// @brief What `render_shadow_pass()` produced.
struct shadow_pass_result {
  ImTextureID mask{};  ///< The mask the lighting pass samples (valid if `rendered`).
  gpu_target_group mask_group{}; ///< The target holding @p mask (for `read_gpu_target()` in tests).
  bool rendered = false;
  int passes = 0;      ///< GPU passes issued (mask + blur).
  int stamps = 0;      ///< Ground and receiver stamp draws.
  int erases = 0;      ///< Erase draws.
};

/// @brief Builds the caster record of a drawn mesh cell, or false when the
///        mesh does not cast (`cast_shadows` off, `Flat`, or no height).
///        @p uv_min/@p uv_max are the cell's uv rect in @p albedo.
bool make_shadow_caster(const mesh_component& mesh, int cell_index, const transform2d& world, const void* owner,
    vec2 uv_min, vec2 uv_max, ImTextureID albedo, shadow_caster& out);

/// @brief Builds the receiver record of a drawn mesh cell.
shadow_receiver make_shadow_receiver(const mesh_component& mesh, int cell_index, const transform2d& world,
    const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo);

/// @brief Renders the shadow mask for @p lights over @p layers (DESIGN 3.3,
///        3.5): ground stamps, then per upright cell in draw order an erase
///        and the shadows falling on it, then the blur passes when some light
///        is soft. Returns `rendered == false` (and issues no pass) when there
///        are no lights, no casters or the quality is `Off`.
shadow_pass_result render_shadow_pass(deferred_capable_renderer& gpu, const std::vector<shadow_layer>& layers,
    const std::vector<shadow_light>& lights, const shadow_pass_params& params);

} // namespace bdg::genie
