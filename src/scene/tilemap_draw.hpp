// MIT License © 2026 Binary Dice Games
/**
 * @file tilemap_draw.hpp
 * @brief Geometry shared by drawing and picking tilemaps
 *        (spec/30_tilemaps/DESIGN.md sections 4.2, 4.4 and 6.5): the
 *        quad-tree chunk entries, their expansion into sort entries, tile
 *        image rectangles, animation frames and visible-tile culling.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/view_2d.hpp"
#include "src/math/vec3.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/tilemap_component.hpp"

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

struct placed_building;

class asset_manager;
class atlas_asset;
class cull_volume_set;
class map_cull;
class tilemap_component;
class tileset_asset;
struct tile_def;

/// @brief The visible chunks of each tilemap object of one layer, as found
///        by `expand_tilemap_cells()`.
using tilemap_visibility = std::unordered_map<object*, std::vector<tile_coord>>;

/// @brief A set of `tile_face`s, bit `1 << face`.
using face_set = uint16_t;
constexpr face_set face_bit(tile_face face) {
  return static_cast<face_set>(1u << static_cast<int>(face));
}
inline constexpr face_set kAllFaces = 0x3FF;
/// @brief The four ramps (they show wherever the floor does).
inline constexpr face_set kRampFaces = 0x1E0;

/// @brief What a view can show of a map with walls (spec/55_side_view/DESIGN.md
///        section 3.2). The default is everything.
struct face_view {
  face_set faces = kAllFaces;
  /// Under perspective: the side faces pointing away from the eye's column
  /// are skipped chunk by chunk.
  bool cull_sides = false;
  view_heading heading = view_heading::north;
  bool undersides = true; ///< The undersides of blocks can show.
  vec2 eye{}; ///< The camera, in world units.
  /// Side view: faces reaching nearer than this turned depth are hidden
  /// (`view_2d::near_row`).
  std::optional<float> near_row{};
  /// What the cull volumes leave of the map (spec/67_cull_volumes): faces of
  /// opacity 0 are left out. Null: everything.
  const map_cull* cull = nullptr;
  /// The Blocks mode of the editor (spec/71_block_shapes 7): painted walls
  /// come as thin walls with a thickness instead of as tiles.
  bool solid = false;
  /// The map's view, lifted by its object's height: blocks and faces wholly
  /// outside the screen are left out (a chunk in view has many). Not set:
  /// everything in the chunks, as for shadows.
  std::optional<view_2d> screen{};
};

/// @brief World AABB of chunk @p chunk of @p map, grown by the map's
///        recorded overhang: what the layer's quad tree indexes.
rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk);
/// @overload With the map's `tilemap_rise_levels()` already known (indexing
///        every chunk of a map computes it once).
rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk, int32_t rise_levels);

/// @brief How many levels the map's structure rises above its cells (0 for a
///        map without structure): chunk entries are grown by this much.
int32_t tilemap_rise_levels(const tilemap_component& map);

/**
 * @brief Resolves every tilemap's tileset and atlas on @p lyr through
 *        @p manager, records their geometry (`tilemap_component::
 *        update_geometry()`), and marks a tilemap dirty in the quad tree
 *        when its tileset/atlas identity, revision or load state changed.
 *        Call once per layer before querying it.
 */
void sync_tilemap_geometry(layer& lyr, asset_manager& manager);

/**
 * @brief Replaces the `kTilemapChunkCell` entries of a layer query result
 *        with sort entries (DESIGN 4.4): one `kTilemapCell` per tilemap on
 *        `Index`/`Depth` layers (and for a map with `"sort_per_tile"` off),
 *        one `kTilemapTileCell` per visible non-empty tile on `YSort`/`Axis`
 *        layers (tiles whose image rect
 *        misses @p visible_world are dropped). The chunks found per object
 *        go to @p visibility. Faces that @p volumes hide get no entry of
 *        their own.
 */
