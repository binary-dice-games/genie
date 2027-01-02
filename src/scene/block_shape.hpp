// MIT License © 2026 Binary Dice Games
/**
 * @file block_shape.hpp
 * @brief genie::block_shape -- the shapes that fill a tilemap cell, as data
 *        (spec/71_block_shapes/DESIGN.md sections 3 and 8).
 *
 * Cell coordinates: x east, y south, z up, each 0..1 over the cell. The top
 * slot of a cell is named `tile_face::floor`: its tile is the floor of the
 * level above.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/tile_face.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

// ── Packing ──────────────────────────────────────────────────────────────────

/// @brief How bodies meet a block (DESIGN section 6).
enum class block_collision : uint8_t {
  standard,   ///< Solid; walls that only have tiles follow their tiles.
  solid,      ///< Solid whatever its tiles say.
  from_tiles, ///< Each slot's tile decides, with the shape's geometry.
  none,       ///< Decoration.
};

/// @brief "standard", "solid", "from_tiles" or "none".
const char* block_collision_name(block_collision mode);
/// @brief Inverse of `block_collision_name()`; nullopt for another string.
std::optional<block_collision> parse_block_collision(std::string_view name);

/// @brief Shape ids below this are thin walls: bit `i` is a panel on the side
///        `south + i` (`block_side_bit()`).
inline constexpr uint16_t kFirstBlockShape = 16;
/// @brief `block_shape::id` of a building's box, which no map stores.
inline constexpr uint16_t kBuildingShape = 0xFFFF;
/// @brief Colors of a map's block palette, index 0 (no color) included.
inline constexpr int32_t kBlockColors = 64;

/// @brief The block of one cell on one level.
struct block_ref {
  uint16_t shape = 0;     ///< 0..15: thin walls on these sides, plus every painted one.
  uint8_t turns = 0;      ///< 0..3 quarter turns to the right, seen from above.
  bool flipped = false;   ///< Upside down.
  block_collision collision = block_collision::standard;
  uint8_t color = 0;      ///< 1..63 of the map's block palette, 0 for none.

  /// @brief Whether it is thin walls (and what an unset cell holds).
  bool thin() const { return shape < kFirstBlockShape; }
  friend bool operator==(const block_ref&, const block_ref&) = default;
};

/// @brief The id a `tile_face::block` chunk stores for @p block (below 2^21).
int32_t pack_block(const block_ref& block);
/// @brief The block of a stored id; 0 is a thin wall on the painted sides.
block_ref unpack_block(int32_t id);

/// @brief Bit of side @p side (`south`..`east`) in a thin wall's id and in
///        `block_shape::covers`. 0 for anything else.
constexpr uint8_t block_side_bit(tile_face side) {
  return side >= tile_face::south && side <= tile_face::east
      ? static_cast<uint8_t>(1u << (static_cast<int>(side) - 1))
      : uint8_t{0};
}
/// @brief `block_shape::covers` bits of the cell's top and bottom.
inline constexpr uint8_t kCoversTop = 16, kCoversBottom = 32;

/// @brief The side across the cell from @p side.
constexpr tile_face opposite_side(tile_face side) {
  return static_cast<tile_face>((static_cast<int>(side) + 1) % 4 + 1);
}

// ── Shapes ───────────────────────────────────────────────────────────────────

/// @brief One flat piece of a shape's surface.
struct block_face {
  /// The cell side whose tile it shows; none: it only shows the block's color.
  std::optional<tile_face> side;
  /// Corners in cell space, clockwise seen from outside. A triangle doubles one.
  std::array<vec3, 4> p;
  /// Where each corner is on the side's tile, (0, 0) its top left.
  std::array<vec2, 4> uv;
  vec3 normal; ///< Outward, unit length.
  /// Cell sides (`block_shape::covers` bits) it leans toward: a view that shows
  /// none of them cannot show the face. A slope has its top and a side.
  uint8_t toward = 0;
  uint8_t on = 0; ///< The cell side it lies on, if any (the same bits).
};

/// @brief A shape as it stands in a cell: one turn and flip of a catalogue
///        entry, or one panel of thin walls. Immutable.
struct block_shape {
  std::string name;
  uint16_t id = 0;
  /// Convex pieces, each closed or open only toward the pieces it touches.
  std::vector<std::vector<block_face>> parts;
  std::vector<vec2> foot;  ///< Outline on the ground: convex, clockwise from above.
  float radius = 0.0f;     ///< The outline is a circle of this radius about the middle; 0: it is not.
  float bottom = 0.0f, top = 1.0f; ///< Height range.
  /// Cells its outline spans along x and y; more than one only for a building's
  /// box, whose coordinates run to these and its `top`.
  std::array<int32_t, 2> cells{1, 1};
  uint8_t covers = 0;      ///< Cell sides filled completely (`block_side_bit()`, `kCoversTop`...).
  uint8_t shows = 0;       ///< Slots some face shows: side bits, `kCoversTop` for the top.
  bool walkable = false;   ///< Its top can be stood on.
  /// A surface without thickness: its tile's transparent parts are see-through,
  /// also for its shadow, and a side without a tile shows another side's.
  bool flat = false;
  bool faces_view = false; ///< Flat, and turned to whoever looks (`shape_seen()`).
  bool flipped = false;    ///< Upside down.
  /// `parts_order()`: by which cell side is longer, then by heading. Empty for
  /// a shape of one part, which needs no order: its visible faces never overlap.
  std::vector<std::vector<uint8_t>> part_orders;

  /// @brief The indices of `parts` far to near, looking @p heading at a cell of
  ///        @p cell units. Only for shapes of several parts.
  const std::vector<uint8_t>& parts_order(view_heading heading, vec2 cell) const;

  /// @brief Height of its surface above @p at (cell space), or nothing
  ///        outside the shape.
  std::optional<float> height_at(vec2 at) const;
  /// @brief Whether the ground point @p at is inside the outline, grown by
  ///        @p grow.
  bool contains(vec2 at, float grow = 0.0f) const;
  /// @brief Whether it shows the top slot with a surface other than the cell's
  ///        whole top: the floor above it is then drawn on the shape.
  bool takes_top_tile() const { return (shows & kCoversTop) && !(covers & kCoversTop); }
  /// @brief Its outline seen from the south ((x, z), or from the east with
  ///        @p from_east: (1 - y, z)), as a convex polygon of at most 8 points.
  std::vector<vec2> silhouette(bool from_east) const;
};

/// @brief A catalogue entry.
struct block_shape_info {
  uint16_t id;
  const char* name;  ///< In maps' scripts and tools; never changes.
  const char* title; ///< For the editor.
  const char* group;
};

/// @brief The catalogue in palette order: every shape but the thin wall.
const std::vector<block_shape_info>& block_shape_catalogue();

/// @brief Shape @p id unturned. Null for a thin wall and for an unknown id:
///        such a block draws and collides as a cube.
const block_shape* find_block_shape(uint16_t id);
/// @brief The id of the shape called @p name, 0 for `"thin_wall"`.
std::optional<uint16_t> parse_block_shape(std::string_view name);
/// @brief The name of shape @p id (`"thin_wall"` below `kFirstBlockShape`,
///        `"cube"` for an unknown id).
const char* block_shape_name(uint16_t id);

/// @brief @p block's shape turned and flipped (a cube for an unknown id). Not
///        for thin walls. The reference stays valid.
const block_shape& shape_of(const block_ref& block);
/// @brief @p shape as it stands when seen looking @p heading: a Card turns to the
///        viewer, any other shape is itself. The reference stays valid.
const block_shape& shape_seen(const block_shape& shape, view_heading heading);
/// @brief The panel on @p side of thin walls on the sides @p sides
///        (`block_side_bit()`s, @p side included), mitred with its neighbours.
const block_shape& thin_wall_panel(uint8_t sides, tile_face side);

/// @brief The box of a building of @p w x @p d cells and @p h levels
///        (spec/75_buildings/DESIGN.md section 3.3). Its faces show no slot, only
///        color. The reference stays valid. Safe to call from any thread.
const block_shape& building_shape(int32_t w, int32_t d, int32_t h);

/// @brief Id of the shape that continues in a run (spec/54 D3).
uint16_t ramp_shape_id();
/// @brief The ramp a block rises toward with @p turns (0: north).
tile_face ramp_face_of(uint8_t turns);
/// @brief `ramp_face_of()` the other way round.
uint8_t ramp_turns_of(tile_face ramp);
/// @brief A ramp block's faces with its slope from @p low to @p high of the
///        cell, as one cell of a run has.
std::vector<block_face> ramp_faces(uint8_t turns, float low, float high);

/// @brief Where the tile painted on @p side shows the point @p p of the cell:
///        straight in (DESIGN 3.3).
vec2 planar_block_uv(tile_face side, vec3 p);

/// @brief Edges of the faces of @p block that show slot @p side, in tile space,
///        without the lines inside a flat surface: the reference tile. Empty
///        when the shape never shows that slot. @p side is a side of the map,
///        `floor` for the top slot.
std::vector<std::array<vec2, 2>> block_guide_lines(const block_ref& block, tile_face side);

/// @brief A reference tile of @p size x @p size RGBA pixels: the lines of
///        `block_guide_lines()` on a transparent ground.
std::vector<uint8_t> block_guide_pixels(const block_ref& block, tile_face side, int32_t size);

// ── Color ────────────────────────────────────────────────────────────────────

/// @brief The 16 colors a map without its own palette has (colors 1..16).
const std::vector<color3>& default_block_colors();

/// @brief Brightness of a solid face when no scene light shades it: a fixed
///        light over the viewer's left shoulder (DESIGN 5.2).
/// @param normal  In view space: x right, y toward the viewer, z up.
float block_form_shade(vec3 normal);

} // namespace bdg::genie
