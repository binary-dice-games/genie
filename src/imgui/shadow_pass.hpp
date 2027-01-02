// MIT License © 2026 Binary Dice Games
/**
 * @file shadow_pass.hpp
 * @brief The shadow pass of spec/33_2d_shadows/DESIGN.md: casters and
 *        receivers recorded while the geometry draw list is built, rendered
 *        into a half-resolution shadow mask (one channel per shadow light),
 *        optionally blurred, then sampled by the lighting pass.
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/shadow_projection.hpp"
#include "src/scene/shown_image.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

class sprite_component;
class tilemap_component;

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
  uint64_t part = 0;           ///< Card within @p owner (a tile; 0 for a mesh): one card never shadows itself.
  vec2 base{};                 ///< The pivot on the floor.
  vec2 axis{1.0f, 0.0f};       ///< Unit ground direction of the card's base line.
  float u0 = 0, u1 = 0;        ///< Lateral extent of the card around the base.
  float z_bottom = 0, z_top = 0; ///< Card height range, `0 <= z_bottom < z_top`.
  float uv_u0 = 0, uv_u1 = 1;  ///< Texture u at `u0` / `u1`.
  float uv_v_bottom = 1, uv_v_top = 0; ///< Texture v at `z_bottom` / `z_top`.
  ImTextureID albedo{};        ///< Image whose alpha is the silhouette.
  float alpha = 1.0f;          ///< How opaque the card is drawn: a fading one casts a fading shadow.
  /// The face of a block (spec/71_block_shapes DESIGN 5.4) instead of a card:
  /// any quad, all of one block's thrown from the same `base`. The card fields
  /// then only bound it.
  bool solid = false;
  vec2 at[4]{};                ///< Corners around `base`: TL, TR, BR, BL.
  float z[4]{};                ///< Their heights.
  vec3 normal{};               ///< Outward: ground x, y and up. Only lit faces cast.
  float v[4]{};                ///< Texture v of the corners.
  /// The picture of a building (spec/75_buildings DESIGN 4.7): a `solid` whose
  /// `at` is its footprint. Its face stands across the middle of that, turned to
  /// each light (`shadow::footprint_line`), so no light shines along it.
  bool picture = false;
  float over[2]{0.0f, 1.0f};   ///< Where the picture starts and ends, in shares of that line.
};

/// @brief A drawn sprite cell, recorded in draw order. Upright cells hide the
///        floor shadow behind them and, when they receive, get their own.
struct shadow_receiver {
  const void* owner = nullptr;
  uint64_t part = 0;           ///< Matches `shadow_caster::part`.
  transform2d world{};         ///< Card world transform; its origin is the card's base on the floor.
  rect local{};                ///< The cell's local rect.
  vec2 uv_min{}, uv_max{};     ///< The cell's uv rect in @p albedo.
  ImTextureID albedo{};
  bool receives = true;
  bool flat = false;           ///< Floor decal: receives floor stamps only, hides nothing.
  /// With @p quad, the floor shadows this cell hides are erased over these
  /// clip positions (TL, TR, BR, BL of the uv rect) with these clip w, for a
  /// surface that is no billboard (a raised floor).
  bool quad = false;
  vec2 quad_clip[4]{};
  float quad_w[4]{1.0f, 1.0f, 1.0f, 1.0f};
  /// Ground direction of the card's base line, left to right as seen from its
  /// front (view space). Anything but (1, 0) is a wall of an isometric view:
  /// @p world and @p local are then in the wall's own plane, x along the axis.
  vec2 axis{1.0f, 0.0f};
  /// How opaque the cell is drawn: scales what it hides and what falls on it.
  float alpha = 1.0f;
};

/// @brief Everything recorded for one layer, in that layer's draw order.
struct shadow_layer {
  view_2d view;                       ///< The layer's view (world -> clip).
  std::vector<shadow_caster> casters; ///< Casters in reach of the viewport.
  std::vector<shadow_receiver> cells; ///< Drawn cells, back to front.
  float object_alpha = 1.0f;          ///< Opacity of the object being recorded.

  /// @brief Records @p cell of the current object, itself drawn at @p alpha.
  void receive(shadow_receiver cell, float alpha = 1.0f) {
    cell.alpha = object_alpha * alpha;
    cells.push_back(cell);
  }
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
  int max_casters = 256;     ///< Per light and layer, block faces 16 times as many; the nearest are kept.
  int texture_slots = 16;    ///< Textures one draw may hold ("render.batch_textures").
};

/// @brief What `render_shadow_pass()` produced.
struct shadow_pass_result {
  ImTextureID mask{};  ///< The mask the lighting pass samples (valid if `rendered`).
  gpu_target_group mask_group{}; ///< The target holding @p mask (for `read_gpu_target()` in tests).
  bool rendered = false;
  int passes = 0;      ///< GPU passes issued (mask + blur).
  int stamps = 0;      ///< Caster shadows stamped, on the floor or on a receiver.
  int tested = 0; ///< Pairs of a caster and a receiver looked at: what the pass costs.
  int erases = 0;      ///< Cells erased from the floor shadow.
  int draws = 0;       ///< Draw calls issued, blur passes included.
};

/// @brief Builds the caster record of a drawn mesh cell, or false when the
///        mesh does not cast (`cast_shadows` off, `Flat`, or no height).
///        @p uv_min/@p uv_max are the cell's uv rect in @p albedo.
///        @p floor_offset is the object's floor pivot (pose `"sort_offset"`):
///        the card stands on that point instead of the origin. @p shown is
///        what the view shows of a directional sprite.
bool make_shadow_caster(const sprite_component& mesh, int cell_index, const transform2d& world, const void* owner,
    vec2 uv_min, vec2 uv_max, ImTextureID albedo, shadow_caster& out, vec2 floor_offset = {},
    const shown_sprite_image& shown = {});

/// @brief Builds the receiver record of a drawn mesh cell.
///        @p floor_offset and @p shown as for `make_shadow_caster()`.
shadow_receiver make_shadow_receiver(const sprite_component& mesh, int cell_index, const transform2d& world,
    const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo, vec2 floor_offset = {},
    const shown_sprite_image& shown = {});

/// @brief The `part` identity of the card of tile @p cell (never 0).
uint64_t tile_shadow_part(tile_coord cell);

/// @brief The world transform of the card of a tile drawn at @p tile_local
///        (map-local image rect) by a map at @p map_world: the map's
///        transform with its origin moved to the tile's base, the
///        bottom-centre of its image rect (DESIGN 5.3).
///        With @p flip_y (a map mirrored upside down) the base is the local top
///        edge and the y axis is un-mirrored.
transform2d tile_card_world(const transform2d& map_world, const rect& tile_local, bool flip_y = false);

/// @brief Builds the caster record of a drawn tile of @p map, or false when
///        the map does not cast (`cast_shadows` off, `Flat`, or no height).
///        @p owner is the map's object; @p uv_min/@p uv_max the tile image's
///        uv rect in @p albedo.
bool make_tile_shadow_caster(const tilemap_component& map, tile_coord cell, const rect& tile_local,
    const transform2d& map_world, const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo,
    shadow_caster& out);

/// @brief Builds the receiver record of a drawn tile of @p map (flat unless
///        the map is `Upright`).
shadow_receiver make_tile_shadow_receiver(const tilemap_component& map, tile_coord cell, const rect& tile_local,
    const transform2d& map_world, const void* owner, vec2 uv_min, vec2 uv_max, ImTextureID albedo);

/// @brief The `part` of the block in @p cell at @p level: none of its faces
///        shadows another.
uint64_t block_shadow_part(tile_coord cell, int32_t level);

/// @brief Builds the caster of one face of a block, clockwise from outside, in
///        view space. @p centre is the cell's, on the ground.
shadow_caster make_block_shadow_caster(const std::array<vec2, 4>& ground, const std::array<float, 4>& heights,
    vec3 normal, vec2 centre, const void* owner, uint64_t part, ImTextureID white);

/// @brief Builds the caster of a building's picture (`shadow_caster::picture`).
///        False when nothing of it is above the ground.
/// @param footprint  Corners of its box on the ground, in order, in view space.
/// @param foot    The ground point the picture stands on, in view space.
/// @param card    The picture from there: screen right and down.
/// @param bottom  Height of @p foot above the ground.
/// @param squash  `view_2d::ground_squash()`: how deep the picture shows the
///                footprint. The caster's ground line runs across the middle of it.
/// @param uv      Of @p card in @p albedo.
bool make_picture_shadow_caster(const std::array<vec2, 4>& footprint, vec2 foot, const rect& card, float bottom,
    float squash, const rect& uv, const void* owner, uint64_t part, ImTextureID albedo, shadow_caster& out);

/// @brief Builds the card of a wall face standing on the ground segment
///        @p left to @p right (view space), spanning heights @p bottom to
///        @p top. @p u_left/@p u_right are the image's u at each end. False for
///        an empty segment or height (spec/53_view_directions DESIGN 3.7).
bool make_wall_shadow_caster(vec2 left, vec2 right, float bottom, float top, const void* owner, uint64_t part,
    float u_left, float u_right, float v_bottom, float v_top, ImTextureID albedo, shadow_caster& out);

/// @brief Whether a receiver record changes the mask at all: upright cells
///        and cells that opt out of receiving do (DESIGN 3.3); a receiving
///        flat cell is the plain floor and needs no record.
inline bool shadow_receiver_matters(const shadow_receiver& r) {
  return !r.flat || !r.receives;
}

/// @brief Renders the shadow mask for @p lights over @p layers (DESIGN 3.3,
///        3.5): ground stamps, then per upright cell in draw order an erase
///        and the shadows falling on it, then the blur passes when some light
///        is soft. Returns `rendered == false` (and issues no pass) when there
///        are no lights, no casters or the quality is `Off`.
shadow_pass_result render_shadow_pass(deferred_capable_renderer& gpu, const std::vector<shadow_layer>& layers,
    const std::vector<shadow_light>& lights, const shadow_pass_params& params);

} // namespace bdg::genie