void expand_tilemap_cells(
    layer& lyr, std::vector<mesh_cell_ref>& cells, const rect& visible_world, tilemap_visibility& visibility,
    const face_view& faces = {}, const cull_volume_set* volumes = nullptr);

/// @brief Local-space rectangle tile image @p image_px (atlas pixels)
///        covers at cell @p c (DESIGN 6.5): scaled by
///        `cell_size / tile_size`, anchored at the cell's
///        bottom-left.
rect tile_image_rect(const tile_grid& grid, vec2 tile_size, tile_coord c, vec2 image_px);

/// @brief `tileset_asset::image_at()` as a name, for a tile of no loaded
///        tileset (one being edited). Looks the names up on every call.
std::string tile_frame_image(
    const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop = true);

/// @brief One tile to draw: its cell, id, image and local-space rect.
struct tile_draw {
  tile_coord cell;
  int32_t tile_id = 0;
  int32_t image = -1; ///< Atlas image number (`atlas_asset::image()`).
  rect local;
};

/// @brief Non-empty tiles of @p chunks whose image rect, transformed to
///        world space, overlaps @p visible_world, in
///        `tile_grid::render_order()` (back to front as seen looking
///        @p heading). A map's cells (not a tile sprite's) in front of @p near_row
///        (`view_2d::near_row`) are left out. Requires the map's tileset and
///        atlas to be loaded (returns nothing otherwise). Frames follow the
///        map's `tile_time()` for @p time_seconds, the session
///        clock; reversed when the map is mirrored upside down.
std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds, view_heading heading = view_heading::north,
    std::optional<float> near_row = {});

/// @overload Looking `view.heading`, cut at `view.near_row`. A map's cells
///        (not a tile sprite's) are the floor of level 0: when @p view
///        cannot show floors (a side view without perspective sees them edge
///        on) nothing is returned and no chunk is visited
///        (spec/55_side_view/DESIGN.md section 3.2).
std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds, const face_view& view);

/// @brief The tile drawn at @p cell (for per-tile sort entries), or
///        nothing if the cell is empty or its tileset/atlas is not loaded.
///        Of a direction set, on the page a view looking @p heading shows.
std::vector<tile_draw> tile_at(
    const tilemap_component& map, tile_coord cell, double time_seconds, view_heading heading = view_heading::north);

/// @brief `tile_at()` for each of @p cells, in order: the tileset, grid
///        and tile images are resolved once for the run (a YSort layer
///        sends thousands of tile entries of one map in a row).
std::vector<tile_draw> tiles_at(const tilemap_component& map, const std::vector<tile_coord>& cells,
    double time_seconds, view_heading heading = view_heading::north);

/// @brief How many cells below @p cell the floor of the tile standing there
///        is, under fake perspective (spec/49 DESIGN 3.4): within one stamp,
///        a piece with another piece of the same stamp directly below it is
///        stacked in z (it stands where the pieces below stand), while a
///        piece with nothing below it stands on its own cell. 0 for every
///        other tile, for non-orthogonal grids and for mirrored maps.
/// @param page  The page to look at (`tilemap_component::shown_page()`).
int tile_stack_rows(
    const tilemap_component& map, tile_coord cell, const tilemap_component::page_ref& page = std::nullopt);
/// @overload With an explicit @p tileset (the map's own when null).
int tile_stack_rows(const tilemap_component& map, const tileset_asset* tileset, tile_coord cell,
    const tilemap_component::page_ref& page = std::nullopt);

/// @brief Local y of the floor line the tile at @p cell stands on: the bottom
///        edge of its cell (the top one when mirrored upside down), moved
///        down by `tile_stack_rows()` cells. A tile sprite with
///        `"sort_per_tile"` off stands every tile on the bottom edge of
///        all its tiles: one card (spec/56_scene_grid/DESIGN.md 3.5).
float tile_floor_y(
    const tilemap_component& map, tile_coord cell, const tilemap_component::page_ref& page = std::nullopt);

