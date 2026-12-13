// MIT License © 2026 Binary Dice Games
/**
 * @file mesh_slicing.hpp
 * @brief The pieces a `SpriteComponent` draws in its `Sliced`/`Tiled` draw
 *        modes and with a fill (spec/44_game_ui/DESIGN.md sections 9.1 and
 *        9.2): pure geometry, shared by the renderer, the quad tree and
 *        tests.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace bdg::genie {

/// @brief `SpriteComponent::"draw_mode"`.
enum class mesh_draw_mode { simple, sliced, tiled };
/// @brief How a nine-slice centre or edge covers its span.
enum class slice_span { stretch, tile, hidden };
/// @brief `SpriteComponent::"fill_method"`.
enum class fill_method { none, horizontal, vertical, radial90, radial180, radial360 };
/// @brief `SpriteComponent::"fill_origin"`: a side (horizontal, vertical,
///        radial 180 and 360) or a corner (radial 90).
enum class fill_origin { left, right, top, bottom, top_left, top_right, bottom_left, bottom_right };

/// @brief Most pieces one mesh may produce; past it, tiling stretches.
inline constexpr std::size_t kMaxMeshPieces = 4096;

/**
 * @brief One drawn piece: corners top-left, top-right, bottom-right,
 *        bottom-left in the mesh's local space (+y down), and their UVs
 *        normalized within the image (`(0, 0)` its top-left). A triangle
 *        (radial fill) repeats its last corner.
 */
struct mesh_piece {
  std::array<vec2, 4> p{};
  std::array<vec2, 4> uv{};

  /// @brief The axis-aligned bounds of the corners.
  rect bounds() const;
};

/// @brief Everything the pieces depend on.
struct mesh_slice_params {
  mesh_draw_mode mode = mesh_draw_mode::simple;
  float width = 0.0f;
  float height = 0.0f;
  vec2 pivot{0.5f, 0.5f};
  int grid_cols = 1; ///< `Simple` only.
  int grid_rows = 1;
  /// Border in image pixels: left, top, right, bottom.
  std::array<float, 4> border{};
  float border_scale = 1.0f; ///< Local units per image pixel of the borders and tiles.
  slice_span center = slice_span::stretch;
  slice_span edges = slice_span::stretch; ///< `hidden` reads as `stretch`.
  vec2 image_size{0.0f, 0.0f}; ///< Pixels; 0 = unknown (draws as `Simple`).
  fill_method fill = fill_method::none;
  fill_origin origin = fill_origin::left;
  float amount = 1.0f;
  bool clockwise = true;

  bool operator==(const mesh_slice_params&) const = default;
};

/**
 * @brief The pieces of a mesh. `Simple` without a fill gives the
 *        `grid_cols` x `grid_rows` grid (row-major). `Sliced` gives up to
 *        nine pieces (none of zero size; corners at border x
 *        `border_scale`, shrunk proportionally when the mesh is smaller
 *        than two borders), with tiled edges or centre when asked.
 *        `Tiled` repeats the image (its centre, with borders) at
 *        `image_size` x `border_scale`. A horizontal or vertical fill crops
 *        every piece; a radial fill (`Simple` only, the grid ignored) is a
 *        fan of triangles around its origin. `amount` <= 0 gives nothing.
 */
std::vector<mesh_piece> build_mesh_pieces(const mesh_slice_params& params);

} // namespace bdg::genie
