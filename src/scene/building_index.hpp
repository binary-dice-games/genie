// MIT License © 2026 Binary Dice Games
/**
 * @file building_index.hpp
 * @brief The buildings of a tilemap page: boxes of cells stored as one tile at
 *        their north-west cell (spec/75_buildings/DESIGN.md section 3.2).
 */
#pragma once

#include "src/baked/tileset_definition.hpp"
#include "src/math/facing.hpp"
#include "src/math/tile_grid.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tile_face.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

class tilemap_component;
class tileset_asset;

/// @brief A building on a map.
struct placed_building {
  tile_coord at;         ///< Its anchor: the north-west of the cells it covers.
  int32_t level = 0;     ///< Its lowest level.
  uint8_t turns = 0;     ///< Quarter turns to the right; 0 has the front facing south.
  int32_t tile = 0;      ///< The variant's tile.
  const tile_group* group = nullptr; ///< Valid until the tileset changes.
  /// Cells along x and y as it stands, and levels.
  std::array<int32_t, 3> size{1, 1, 1};

  /// @brief Whether it covers @p cell on @p on_level.
  bool covers(tile_coord cell, int32_t on_level) const {
    return cell.x >= at.x && cell.y >= at.y && cell.x < at.x + size[0] && cell.y < at.y + size[1] &&
        on_level >= level && on_level < level + size[2];
  }
  /// @brief Whether it stops bodies at the covered @p cell on @p on_level: the
  ///        group's `solid` on the lowest level, everywhere above it.
  bool solid_at(tile_coord cell, int32_t on_level) const;
  /// @brief The solid cells of @p on_level as few rectangles `{x0, y0, x1, y1}`
  ///        (map cells, past the end); none on a level it does not cover.
  std::vector<std::array<int32_t, 4>> solid_rects(int32_t on_level) const;
  /// @brief Number of the variant, or -1.
  int32_t variant() const;
  /// @brief The tile it is stored as.
  face_ref face() const { return {building_face(turns), level}; }
  /// @brief Where its front looks.
  facing front() const { return building_front(turns); }
};

/**
 * @brief The valid buildings of one page, by cell. Where stored ones overlap,
 *        the first by level, row and column counts and the others are left out
 *        with a warning.
 */
class building_index {
 public:
  building_index() = default;
  /// @param stored  Every building tile of the page, in any order; those that
  ///                name no building of @p tileset are left out.
  building_index(std::vector<wall_write> stored, const tileset_asset& tileset);

  /// @brief All, by level, row and column.
  const std::vector<placed_building>& all() const { return all_; }
  bool empty() const { return all_.empty(); }
  /// @brief The building covering @p cell on @p level, or null.
  const placed_building* at(tile_coord cell, int32_t level) const;

  /// @brief The buildings anchored in one chunk.
  struct chunk_part {
    std::vector<uint32_t> buildings; ///< Positions in `all()`.
    tile_coord last{};               ///< South-east end of the cells they cover.
  };
  /// @brief Those of chunk @p chunk, or null.
  const chunk_part* in_chunk(tile_coord chunk) const;
  /// @brief The most levels any reaches away from level 0.
  int32_t rise_levels() const { return rise_; }

 private:
  static uint64_t key(tile_coord cell, int32_t level) {
    return static_cast<uint64_t>(static_cast<uint16_t>(cell.x)) | static_cast<uint64_t>(static_cast<uint16_t>(cell.y)) << 16 |
        static_cast<uint64_t>(static_cast<uint32_t>(level)) << 32;
  }
  std::vector<placed_building> all_;
  std::unordered_map<uint64_t, uint32_t> cells_; ///< Position in `all_`.
  std::map<std::pair<int32_t, int32_t>, chunk_part> chunks_;
  int32_t rise_ = 0;
};

/// @brief Building @p group with its front turned @p turns quarters to the
///        right and its anchor at @p at, as it would stand on a map.
placed_building make_building(const tile_group& group, tile_coord at, int32_t level, int turns, int32_t variant = 0);

/// @brief The building group of @p tileset called @p name, or null.
const tile_group* find_building(const tileset_asset& tileset, const std::string& name);

/// @brief The quarter turns of a front facing "South", "West", "North" or
///        "East" (any case), or nullopt.
std::optional<uint8_t> parse_building_facing(const std::string& name);
/// @brief Inverse of parse_building_facing().
const char* building_facing_name(uint8_t turns);

/// @brief Whether another building stands where @p wanted would.
bool building_blocked(const building_index& placed, const placed_building& wanted);

/**
 * @brief The writes that place @p building on the active page of @p map: its
 *        tile, after clearing the blocks, walls, ramps and floors inside its box
 *        (the floor it stands on and the one on top of it stay). Nothing is
 *        written yet. Check building_blocked() first.
 */
std::vector<wall_write> building_writes(const tilemap_component& map, const placed_building& building);

/// @brief Applies @p writes, one face at a time, in order.
void apply_writes(tilemap_component& map, const std::vector<wall_write>& writes);

} // namespace bdg::genie