/// @brief Local point the billboard of the upright tile at @p cell stands on:
///        the middle of its cell on `tile_floor_y()`. In a turned view the
///        pieces of a stamp share the middle of the stamp, so the stamp stays
///        in one piece (spec/53_view_directions/DESIGN.md section 3.3). Every
///        tile of a one-card tile sprite stands on the middle of the card's
///        floor line, in every view (spec/56_scene_grid/DESIGN.md 3.5).
vec2 tile_floor_point(const tilemap_component& map, tile_coord cell, view_heading heading = view_heading::north);

// ── Wall faces (spec/53_view_directions/DESIGN.md sections 3.5, 3.6) ─────────

/// @brief One wall face to draw, in world units.
struct wall_draw {
  tile_coord cell;
  face_ref at;
  int32_t tile_id = 0;
  int32_t image = -1; ///< Atlas image number (`atlas_asset::image()`).
  vec2 left, right;       ///< Ground ends as seen from outside the block.
  float bottom = 0.0f;    ///< Height of the lower edge above the ground.
  float top = 0.0f;       ///< Height of the upper edge.
  /// A floor face above level 0 (DESIGN 4.1) or a ramp: its ground corners
  /// in image order (top left, top right, bottom right, bottom left), each
  /// drawn at its height in `heights`. A ramp's image top is its uphill
  /// edge. Unused by walls.
  std::array<vec2, 4> ground{};
  std::array<float, 4> heights{};

  /// A block, or a thin wall with a color (spec/71_block_shapes DESIGN 4.1):
  /// drawn by `block_quads()`, and the fields above but `cell` and `at` only
  /// say where it is. `at.face` is `block`, or the side a thin wall is on.
  const block_shape* shape = nullptr;
  uint8_t color = 0;          ///< Of the map's palette, 0: unpainted slots do not show.
  std::array<int32_t, 5> slots{-1, -1, -1, -1, -1}; ///< Atlas image by `tile_face` (floor: the top), -1 unpainted.
  vec2 origin, size;          ///< The cell in world units.
  float unit = 0.0f;          ///< World height of a level.
  float low = 0.0f, high = 1.0f; ///< A ramp's slope, in levels above its own.
  /// Sides (`block_shape::covers` bits) hidden behind a colored neighbour.
  uint8_t hidden = 0;
  /// A building (spec/75_buildings/DESIGN.md section 4): `shape` is its box and
  /// `cell` its anchor. Valid until the map or its tileset changes.
  const placed_building* building = nullptr;
  double time = 0.0; ///< Of the map (`tilemap_component::tile_time()`), for a building's animation.

  /// @brief The cell that slices and cull volumes judge it by: a building's
  ///        middle one.
  tile_coord judged() const {
    return shape ? tile_coord{cell.x + shape->cells[0] / 2, cell.y + shape->cells[1] / 2} : cell;
  }

  /// A floor or ramp, lying on the level's floor plane.
  bool flat() const { return is_floor_like(at.face); }
  bool ramp() const { return is_ramp(at.face); }
};

/// @brief One quad of a block to draw, in world units.
struct block_quad {
  std::array<vec2, 4> ground;    ///< Corners, clockwise seen from outside.
  std::array<float, 4> heights;  ///< Above the ground.
  std::array<vec2, 4> uv;        ///< On the slot's tile.
  vec3 normal;                   ///< Outward; ground axes and up.
  std::optional<tile_face> side; ///< The slot it shows; none: only color.
  int32_t image = -1;            ///< The slot's atlas image, -1: the color.
};

/// @brief The quads of block @p w (`wall_draw::shape`), its parts from far to
///        near looking @p heading. Quads with neither tile nor color are left
///        out, as are those behind a neighbour unless @p all.
/// @param seen  The sides of its cell the view shows (`cell_sides_seen()`):
///        faces looking toward none of them are skipped before they are built.
std::vector<block_quad> block_quads(
    const wall_draw& w, view_heading heading, bool all = false, uint8_t seen = 0xff);
/// @overload Into @p out, whose storage is reused.
void block_quads(std::vector<block_quad>& out, const wall_draw& w, view_heading heading, bool all, uint8_t seen);

