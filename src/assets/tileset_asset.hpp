// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_asset.hpp
 * @brief genie::tileset_asset -- a `.tileset` file: the tiles of one atlas
 *        on one grid shape, grouped into terrain and stamp groups, with
 *        transition corners and typed properties
 *        (spec/29_tilemaps/DESIGN.md sections 3.2, 3.4, 5.2), registered as
 *        "TilesetAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace bdg::genie {

class atlas_asset;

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
enum class tile_collision { None, Full, RampLeft, RampRight };

/// @brief Parses a `collision` property value; unknown reads as `None`.
tile_collision parse_tile_collision(const std::string& value);

/// @brief The built-in schema entries (`collision`, `ramp_heights`,
///        `nav_cost`), always present in every tileset.
const std::vector<tile_property_def>& builtin_tile_properties();

/// @brief Parses `.tileset` JSON text into @p out (DESIGN 5.2) and
///        validates it. Unknown keys are ignored; built-in schema entries
///        are added when missing.
/// @return `false` with @p error set on malformed JSON, a `"format"` newer
///         than 1, or a definition `validate_tileset()` rejects.
bool parse_tileset(const std::string& text, tileset_definition& out, std::string& error);

/// @brief Serializes @p def as `.tileset` JSON text (`"format": 1`).
std::string serialize_tileset(const tileset_definition& def);

/// @brief Checks every invariant of DESIGN 3.2: unique positive ids,
///        `next_*_id` above every id, corner counts matching the grid,
///        corners naming terrain groups, stamp pieces inside their stamp
///        and listed at their `stamp_cell`, variant sizes, property names
///        and types against the schema.
/// @return `false` with @p error set on the first violation.
bool validate_tileset(const tileset_definition& def, std::string& error);

// ── Asset ────────────────────────────────────────────────────────────────────

/// @brief One weighted tile choice.
struct tile_candidate {
  int32_t id = 0;
  float weight = 1.0f;
};

/**
 * @brief A loaded `.tileset` (DESIGN 3.2).
 *
 * The definition lives in a C++ `tileset_definition`; every change mirrors
 * it into the asset's bison fields (`"atlas"`, `"grid"`, `"groups"`,
 * `"tiles"`, `"properties"`, `"next_tile_id"`, `"revision"`) so the
 * Inspector, MCP and scripts can read it. Those fields are a read-only
 * view: edits go through the editing methods below (also bison methods),
 * which validate, rebuild the lookup indices and bump `"revision"`.
 *
 * Threading: `load_contents()` runs under `write_lock()` (spec 03).
 * Everything else is called with the session lock held (dispatch or the
 * render loop), which already serializes edits against readers; readers
 * that may race a background load check `state()` first.
 *
 * Editing methods throw `std::runtime_error` on invalid input and leave
 * the definition unchanged.
 */
