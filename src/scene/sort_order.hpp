// MIT License © 2026 Binary Dice Games
/**
 * @file sort_order.hpp
 * @brief genie::sort_cells() and friends -- the one draw order of a
 *        layer's objects, shared by drawing and picking (spec/27_sprite_sorting/DESIGN.md sections 3-5, 7.1).
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/layer.hpp"

#include <compare>
#include <cstdint>
#include <vector>

namespace bdg::genie {

class object;

/// @brief A layer's `"sort_mode"` (DESIGN section 4). The old `Depth` mode
///        loads as `Index` (spec/56_scene_grid/DESIGN.md section 3.7).
enum class sort_mode { Index, YSort, Axis };

/// @brief @p lyr's `"sort_mode"`; an unknown key reads as `Index`.
sort_mode layer_sort_mode(const layer& lyr);

/// @brief Total order of one sorting group within its layer, compared
///        lexicographically (smaller is drawn first, i.e. further back).
struct sort_key {
  int32_t order = 0;    ///< Root pose `"sort_order"`.
  float primary = 0;    ///< Axis projection, or hierarchy index for Index.
  float secondary = 0;  ///< Sort point x (0 for Index).
  uint64_t id = 0;      ///< Root object id: deterministic tie-break.
  auto operator<=>(const sort_key&) const = default;
};

/// @brief Cell index of an emitter object's extra cell in `sort_cells()`:
///        the renderer adds one `{emitter_object, kEmitterCell}` cell per
///        particle emitter of a layer, which sorts right after that
///        object's own mesh cells, and draws the emitter's particles at its
///        place (spec/27_sprite_sorting/DESIGN.md section 6.4).
inline constexpr uint16_t kEmitterCell = 0xFFFF;

/// @brief Cell index of a whole tilemap's single sort entry on `Index`
///        layers: the renderer draws all its visible tiles there
///        (spec/30_tilemaps/DESIGN.md section 4.4).
inline constexpr uint16_t kTilemapCell = 0xFFFE;

/// @brief Cell index of one tile of a tilemap on `YSort`/`Axis` layers;
///        `mesh_cell_ref::tile_x/tile_y` name the cell, and the tile sorts
///        at its own sort point as its own group (DESIGN 4.4).
inline constexpr uint16_t kTilemapTileCell = 0xFFFD;

/// @brief Cell index of a text component's glyphs: the renderer adds one
///        `{object, kTextCell}` cell per visible `TextComponent`, which sorts
///        after the object's own mesh cells and before its particles
///        (spec/34_post_processing/DESIGN.md section 3.8).
inline constexpr uint16_t kTextCell = 0xFFFB;

/// @brief Cell index of a tilemap chunk's quad-tree entry;
///        `mesh_cell_ref::tile_x/tile_y` name the chunk. Expanded into
///        `kTilemapCell`/`kTilemapTileCell` entries before sorting
///        (`expand_tilemap_cells()` in `src/scene/tilemap_draw.hpp`).
inline constexpr uint16_t kTilemapChunkCell = 0xFFFC;

/// @brief Cell index of one wall face of a volume map on `YSort`/`Axis`
///        layers; `mesh_cell_ref` names its cell, face and level
///        (spec/53_view_directions/DESIGN.md section 3.6).
inline constexpr uint16_t kTilemapWallCell = 0xFFFA;

/// @brief The top-level object of @p obj's layer whose subtree contains
///        @p obj (@p obj itself when it has no parent).
object& group_root(object& obj);

/// @brief The world-space point @p obj is sorted by: its world transform
///        applied to its pose `"sort_offset"` (the origin when it has no
///        `pose_component`).
vec2 sort_point(object& obj, view_heading heading = view_heading::north);

/// @brief Key of the group rooted at @p root under @p lyr's mode.
/// @param hierarchy_index  @p root's position among the layer's top-level
///        objects (used by `Index` mode only).
/// @param heading  The view's direction: sort points are compared in view
///        space (spec/53_view_directions/DESIGN.md section 3.2).
sort_key group_key(
    const layer& lyr, object& root, int32_t hierarchy_index, view_heading heading = view_heading::north);

/**
 * @brief Drops the cells of hidden objects (`visible_in_tree()`), then
 *        stable-sorts the rest into draw order (back to front) for
 *        @p lyr's sort mode: groups by `group_key()`, then the objects of a
 *        group by child `"sort_order"` and hierarchy order (parent before
 *        children; siblings by `"sibling_order"`, then key -- the
 *        Hierarchy window's order), then cell index.
 *
 * A `kTilemapTileCell` entry (YSort/Axis layers) is its own group, keyed
 * by its tile's sort point (`tilemap_places::sort_point()`) with its tilemap root's
 * `"sort_order"`; at equal keys an object draws before a tile.
 *
 * A `YSort`/`Axis` layer holding a volume map draws its floors first (only
 * what is below level 0 goes before them, when seen from above) and
 * orders walls and objects by `volume_draw_order()`; @p camera (the view's
 * camera, in the layer's world coordinates) is the column side walls are
 * ordered toward. @p perspective (`view_2d::depth_slope()`) and @p side (a
 * side view) order the blocks of a map that has some.
 *
 * The result is the only thing that decides overlap: the renderer draws in
 * this order with no depth test (spec/28_unified_deferred_rendering/DESIGN.md).
 */
void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells, view_heading heading = view_heading::north,
    vec2 camera = {0.0f, 0.0f}, std::optional<float> side_eye = {}, float perspective = 0.0f, bool side = false);

} // namespace bdg::genie