/// @brief The box and picture @p building would draw on @p map, whether or not
///        it stands there, or nothing. @p building must outlive the result.
std::optional<wall_draw> building_preview(const tilemap_component& map, const placed_building& building,
    double time_seconds = 0.0);

/// @brief The block that filling @p cell with @p block would draw (the editor's
///        preview), or nothing. Thin walls give one item per side.
std::vector<wall_draw> block_preview(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block);

/// @brief Whether map with walls @p map can be drawn: an orthogonal grid on an
///        unrotated, positively scaled object. Warns once otherwise.
bool volume_drawable(const tilemap_component& map);

/// @brief The face planes @p view can show: nothing edge on or turned away.
face_view face_view_of(const view_2d& view);

/// @brief The sides of @p w's cell (`block_shape::covers` bits) that @p view
///        can show: only the front one from the side, and under perspective
///        the side toward the eye.
uint8_t cell_sides_seen(const face_view& view, const wall_draw& w);

/// @brief The wall faces of @p chunks of a map with walls that @p view can show,
///        in no particular order. Needs the tileset and atlas, like
///        `visible_tiles()`.
std::vector<wall_draw> visible_walls(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    double time_seconds, const face_view& view = {});

/// @brief The walls of @p all (as `visible_walls()` returned them for every
///        face, over chunks including @p chunks) that `visible_walls(map,
///        chunks, time, view)` returns, in the same order: lets a frame that
///        built every face for shadows draw from the same list.
std::vector<wall_draw> filter_walls(const std::vector<wall_draw>& all, const std::vector<tile_coord>& chunks,
    const face_view& view);

/// @brief The face that writing @p value to @p at of @p cell would draw (the
///        editor's preview), or nothing.
std::vector<wall_draw> wall_preview(
    const tilemap_component& map, tile_coord cell, face_ref at, int32_t value);

/// @brief The wall face on @p at of @p cell, or nothing.
std::vector<wall_draw> wall_at(const tilemap_component& map, tile_coord cell, face_ref at, double time_seconds);

/// @brief A face of a cell: what a `kTilemapWallCell` entry names.
struct wall_ref {
  tile_coord cell;
  face_ref at;
};

/// @brief `wall_at()` for each of @p faces, in order, resolving the map's
///        geometry and tile images once.
/// @param solid  `face_view::solid`.
std::vector<wall_draw> walls_at(const tilemap_component& map, const std::vector<wall_ref>& faces, double time_seconds,
    bool solid = false);

/// @brief What `volume_draw_order()` needs to know of a wall or an object, in
///        view space (`view_2d::turn_vector()` of world points).
struct volume_item {
  bool wall = false;
  bool side = false; ///< A wall seen edge on in the north-south sense: it runs away from the viewer.
  vec2 point;        ///< Sort point; a wall's middle.
  int32_t level = 0;
  bool top = false;  ///< A floor face above level 0 or a ramp; `wall` is set too.
  /// Height of the wall's lower edge or of the object's floor (world units).
  float z = 0.0f;
  /// Half the object's width (world units).
  float half_width = 0.0f;
  /// A ramp (`top` is set too): how far its high edge is above `z`, which is
  /// the height of its level.
  float rise = 0.0f;
  // Read by `block_draw_order()` only:
  float height = 0.0f;                ///< An object's height; 0: a level's.
  tile_coord cell;                    ///< Of a wall, floor or block.
  const block_shape* shape = nullptr; ///< What fills the cell; null: a floor.
  float low = 0.0f, high = 1.0f;      ///< A ramp's slope, in levels above `z`.

  /// @brief Whether it lies under level 0 of its map altogether.
  bool below_ground() const { return level < 0 && !(shape && static_cast<float>(level) + shape->top > 0.0f); }
};

