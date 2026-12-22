// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_definition.hpp
 * @brief The tileset definition model (spec/30_tilemaps/DESIGN.md sections
 *        3.2, 3.4, 5.2), its JSON source form and its baked binary form
 *        (spec/40_binary_baked_assets). Shared by `tileset_asset` (engine)
 *        and the tileset toolchains, so it carries no engine dependency.
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace bdg::genie {

// ── Definition model ─────────────────────────────────────────────────────────

/// @brief Kind of a tile group (DESIGN 3.2).
enum class tile_group_kind { Terrain, Stamp };

/// @brief Type of a tile property (DESIGN 3.4). `Key` values are strings
///        naming one of a fixed set (e.g. `collision`'s `None`/`Full`/...).
enum class tile_property_type { Bool, Int, Float, String, Key, FloatList };

/// @brief A property value; the alternative matches its
///        `tile_property_type` (`Key` and `String` are both `std::string`).
using tile_property_value = std::variant<bool, int32_t, float, std::string, std::vector<float>>;

/// @brief Property values by name.
using tile_property_map = std::map<std::string, tile_property_value>;

/// @brief One schema entry: a property every tile can have.
struct tile_property_def {
  std::string name;
  tile_property_type type = tile_property_type::Bool;
  tile_property_value default_value = false;
  friend bool operator==(const tile_property_def&, const tile_property_def&) = default;
};

/// @brief A tileset's grid (DESIGN 3.2 `"grid"`).
struct tileset_grid {
  tile_orientation orientation = tile_orientation::Orthogonal;
  vec2 tile_size{32.0f, 32.0f};  ///< Atlas pixels; iso/hex: cell bounding box.
  float hex_side = 0.0f;         ///< Atlas pixels, hexagonal only.
  stagger_axis axis = stagger_axis::Y;
  friend bool operator==(const tileset_grid& a, const tileset_grid& b) {
    return a.orientation == b.orientation && a.tile_size.x == b.tile_size.x && a.tile_size.y == b.tile_size.y &&
        a.hex_side == b.hex_side && a.axis == b.axis;
  }
};

/// @brief A terrain or stamp group.
struct tile_group {
  int32_t id = 0;
  std::string name;
  tile_group_kind kind = tile_group_kind::Terrain;
  std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
  tile_property_map properties;
  // Stamps only:
  std::array<int32_t, 2> size{1, 1};    ///< `[cols, rows]`.
  std::array<int32_t, 2> anchor{0, 0};  ///< Stamp cell under the cursor.
  /// Row-major `cols * rows` tile ids per variant, 0 = leave the cell.
  std::vector<std::vector<int32_t>> variants;
  std::vector<float> variant_weights;  ///< Empty = all 1.
  friend bool operator==(const tile_group&, const tile_group&) = default;
};

/// @brief One tile.
struct tile_def {
  int32_t id = 0;
  std::string image;      ///< Atlas image name.
  std::string animation;  ///< Optional atlas animation (`"<base>_<anim>"`).
  float frame_rate = 8.0f;
  /// Terrain group (full tile), stamp group (stamp piece), or 0
  /// (transition tile when `corners` is set, loose tile otherwise).
  int32_t group = 0;
  /// Terrain group per cell vertex (`tile_grid` vertex order); empty for
  /// stamp pieces and loose tiles.
  std::vector<int32_t> corners;
  std::array<int32_t, 2> stamp_cell{0, 0};
  float weight = 1.0f;
  tile_property_map properties;
  friend bool operator==(const tile_def&, const tile_def&) = default;
};

/// @brief A whole tileset definition -- what a `.tileset` file holds.
struct tileset_definition {
  std::string atlas;
  tileset_grid grid;
  int32_t next_tile_id = 1;
  int32_t next_group_id = 1;
  std::vector<tile_property_def> schema;  ///< Built-ins first.
  std::vector<tile_group> groups;         ///< Palette order.
  std::vector<tile_def> tiles;
  friend bool operator==(const tileset_definition&, const tileset_definition&) = default;
};

/// @brief `collision` values (DESIGN 5.3).
/// `Sprite` uses the tile image's atlas collider (spec/27_sprite_sorting/
/// DESIGN.md section 3.7), or the whole cell when the image has none.
enum class tile_collision { None, Full, RampLeft, RampRight, Sprite };

/// @brief Parses a `collision` property value; unknown reads as `None`.
tile_collision parse_tile_collision(const std::string& value);

/// @brief `occluder` values (spec/50_light_occlusion/DESIGN.md section 3.2):
///        `Full` is the whole cell, `Collision` the tile's collision shapes.
enum class tile_occluder { None, Full, Collision };

/// @brief Parses an `occluder` property value; unknown reads as `None`.
tile_occluder parse_tile_occluder(const std::string& value);

/// @brief `ambient_occluder` values (spec/59_tilemap_ambient_occlusion/
///        DESIGN.md section 3.2): whether a floor tile stands up as a block and
///        whether a face darkens the faces it meets.
enum class tile_ambient_occluder { Auto, None, Full };

/// @brief Parses an `ambient_occluder` property value; unknown reads as `Auto`.
tile_ambient_occluder parse_tile_ambient_occluder(const std::string& value);

/// @brief The built-in schema entries (`collision`, `ramp_heights`,
///        `nav_cost`, `occluder`, `one_way`, `ambient_occluder`), always present in every tileset.
const std::vector<tile_property_def>& builtin_tile_properties();

/// @brief Parses tileset definition JSON text (a `.tileset.json` source) into @p out (DESIGN 5.2) and
///        validates it. Unknown keys are ignored; built-in schema entries
///        are added when missing.
/// @return `false` with @p error set on malformed JSON, a `"format"` newer
///         than 1, or a definition `validate_tileset()` rejects.
bool parse_tileset(const std::string& text, tileset_definition& out, std::string& error);

/// @brief Serializes @p def as tileset definition JSON text (`"format": 1`).
std::string serialize_tileset(const tileset_definition& def);

/// @brief Checks every invariant of DESIGN 3.2: unique positive ids,
///        `next_*_id` above every id, corner counts matching the grid,
///        corners naming terrain groups, stamp pieces inside their stamp
///        and listed at their `stamp_cell`, variant sizes, property names
///        and types against the schema.
/// @return `false` with @p error set on the first violation.
bool validate_tileset(const tileset_definition& def, std::string& error);

// ── Baked form ───────────────────────────────────────────────────────────────

namespace baked {

/// @brief Bumped whenever the baked tileset tree changes shape.
constexpr uint32_t kTilesetFormatVersion = 1;

/// @brief Encode @p def (already validated) as a baked `.tileset` file.
std::vector<uint8_t> encode_tileset(const tileset_definition& def);

/**
 * @brief Decode and validate a baked `.tileset` file.
 * @throws baked_error on a non-baked, stale, truncated or corrupt file, or a
 *         definition `validate_tileset()` rejects.
 */
tileset_definition decode_tileset(const uint8_t* bytes, size_t size);

} // namespace baked

} // namespace bdg::genie
