// MIT License © 2026 Binary Dice Games
/**
 * @file occlusion_pass.hpp
 * @brief Per-frame light occlusion for spec/50_light_occlusion/DESIGN.md
 *        section 3.3-3.4: builds one visibility row per occluded light from
 *        the gathered occluder edges (cached while nothing changed) and keeps
 *        them in one dynamic RGBA8 texture the lighting pass samples.
 */
#pragma once

#include "src/core/hash.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/occlusion_map.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Runtime occlusion quality (`render.occlusion_quality`).
enum class occlusion_quality : uint8_t { Off, Hard, Soft, High };

/// @brief Parses `render.occlusion_quality` (`"off"`, `"hard"`, `"soft"`,
///        `"high"`); anything else is `Soft`.
occlusion_quality parse_occlusion_quality(const std::string& text);

/// @brief Taps of the soft-edge filter for @p q (1, 5 or 13).
int occlusion_taps(occlusion_quality q);

/// @brief Most rows of the map: one per light of the lighting pass, then one
///        per viewer of the sight buffer (spec/52_visibility).
inline constexpr int kMaxOcclusionRows = 20;

/// @brief One light that wants occluders, in the reference-plane view space
///        the lighting pass works in (edges already mapped there).
struct occlusion_light {
  /// Whose row this is, so that it keeps its row (and the cached one) when
  /// others come and go (spec/66 LGT-4); 0: by position in the list.
  uint64_t id = 0;
  bool directional = false;
  vec2 position{};           ///< Point: the floor point.
  float range = 0.0f;        ///< Point: reach (the light's outer radius).
  vec2 travel{0.0f, 1.0f};   ///< Directional: unit direction the light travels.
  rect view{};               ///< Directional: ground bounds of the view.
  float max_distance = 1024.0f; ///< Directional: how far upstream occluders count.
  uint32_t mask = 1;
  /// Names what @p edges would hold (0: unknown): while it and the light stay
  /// the same, `occlusion_row_kept()` tells that they need not be gathered.
  uint64_t edge_source = 0;
  std::vector<occlusion::edge> edges;
};

/// @brief What the lighting pass needs to sample one light's row.
struct occlusion_row {
  int row = -1;                          ///< -1: the light is not occluded this frame.
  float reach = 1.0f;                    ///< Distances in the row are normalised by this.
  occlusion::directional_frame frame{};  ///< Directional only.
  size_t edge_count = 0;
  bool dropped_edges = false;
};

/// @brief Result of `build_occlusion_rows()`.
struct occlusion_result {
  ImTextureID texture{};            ///< Null when no row exists or the texture is not ready.
  std::vector<occlusion_row> rows;  ///< One per input light, same order.
  int rows_built = 0;               ///< Rows recomputed this call.
  bool uploaded = false;            ///< Rows were uploaded this call.
};

/// @brief What decides a row besides its light.
struct occlusion_params {
  int samples = 1024;      ///< Row length (`render.occlusion_resolution`).
  float bias = 1.0f;       ///< `render.occlusion_bias`.
  size_t max_edges = 4096; ///< Edge cap per light (`render.occlusion_max_edges`).
};

/// @brief `occlusion_light::edge_source` for the edges a layer's index gives
///        within @p bounds on @p level, mapped to view space by @p to_view (an affine
///        map).
template <class ToView>
uint64_t occlusion_edge_source(uint64_t occluder_revision, const rect& bounds, const ToView& to_view, int32_t level) {
  const vec2 o = to_view(vec2{0.0f, 0.0f}), x = to_view(vec2{1.0f, 0.0f}), y = to_view(vec2{0.0f, 1.0f});
  const float values[10] = {bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y, o.x, o.y, x.x, x.y, y.x, y.y};
  const uint64_t seed =
      hash_combine(hash_combine(kHashSeed, occluder_revision), static_cast<uint64_t>(static_cast<uint32_t>(level)));
  return hash_bytes(values, sizeof values, seed) | 1u;
}

/// @brief Whether `build_occlusion_rows()` will reuse the row that @p light
///        has in this view, whatever is in `light.edges`.
bool occlusion_row_kept(deferred_capable_renderer& gpu, uint64_t state_key, const occlusion_light& light,
    const occlusion_params& params);

/**
 * @brief Builds (or reuses) the row of every light of @p lights and uploads
 *        those that changed.
 *
 * Rows whose edges, pose and mask are unchanged since the last call with the
 * same @p state_key are kept, so a static scene costs one hash per light and
 * no upload; otherwise only the rows that changed are uploaded. At most
 * `kMaxOcclusionRows` lights get a row; the rest come back with `row == -1`.
 * @param state_key  Identifies the viewport (one map texture each).
 */
occlusion_result build_occlusion_rows(deferred_capable_renderer& gpu, uint64_t state_key,
    std::vector<occlusion_light>& lights, const occlusion_params& params);

} // namespace bdg::genie