/// @brief The cells of a map seen along their diagonals
///        (spec/61_isometric_view/DESIGN.md section 3.4).
struct volume_lattice {
  vec2 origin;                ///< View-space position of a grid corner.
  vec2 cell{32.0f, 32.0f};    ///< Cell size along the lattice axes (`view_2d::quarter_turn()`).
  float level_height = 32.0f; ///< World units per level.
};

/// @brief How a view looks, beyond its heading and camera, for the order of
///        blocks.
struct block_sight {
  float perspective = 0.0f; ///< `view_2d::depth_slope()`.
  bool side = false;        ///< A side view.
};

/// @brief The cells of a map that holds blocks (spec/71_block_shapes 4.2).
struct block_grid {
  vec2 origin;       ///< World position of cell (0, 0)'s corner.
  vec2 cell{32.0f, 32.0f};
  float unit = 32.0f; ///< World units per level.
  view_heading heading = view_heading::north;
  vec2 camera;        ///< In world coordinates.
  std::optional<float> side_eye; ///< `volume_rows::side_eye`.
  block_sight sight;
};

/// @brief The rows of a map with walls in view space.
struct volume_rows {
  float origin = 0.0f;   ///< View y of one of the grid's row lines.
  float height = 32.0f;  ///< Depth of a row.
  float camera_x = 0.0f; ///< The column side walls are ordered toward.
  /// A side view: the eye's height in levels. Floor faces are then drawn
  /// first in their row, the farthest from it first.
  std::optional<float> side_eye;
  /// Set in an isometric view, where nothing lines up in rows: the other
  /// fields are then unused.
  std::optional<volume_lattice> lattice;
  float level_height = 32.0f; ///< World units per level.
  /// Set when the map holds blocks or buildings: `block_draw_order()` then decides.
  std::optional<block_grid> blocks;
};

/// @brief Whether @p map holds blocks or buildings, which `block_draw_order()`
///        puts in order.
bool holds_solids(const tilemap_component& map);

/// @brief The rows of @p map seen looking @p heading by a camera at @p camera
///        (world coordinates).
volume_rows volume_rows_of(const tilemap_component& map, view_heading heading, vec2 camera,
    std::optional<float> side_eye = {}, block_sight sight = {});

/// @brief Whether an eye at @p side_eye (`volume_rows::side_eye`; empty when
///        looking down) sees the ground hide what is under it.
inline bool ground_hides_below(std::optional<float> side_eye) {
  return !side_eye || *side_eye >= 0.0f;
}

/// @brief Puts @p walls of @p map in `volume_draw_order()`, those below level
///        0 first when the ground hides them (`ground_hides_below()`).
/// @return How many come first: they are drawn before the map's own floor.
size_t order_walls(
    const tilemap_component& map, std::vector<wall_draw>& walls, view_heading heading, vec2 camera,
    std::optional<float> side_eye = {}, block_sight sight = {});

/// @brief The item of the wall on @p at of @p cell.
volume_item wall_volume_item(const tilemap_component& map, tile_coord cell, face_ref at, view_heading heading);

/// @brief `get_tile()` on the active page for many cells of one pass: keeps
///        pointers to the chunks it met, so it is only valid until the map
///        changes (spec/72_block_shapes_performance GEO-1).
class tile_reader {
 public:
  explicit tile_reader(const tilemap_component& map) : map_(&map) {}

  int32_t operator()(tile_coord cell, face_ref at) const {
    const tile_coord chunk = tile_grid::chunk_of(cell);
    slot& s = slots_
        [(static_cast<uint32_t>(chunk.x) * 3u + static_cast<uint32_t>(chunk.y) * 5u + static_cast<uint32_t>(at.face) +
          static_cast<uint32_t>(at.level) * 11u) %
         slots_.size()];
    if (!s.used || s.chunk.x != chunk.x || s.chunk.y != chunk.y || s.at.face != at.face || s.at.level != at.level)
      s = {true, chunk, at, map_->chunk_tiles(chunk, at)};
    return s.ids ? s.ids[(cell.y - chunk.y * kTileChunkSize) * kTileChunkSize + cell.x - chunk.x * kTileChunkSize] : 0;
  }

