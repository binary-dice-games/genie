// MIT License © 2026 Binary Dice Games
/**
 * @file building_tools.hpp
 * @brief What the editor does with buildings, without its input or drawing
 *        (spec/75_buildings/DESIGN.md section 6).
 */
#pragma once

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/tilemap_component.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class atlas_asset;
class context;
class tileset_asset;

/// @brief The building group @p brush paints with, or null for another brush.
const tile_group* building_brush(const tileset_asset& tileset, const tile_brush& brush);

/// @brief The building @p brush places with the middle of its cells at @p cell on
///        @p level. Precondition: building_brush().
placed_building brushed_building(
    const tileset_asset& tileset, const tile_brush& brush, tile_coord cell, int32_t level, int32_t seed);

/// @brief A box of cells and levels: its north-west cell, lowest level, and
///        cells along x, along y and levels.
struct cell_box {
  tile_coord at{};
  int32_t level = 0;
  std::array<int32_t, 3> size{1, 1, 1};
};

/// @brief The box that the blocks connected to the one at @p cell on @p level
///        fill exactly.
/// @return Nothing if there is no block, they fill no box, or are more than
///         @p most.
std::optional<cell_box> block_out_at(const tilemap_component& map, tile_coord cell, int32_t level, size_t most);

/// @brief The building of @p brush that takes the place of the block-out at
///        @p cell on @p level: turned as the brush is if that fits, else a
///        quarter further. Nothing if its size is another one.
std::optional<placed_building> building_for_blocks(const tilemap_component& map, const tileset_asset& tileset,
    const tile_brush& brush, tile_coord cell, int32_t level, int32_t seed);

/// @brief Whole buildings of @p brush side by side in the cells between @p a and
///        @p b, without those another building of @p placed is in the way of.
std::vector<placed_building> buildings_in_area(const building_index& placed, const tileset_asset& tileset,
    const tile_brush& brush, tile_coord a, tile_coord b, int32_t level, int32_t seed);

/// @brief The directions @p group's first variant has a picture for in @p pitch,
///        as names end in them (`down-left`), seen clockwise from its front.
std::vector<std::string> drawn_directions(
    const tileset_asset& tileset, const atlas_asset& atlas, const tile_group& group, view_pitch pitch);

/// @brief The picture to paint a building over: the lines of its box at art
///        scale, as one view draws them.
struct building_guide {
  std::string direction;     ///< The direction its picture is named after, e.g. `down-left`.
  int32_t width = 0;
  int32_t height = 0;
  std::array<int32_t, 2> pivot{}; ///< The pixel that stands on the box's near corner or edge.
  std::vector<uint8_t> rgba;
};

/// @brief The four guides of @p group in @p pitch: its box seen from every side,
///        `down` (`down-left` in isometric views) first.
/// @return Empty for isometric guides of a tileset without an
///         `isometric_width`, and for side views, which use the top ones.
std::vector<building_guide> building_guides(const tile_group& group, const tileset_grid& grid, view_pitch pitch);

/**
 * @brief Writes every guide of @p tileset's buildings as
 *        `<dir>/buildings/<name>-<direction>.png`.
 * @param name  Only that building; empty for all.
 * @return The files written.
 * @throws std::runtime_error if one cannot be written.
 */
std::vector<std::filesystem::path> export_building_guides(
    const std::filesystem::path& dir, const tileset_definition& tileset, const std::string& name = {});

/// @brief A building to add to a tileset.
struct new_building {
  std::string name;
  std::array<int32_t, 3> box{2, 2, 2};
  std::array<float, 4> color{0.77f, 0.57f, 0.35f, 1.0f};
};

/**
 * @brief An undoable edit that adds @p building to the source of tileset
 *        @p path: a `"buildings"` entry of its `.meta`, or a group and a tile of
 *        its definition. Its pictures are those called like it, once they exist.
 * @param error  Set to what is wrong when there is no command.
 * @return Null if the name is empty or taken, the box is out of range or the
 *         tileset cannot be edited.
 */
std::unique_ptr<editor_command> make_new_building_command(
    context& ctx, const std::string& path, const new_building& building, std::string& error);

} // namespace bdg::genie
