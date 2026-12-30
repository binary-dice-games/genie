// MIT License © 2026 Binary Dice Games
/**
 * @file block_tools.hpp
 * @brief What the editor's Blocks mode does to a tilemap, without its input or
 *        drawing (spec/71_block_shapes/DESIGN.md section 7).
 */
#pragma once

#include "src/editor/editor_manager.hpp"
#include "src/scene/tilemap_component.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace bdg::genie {

/// @brief The block @p brush holds in a view looking @p heading: a slope not
///        turned by hand rises the way the view looks.
block_ref oriented_block(const block_brush& brush, view_heading heading);

/// @brief Turns the brush @p quarters quarter turns to the right, from how it
///        stands in the active view.
void turn_block_brush(editor_manager& em, int quarters);

/// @brief The block that putting @p block at @p cell on @p level leaves there:
///        thin walls (@p block's sides, or @p side if it names none) are added
///        to those already there, any other shape replaces what is there.
block_ref placed_block(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block, tile_face side);

/// @brief Whether something the Blocks mode edits is at @p cell on @p level:
///        a block, a wall or a ramp.
bool has_block(const tilemap_component& map, tile_coord cell, int32_t level,
    const tilemap_component::page_ref& page = std::nullopt);

/// @brief The block at @p cell on @p level as the Blocks mode names it: a
///        painted ramp is the Ramp shape, turned the way it rises.
block_ref shown_block(const tilemap_component& map, tile_coord cell, int32_t level,
    const tilemap_component::page_ref& page = std::nullopt);

/// @brief A side of a block that takes a tile (DESIGN 3.1).
struct block_slot {
  tile_face side = tile_face::floor; ///< `floor` for the top.
  face_ref at;                       ///< Where the map stores its tile.
  int32_t tile = 0;                  ///< 0 if unpainted.
  /// Nothing of it is seen: a block beside or above fills the side it lies on,
  /// or (the top) a ramp stands there, which a tile would replace.
  bool covered = false;
};

/// @brief The slots the block at @p cell on @p level shows, top first; empty
///        if there is no block.
std::vector<block_slot> block_slots(const tilemap_component& map, tile_coord cell, int32_t level,
    const tilemap_component::page_ref& page = std::nullopt);

/// @brief Whether a quarter turn changes how shape @p id stands: not for thin
///        walls, a cube, a cylinder or a Card.
bool shape_turns(uint16_t id);

/// @brief The turns painting @p block again at @p cell on @p level gives: a
///        quarter clockwise from what stands there, or std::nullopt if that is
///        another shape, or one a turn does not change.
std::optional<uint8_t> repainted_turns(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block);

/// @brief The surfaces writing a block on @p level may change, for undo.
std::vector<face_ref> block_write_faces(int32_t level);

/// @brief Applies @p write to the active page of @p map. Placing keeps the
///        tiles painted there; erasing also clears the tiles of the block's
///        slots.
void apply_block_write(tilemap_component& map, const block_write& write);

/// @brief The cells connected to @p start on @p level that hold the same block
///        (at most 4096); empty if there is none at @p start.
std::vector<tile_coord> connected_blocks(const tilemap_component& map, tile_coord start, int32_t level);

/// Tiles of a map's surfaces, by (level, face, x, y).
using surface_tiles = std::map<std::tuple<int32_t, int32_t, int32_t, int32_t>, int32_t>;

/**
 * @brief Records edits already made to a map's surfaces as one undo step.
 * @param old  What the edited cells of page @p page held before.
 * @return The cells changed, or std::nullopt if the edit was refused (a locked
 *         layer), in which case the old tiles are put back.
 */
std::optional<size_t> commit_surface_writes(
    context& gs, const object_ref& map, const std::string& page, const surface_tiles& old);

/**
 * @brief Writes the reference tiles of every shape (DESIGN 7.1) as
 *        `<dir>/<shape>/<side>.png`: "top", "south", "west", "north", "east",
 *        a slot the shape never shows left out. The Ramp uses the Wedge's.
 * @param size  Pixels per side, 8..1024.
 * @return The files written.
 * @throws std::runtime_error if one cannot be written.
 */
std::vector<std::filesystem::path> export_block_guides(const std::filesystem::path& dir, int32_t size);

} // namespace bdg::genie