  /// @brief `tilemap_component::block_at()`.
  block_ref block(tile_coord cell, int32_t level) const {
    const block_ref b = unpack_block((*this)(cell, {tile_face::block, level}));
    return b.shape == ramp_shape_id() && !(*this)(cell, {ramp_face_of(b.turns), level}) ? block_ref{} : b;
  }

  /// @brief `tilemap_component::thin_wall_sides()`.
  uint8_t thin_wall_sides(tile_coord cell, int32_t level) const {
    const block_ref b = block(cell, level);
    if (!b.thin())
      return 0;
    auto sides = static_cast<uint8_t>(b.shape);
    for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      if ((*this)(cell, {side, level}) & kTileIdMask)
        sides |= block_side_bit(side);
    return sides;
  }

 private:
  struct slot {
    bool used = false;
    tile_coord chunk;
    face_ref at;
    const int32_t* ids = nullptr;
  };
  const tilemap_component* map_;
  mutable std::array<slot, 64> slots_{};
};

/**
 * @brief Places many tiles and walls of one map: the tile sort points and
 *        `wall_volume_item()` with the map's grid, world transform and
 *        tileset resolved once instead of per cell (the per-tile sort of a
 *        large map visits thousands). Holds pointers into @p map: use it
 *        within one pass, before the map changes.
 */
class tilemap_places {
 public:
  /// @param frame When several maps are ordered together, the one whose
  ///        `volume_rows_of()` orders them: wall items then name the cells and
  ///        levels of its grid. Null: @p map itself.
  tilemap_places(const tilemap_component& map, view_heading heading, const tilemap_component* frame = nullptr);
  /// @brief World sort point of the tile at @p cell: its cell's bounding-box
  ///        bottom-centre plus the tile's `sort_offset` property (spec/30
  ///        DESIGN 4.4). In a turned view an upright tile sorts where its
  ///        billboard stands (`tile_floor_point()`).
  vec2 sort_point(tile_coord cell) const;
  /// @brief `wall_volume_item(map, cell, at, heading)`.
  ///        A `tile_face::block` entry is the cell's block, one of a building
  ///        face the building anchored there.
  volume_item wall_item(tile_coord cell, face_ref at) const;

 private:
  const tilemap_component& map_;
  view_heading heading_;
  const tileset_asset* tileset_ = nullptr; ///< Loaded, or null.
  tile_grid grid_;
  transform2d world_;
  bool offsets_ = false; ///< The tileset declares `sort_offset`.
  tilemap_component::page_ref page_; ///< The page this heading shows.
  mutable std::unordered_map<int32_t, vec2> offset_by_id_;
  bool blocks_ = false; ///< `holds_solids()` of the map, or of the one it is ordered with.
  float base_ = 0.0f; ///< `placed_height()` of the owner.
  /// Of the frame: from the world to its cells, and its `base_`.
  struct other_frame {
    transform2d to_local;
    tile_grid grid;
    float base = 0.0f;
  };
  std::optional<other_frame> frame_;
  tile_reader tiles_;

  volume_item own_wall_item(tile_coord cell, face_ref at) const;
};

/// @brief Draw order (indices into @p items, back to front): row by row from
///        far to near; within a row the side walls split it into column
///        intervals drawn from the outer edges toward the camera column, each
///        interval's floors, ramps and objects before the wall on its camera
///        side; then the face-on walls on the row's near line, lowest level
///        first. In an interval a floor or ramp comes after the objects below
///        it and before those standing on it. Objects are held back past the
///        next row's faces that cannot hide them, so that its floor does not
///        cut the feet of an object standing on the line. Stable.
///        With `volume_rows::lattice`: the cells' faces from the far cells to
///        the near ones, each object after every face it stands in front of
///        or on, and before every face it stands behind
///        (spec/61_isometric_view/DESIGN.md section 3.4).
std::vector<size_t> volume_draw_order(const std::vector<volume_item>& items, const volume_rows& rows);

} // namespace bdg::genie
