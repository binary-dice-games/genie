// MIT License © 2026 Binary Dice Games
/**
 * @file tile_face.hpp
 * @brief genie::tile_face -- the surfaces of a tilemap's cells and levels that
 *        hold tiles (spec/53_view_directions, spec/54_tilemap_levels).
 */
#pragma once

#include "src/math/facing.hpp"
#include "src/math/rect.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace bdg::genie {

/**
 * @brief A face of the block at a cell and level (spec/53_view_directions
 *        DESIGN 3.3). `floor` is the block's bottom, which is also the top of
 *        the block below; level 0's is the ground. The sides are one-sided:
 *        each is seen only from outside its block. +y is south.
 */
enum class tile_face : uint8_t {
  floor,
  south,
  west,
  north,
  east,
  /// Ramps (spec/54_tilemap_levels DESIGN 3.1): a floor that rises one level
  /// over its run, named by the world direction it rises toward. A cell holds
  /// at most one of `floor` and the ramps on a level.
  ramp_south,
  ramp_west,
  ramp_north,
  ramp_east,
  /// The shape filling the cell (spec/71_block_shapes DESIGN 3.5): its ids are
  /// packed `block_ref`s, not tiles. Never listed by `faces()`.
  block,
  /// A building (spec/75_buildings/DESIGN.md 3.2), named by the side its front
  /// looks to: the tile of its variant, in the north-west of the cells it
  /// covers, on its lowest level. Never listed by `faces()`.
  building_south,
  building_west,
  building_north,
  building_east,
};

/// @brief Whether @p face holds buildings.
constexpr bool is_building(tile_face face) {
  return face >= tile_face::building_south;
}
/// @brief The face of a building whose front, looking south, was turned
///        @p turns quarters to the right as seen from above.
constexpr tile_face building_face(int turns) {
  return static_cast<tile_face>(static_cast<int>(tile_face::building_south) + (turns & 3));
}
/// @brief Inverse of building_face(); 0 for another face.
constexpr uint8_t building_turns(tile_face face) {
  return is_building(face) ? static_cast<uint8_t>(static_cast<int>(face) - static_cast<int>(tile_face::building_south)) : 0;
}
/// @brief Where the front of a building turned @p turns quarters looks.
constexpr facing building_front(int turns) {
  return static_cast<facing>((kDirectionSlots - (turns & 3) * (kDirectionSlots / 4)) % kDirectionSlots);
}

/// @brief Whether @p face is one of the four ramps.
constexpr bool is_ramp(tile_face face) {
  return face >= tile_face::ramp_south && face <= tile_face::ramp_east;
}
/// @brief Whether @p face lies on the floor plane of its level: `floor` or a
///        ramp.
constexpr bool is_floor_like(tile_face face) {
  return face == tile_face::floor || is_ramp(face);
}
/// @brief The ramp rising toward side @p side (`south`, `west`, `north` or
///        `east`); `floor` for any other face.
constexpr tile_face ramp_toward(tile_face side) {
  return side >= tile_face::south && side <= tile_face::east
      ? static_cast<tile_face>(static_cast<int>(side) + 4)
      : tile_face::floor;
}
/// @brief The side a ramp rises toward (`south` for `ramp_south`, ...);
///        @p ramp itself for a face that is not a ramp.
constexpr tile_face ramp_side(tile_face ramp) {
  return is_ramp(ramp) ? static_cast<tile_face>(static_cast<int>(ramp) - 4) : ramp;
}
/// @brief The cell step uphill along ramp @p ramp (+y is south); {0, 0} for
///        a face that is not a ramp.
inline tile_coord ramp_rise_step(tile_face ramp) {
  switch (ramp) {
  case tile_face::ramp_south:
    return {0, 1};
  case tile_face::ramp_west:
    return {-1, 0};
  case tile_face::ramp_north:
    return {0, -1};
  case tile_face::ramp_east:
    return {1, 0};
  default:
    return {0, 0};
  }
}

/// @brief Which surface of the cells a call acts on. A level is one cell
///        tall; planar maps only have the default.
struct face_ref {
  tile_face face = tile_face::floor;
  int32_t level = 0;
  friend bool operator==(const face_ref&, const face_ref&) = default;
  bool is_default() const { return *this == face_ref{}; }
};

/// @brief "floor", "south", "west", "north", "east", "ramp_south",
///        "ramp_west", "ramp_north" or "ramp_east"; "block" and
///        "building_south" and so on for the faces that hold no tiles.
const char* tile_face_name(tile_face face);
/// @brief Inverse of `tile_face_name()`, also reading "bottom" as the floor;
///        nullopt for another string.
std::optional<tile_face> parse_tile_face(const std::string& name);
/// @brief The surface a script or tool names by @p name at @p level: a
///        `parse_tile_face()` name, or "top", the floor of the level above.
std::optional<face_ref> parse_face_ref(const std::string& name, int32_t level);

/// @brief The ends of side face @p face of the cell covering @p cell, left
///        then right as seen from outside the block.
inline std::array<vec2, 2> tile_face_segment(const rect& cell, tile_face face) {
  const vec2 top_left = cell.min, bottom_right = cell.max;
  const vec2 top_right{cell.max.x, cell.min.y}, bottom_left{cell.min.x, cell.max.y};
  switch (face) {
  case tile_face::north:
    return {top_right, top_left};
  case tile_face::west:
    return {top_left, bottom_left};
  case tile_face::east:
    return {bottom_right, top_right};
  default:
    return {bottom_left, bottom_right};
  }
}

} // namespace bdg::genie
