// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_asset.hpp
 * @brief genie::tileset_asset -- a `.tileset` file: the tiles of one atlas
 *        on one grid shape, grouped into terrain and stamp groups, with
 *        transition corners and typed properties
 *        (spec/30_tilemaps/DESIGN.md sections 3.2, 3.4, 5.2), registered as
 *        "TilesetAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/published.hpp"
#include "src/assets/asset.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/math/direction_set.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"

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
    return content_->def;
  }

  /// @brief Replaces the whole definition (the undo/redo primitive of
  ///        `edit_tileset_command`). Adds missing built-in schema entries.
  /// @throws std::runtime_error if @p def is invalid (nothing changes).
  void set_definition(tileset_definition def);

  /// @brief Bumped on every definition change (and load).
  int32_t revision() const {
    return content_->revision;
  }

  /// @brief The tileset's grid with `cell_size = tile_size` (atlas pixels).
  tile_grid grid() const;

  /// @brief The tile with id @p id, or null.
  const tile_def* tile(int32_t id) const;

  /**
   * @brief The atlas image (its number, or -1) @p tile shows at
   *        @p time_seconds: a frame of its `"animation"`
   *        (`floor(t * frame_rate) mod n`, or clamped to the last frame
   *        without @p loop), else its `"image"`. The names are looked up once
   *        per definition and atlas load
   *        (spec/64_directional_sprites/DESIGN.md section 5.2).
   * @param tile  One of `definition()`'s tiles, as `tile()` returns them.
   */
  int32_t image_at(const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop = true) const;

  /// @brief Frames of @p tile's animation in @p atlas; 0 without one.
  int32_t frame_count(const tile_def& tile, const atlas_asset& atlas) const;

  /// @brief The pictures of a building's variant in views of one pitch.
  struct building_pictures {
    /// First image per direction slot, -1 where none was drawn (or, with the
    /// atlas's `"mirror"`, mirrored).
    std::array<int32_t, kDirectionSlots> first{};
    uint16_t mirrored = 0; ///< Bit `s`: slot `s` is drawn mirrored.
    int32_t count = 0;     ///< Frames of every slot's animation.
  };

  /**
   * @brief What the building variant @p tile shows in views of @p pitch
   *        (spec/75_buildings/DESIGN.md section 3.4). A picture without a
   *        direction is the one of a front facing south seen from the south:
   *        `down-left` in a tileset with isometric art, else `down`. A side
   *        view gets only the variant's `image_side`.
   *        A tileset without an `isometric_width` has no isometric pictures.
   * @param tile  One of `definition()`'s tiles. Without a building group it has
   *              no pictures.
   */
  const building_pictures& pictures_of(const tile_def& tile, const atlas_asset& atlas, view_pitch pitch) const;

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
    return content_->corner_tiles;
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

  /// @brief Resolved `occluder` of @p tile_id (`None` for a tileset baked
  ///        before the property existed).
  tile_occluder occluder(int32_t tile_id) const;
  /// @brief Whether any tile of the set occludes; cached per `revision()`.
  bool has_occluders() const;

  /// @brief Resolved `ambient_occluder` of @p tile_id
  ///        (spec/60_tilemap_ambient_occlusion/DESIGN.md section 3.2).
  tile_ambient_occluder ambient_occluder(int32_t tile_id) const;
  /// @brief Whether @p tile_id on a floor stands up as a block for ambient
  ///        occlusion: `Full`, or `Auto` with a `Full` `occluder`.
  bool ambient_raised(int32_t tile_id) const;

  /// @brief Resolved `ramp_heights` of @p tile_id (`{0, 1}` if malformed).
  std::array<float, 2> ramp_heights(int32_t tile_id) const;

  /// @brief Largest amount, in atlas pixels, by which any tile image
  ///        extends past its cell to the left, top, right and bottom
  ///        (DESIGN 6.5), given the atlas; all 0 without one.
  std::array<float, 4> overhang(const atlas_asset* atlas) const;
  /// @brief The most any picture of a building reaches past its box on the
  ///        screen, in cells of the ground (in any direction of it, in any
  ///        view).
  float building_margin(const atlas_asset& atlas) const;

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

  /// @brief Writes the definition as a baked binary `.tileset` to @p path
  ///        (no source tree; the editor saves through
  ///        `toolchains::save_tileset_source()` instead).
  /// @throws std::runtime_error if the file cannot be written.
  void save_to(const std::filesystem::path& path) const;

 private:
  /// @brief What a tile's names stand for in the atlas.
  struct tile_images {
    int32_t still = -1;
    atlas_sequence frames;
  };
  const tile_images& images_of(const tile_def& tile, const atlas_asset& atlas) const;

  mutable std::vector<tile_images> images_; ///< Per tile of the definition. Session thread only.
  mutable int32_t images_revision_ = -1;
  mutable uint64_t images_generation_ = 0;
  /// By tile id, then pitch. Session thread only.
  mutable std::unordered_map<int32_t, std::array<building_pictures, 3>> pictures_;
  mutable int32_t pictures_revision_ = -1;
  mutable uint64_t pictures_generation_ = 0;
  mutable float pictures_margin_ = 0.0f;
  void resolve_pictures(const atlas_asset& atlas) const;
  /// A definition with its lookups. Never changed after it is published.
  struct content {
    tileset_definition def;
    int32_t revision = 0;
    bool has_occluders = false;
    std::unordered_map<int32_t, size_t> tile_index;
    std::unordered_map<int32_t, size_t> group_index;
    std::map<std::vector<int32_t>, std::vector<tile_candidate>> candidates;
    std::vector<int32_t> corner_tiles;
    std::set<std::pair<int32_t, int32_t>> transitions;

    const tile_def* tile(int32_t id) const;
    const tile_group* group(int32_t id) const;
    int32_t index_of_group(int32_t id) const;
    const tile_property_def* property_def(const std::string& name) const;
    std::optional<tile_property_value> property(int32_t tile_id, const std::string& name) const;
    tile_occluder occluder(int32_t tile_id) const;
  };
  published<content> content_;

  void apply(tileset_definition def);
  /// @brief Index @p def and make it the content, one revision later.
  void publish(tileset_definition def);
  void sync_fields();
};

/// @brief The frame, in `[0, count)`, the animation of @p tile shows at
///        @p time_seconds (`tileset_asset::image_at()`).
int32_t tile_frame_at(const tile_def& tile, int32_t count, double time_seconds, bool loop);

/**
 * @brief Register `TilesetAsset` (parent `"Asset"`) and its read-only
 *        record classes `TileGroup`, `Tile`, `TileProperty` in the
 *        `"genie"` bison namespace. Safe to call more than once.
 */
void register_tileset_asset();

} // namespace bdg::genie