class tileset_asset : public asset {
 public:
  explicit tileset_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` so a clone stays a `tileset_asset` with
  ///        the same definition.
  bison::dynamic_ptr clone_ptr() const override;

  bool load_contents(const std::filesystem::path& resolved_path) override;

  // ── Definition ─────────────────────────────────────────────────────────

  /// @brief The current definition.
  const tileset_definition& definition() const {
    return def_;
  }

  /// @brief Replaces the whole definition (the undo/redo primitive of
  ///        `edit_tileset_command`). Adds missing built-in schema entries.
  /// @throws std::runtime_error if @p def is invalid (nothing changes).
  void set_definition(tileset_definition def);

  /// @brief Bumped on every definition change (and load).
  int32_t revision() const {
    return revision_;
  }

  /// @brief The tileset's grid with `cell_size = tile_size` (atlas pixels).
  tile_grid grid() const;

  /// @brief The tile with id @p id, or null.
  const tile_def* tile(int32_t id) const;

  /// @brief The group with id @p id, or null.
  const tile_group* group(int32_t id) const;

  /// @brief Index of group @p id in palette order, or -1.
  int32_t group_index(int32_t id) const;

  /// @brief Tiles whose corners equal @p corners exactly, with weights
  ///        (zero-weight tiles included), in id order.
  const std::vector<tile_candidate>& candidates(const std::vector<int32_t>& corners) const;

  /// @brief Every tile that has corners (full terrain and transition
  ///        tiles), for best-match fallback.
  const std::vector<int32_t>& corner_tiles() const {
    return corner_tiles_;
  }

  /// @brief Whether some tile has both terrain groups @p a and @p b among
  ///        its corners (always true for `a == b`).
  bool has_transition(int32_t a, int32_t b) const;

  /// @brief Shortest chain of terrain groups from @p a to @p b in which
  ///        each consecutive pair `has_transition()`; `{a}` when equal,
  ///        empty when unreachable.
  std::vector<int32_t> transition_path(int32_t a, int32_t b) const;

  /// @brief Resolved property @p name of tile @p tile_id: the tile's own
  ///        value, else its group's (a transition tile: the majority corner
  ///        group's, ties to the later group in palette order), else the
  ///        schema default.
  /// @return `std::nullopt` if @p name is not in the schema; the default
  ///         if @p tile_id is unknown.
  std::optional<tile_property_value> property(int32_t tile_id, const std::string& name) const;

  /// @brief The schema entry named @p name, or null.
  const tile_property_def* property_def(const std::string& name) const;

  /// @brief Resolved `collision` of @p tile_id.
  tile_collision collision(int32_t tile_id) const;

  /// @brief Resolved `ramp_heights` of @p tile_id (`{0, 1}` if malformed).
  std::array<float, 2> ramp_heights(int32_t tile_id) const;

  /// @brief Largest amount, in atlas pixels, by which any tile image
  ///        extends past its cell to the left, top, right and bottom
  ///        (DESIGN 6.5), given the atlas; all 0 without one.
  std::array<float, 4> overhang(const atlas_asset* atlas) const;

  // ── Editing (DESIGN 3.2; each throws std::runtime_error) ──────────────

  int32_t add_group(const std::string& name, tile_group_kind kind);
  /// @brief Removes a group; its tiles become loose (group 0).
  /// @throws if a terrain group is still used in some tile's corners.
  void remove_group(int32_t id);
  /// @brief Replaces group @p id's fields (its id is kept).
  void set_group(int32_t id, tile_group value);
  /// @brief Adds a tile (its `id` is assigned). @return The new id.
  int32_t add_tile(tile_def value);
  /// @brief Removes a tile and clears it from every stamp variant.
  void remove_tile(int32_t id);
  /// @brief Replaces tile @p id's fields (its id is kept).
  void set_tile(int32_t id, tile_def value);
  /// @brief Builds a stamp from @p atlas's slices of @p source (DESIGN 3.5):
  ///        one tile per piece and one variant in source order. With
  ///        @p into_group set, adds the variant (and its tiles) to that
  ///        existing stamp group instead, whose size must match.
  /// @return The stamp group id.
  int32_t add_stamp_from_slices(const atlas_asset& atlas, const std::string& source, const std::string& name,
      int32_t into_group = 0);
  /// @brief Adds a layout of tile ids (row-major) to a stamp group.
  void add_stamp_variant(int32_t group, std::vector<int32_t> layout, float weight = 1.0f);
  /// @brief Replaces the schema; built-ins must keep their type and stay.
  ///        Values for removed names are dropped.
  void set_property_schema(std::vector<tile_property_def> schema);
  /// @brief Sets (or, with no @p value, clears) property @p name on a
  ///        group (`on_group`) or a tile.
  void set_property(bool on_group, int32_t id, const std::string& name, std::optional<tile_property_value> value);
  /// @brief Adds transition tiles between terrain groups @p a and @p b for
  ///        every corner pattern whose image (from @p pattern, tokens
  ///        `{bits}`, `{bits:02}`, `{a}`, `{b}`) is in @p images. Bit i of
  ///        `bits` (1..2^n - 2) sets corner i to @p b. Existing tiles with
  ///        the same image and corners are not duplicated.
  /// @return The number of tiles added.
  int32_t fill_transitions_from_pattern(
      const std::vector<std::string>& images, int32_t a, int32_t b, const std::string& pattern);

  /// @brief Writes the definition as `.tileset` JSON to @p path.
  /// @throws std::runtime_error if the file cannot be written.
  void save_to(const std::filesystem::path& path) const;

 private:
  void apply(tileset_definition def);
  void rebuild_index();
  void sync_fields();

  tileset_definition def_;
  int32_t revision_ = 0;
  std::unordered_map<int32_t, size_t> tile_index_;
  std::unordered_map<int32_t, size_t> group_index_;
  std::map<std::vector<int32_t>, std::vector<tile_candidate>> candidates_;
  std::vector<int32_t> corner_tiles_;
  std::set<std::pair<int32_t, int32_t>> transitions_;
};

/**
 * @brief Register `TilesetAsset` (parent `"Asset"`) and its read-only
 *        record classes `TileGroup`, `Tile`, `TileProperty` in the
 *        `"genie"` bison namespace. Safe to call more than once.
 */
void register_tileset_asset();

} // namespace bdg::genie
