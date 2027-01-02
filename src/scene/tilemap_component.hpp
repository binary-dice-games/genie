// MIT License © 2026 Binary Dice Games
/**
 * @file tilemap_component.hpp
 * @brief genie::tilemap_component -- one tile layer: a sparse grid of tile
 *        ids drawn with a tileset (spec/30_tilemaps/DESIGN.md section 3.3),
 *        registered as "TilemapComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/tileset_asset.hpp"
#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/math/scene_grid.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/component.hpp"
#include "src/scene/texture_filter_field.hpp"
#include "src/scene/tile_face.hpp"
#include "src/scene/tilemap_collision.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace bdg::genie {

enum class view_heading : unsigned char; // src/math/view_2d.hpp

class scene;

class asset_manager;
class atlas_asset;
class building_index;
class object;
class tilemap_ao_cache;

/// @brief Tiles per chunk (`kTileChunkSize` squared).
inline constexpr int32_t kTileChunkCells = kTileChunkSize * kTileChunkSize;

/// @brief Bit that project 53's first volume maps set on a wall painted from
///        the south or west. Loading moves such a tile to the face it was
///        painted on. `kTileIdMask` removes it.
inline constexpr int32_t kTileMirrored = int32_t{1} << 30;
inline constexpr int32_t kTileIdMask = kTileMirrored - 1;
/// @brief The tile of a ramp that shows only its block's color: a ramp to
///        everything that reads one, with no image (spec/71_block_shapes 3.5).
inline constexpr int32_t kSolidRampTile = int32_t{1} << 22;

/// @brief The ramp run through one ramp cell (spec/54_tilemap_levels DESIGN
///        3.1): the maximal line of contiguous cells holding the same ramp on
///        the same level, along its rise. The run rises exactly one level
///        over its `length` cells; the cell is the `index`-th from the low end.
struct ramp_run {
  tile_face face = tile_face::ramp_north;
  int32_t level = 0;
  int32_t index = 0;
  int32_t length = 1;
  /// @brief Height of the cell's low and high edges, in levels.
  float low() const { return static_cast<float>(level) + static_cast<float>(index) / static_cast<float>(length); }
  float high() const {
    return static_cast<float>(level) + static_cast<float>(index + 1) / static_cast<float>(length);
  }
};

/// @brief One face of one cell's block.
struct tile_edge {
  tile_coord cell;
  tile_face face = tile_face::south;
};

/**
 * @brief One tile layer of a tilemap (DESIGN 3.3).
 *
 * Every map holds **faces** (spec/57_one_tilemap_model/DESIGN.md): floors,
 * walls (spec/53_view_directions/DESIGN.md section 3.3) and ramps on levels
 * (spec/54_tilemap_levels). The `face_ref` argument of the tile calls picks
 * the surface; without it every call acts on the floor of level 0. A flat
 * map is one whose faces are all level-0 floors. Which faces a map may hold
 * follows from its grid and cell (`takes_structure()`).
 *
 * A map holds named **pages** (spec/45_animated_tilemap), each its own set of
 * tiles; only the active one (`"page"`) is drawn, picked, collided, casting
 * shadows and baked. The default page is named `""` and lives in `"chunks"`;
 * the others are `{name, chunks}` records in `"pages"`.
 *
 * Tiles live in sparse 16 x 16 chunks: an
 * index-keyed array whose entries are `vector<int32_t>` of
 * `4 + 256` values, `[cx, cy, face, level, id(0,0), id(1,0), ...]`
 * (row-major, 0 = empty). An older `[cx, cy, ids...]` entry reads as the
 * floor of level 0. Bison keys are hashes, so chunk coordinates are stored in the
 * value rather than as named keys. Empty chunks are dropped.
 *
 * All writes go through `set_tiles()`, which keeps the C++ chunk index and
 * per-chunk revisions in step and marks the chunks it changed dirty in the
 * owning layer's quad tree. After a raw write to `"chunks"` (deserialization,
 * prefab revert) call `invalidate()`; the index is also rebuilt lazily when
 * a page's array object changes identity. Chunk revisions are unique across
 * pages, so switching page reads as every chunk changing.
 *
 * Holds no physics or GPU state (spec/11_physics "zero live engine
 * state"). Cell coordinates are `int16_t`-ranged (|x|, |y| <= 32767).
 */
class tilemap_component : public component {
 public:
  explicit tilemap_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()`: a clone copies the tiles (fields) but not
  ///        the derived index or the resolved tileset.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<tilemap_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  // ── Tiles ──────────────────────────────────────────────────────────────
  // A `page` argument names the page to act on; omitted, the active one. An
  // unknown page reads as empty and ignores writes.

  /// @brief A page argument: nullopt means the active page.
  using page_ref = std::optional<std::string>;

  /// @brief Tile value at @p c, or 0 (always 0 for a face the map cannot
  ///        hold).
  int32_t get_tile(tile_coord c, const page_ref& page = std::nullopt, face_ref at = {}) const;

  /// @brief Writes @p ids at @p cells (same length; extra entries of the
  ///        longer one are ignored). Cells out of the `int16` range are
  ///        skipped. A non-zero id written to a floor or ramp face clears
  ///        the cell's other floor and ramps on that level.
  /// @return The previous id of each written cell (the undo payload).
  /// @throws std::runtime_error for a non-default @p at that
  ///         `takes_structure()` rejects.
  std::vector<int32_t> set_tiles(const std::vector<tile_coord>& cells, const std::vector<int32_t>& ids,
      const page_ref& page = std::nullopt, face_ref at = {});

  /// @brief Visits every stored chunk: its chunk coordinate and its
  ///        `kTileChunkCells` ids (row-major).
  void for_each_chunk(const std::function<void(tile_coord chunk, const int32_t* ids)>& fn,
      const page_ref& page = std::nullopt, face_ref at = {}) const;

  /// @brief The `kTileChunkCells` ids (row-major) of chunk @p chunk on
  ///        surface @p at, or null when that chunk is not stored. One index
  ///        lookup: visit a few chunks with this rather than scanning them
  ///        all with `for_each_chunk()`. The pointer is valid until the next
  ///        write to the page.
  const int32_t* chunk_tiles(tile_coord chunk, face_ref at = {}, const page_ref& page = std::nullopt) const;

  /// @brief Whether any surface of the page stores chunk @p chunk.
  bool has_chunk(tile_coord chunk, const page_ref& page = std::nullopt) const;

  /// @brief Coordinates of every stored chunk, sorted.
  std::vector<tile_coord> chunk_coords(const page_ref& page = std::nullopt, face_ref at = {}) const;

  /// @brief Every surface the page holds tiles on, floor first; not the
  ///        blocks, which are no tiles (`block_levels()`). Cached per
  ///        page until a chunk is added or dropped.
  std::vector<face_ref> faces(const page_ref& page = std::nullopt) const;
  /// @brief The levels with a block (spec/71_block_shapes), ascending.
  std::vector<int32_t> block_levels(const page_ref& page = std::nullopt) const;

  /// @brief `faces()`, a `tile_face::block` entry per level with blocks and
  ///        the faces and levels with buildings: every surface that holds
  ///        something.
  std::vector<face_ref> filled(const page_ref& page = std::nullopt) const;

  /**
   * @brief The page's buildings (spec/75_buildings/DESIGN.md section 3.2), kept
   *        until one of them or the tileset changes.
   * @param tileset  Gives their boxes; omitted, the cached one. Without a
   *                 loaded tileset there are none.
   * @return Valid until the next call for the same page.
   */
  const building_index& buildings(const tileset_asset* tileset = nullptr, const page_ref& page = std::nullopt) const;

  /// @brief Changes whenever a tile of the active page's chunk @p chunk
  ///        does, and differs between pages; 0 for an absent chunk. Not
  ///        serialized.
  uint64_t chunk_revision(tile_coord chunk, face_ref at = {}) const;

  /// @brief Increments on every tile change of the active page, on a page
  ///        switch and on `invalidate()`. Not serialized.
  uint64_t revision() const {
    if (tile_sprite_)
      active_page(); // counts a turn to another page
    return revision_;
  }

  /// @brief Inclusive bounds `{x0, y0, x1, y1}` of non-empty cells, or
  ///        `std::nullopt` for an empty page. Of a building face, the cells
  ///        its buildings cover.
  std::optional<std::array<int32_t, 4>> bounds(const page_ref& page = std::nullopt, face_ref at = {}) const;

  // ── Faces (spec/57_one_tilemap_model DESIGN 3.2) ───────────────────────

  /// @brief Whether any page holds a face other than the floor of level 0:
  ///        a wall, a ramp or an upper floor.
  bool has_structure() const;

  /**
   * @brief Whether the map may hold walls, ramps and upper levels: not a
   *        tile sprite, an orthogonal grid (@p tileset, else the cached
   *        one; unknown counts as orthogonal), and whole scene cells
   *        (`"cell_divisions"` resolving to 1) unless it already holds
   *        structure. Other maps take level-0 floors only.
   */
  bool takes_structure(const tileset_asset* tileset = nullptr) const;
  /// @brief `"wall_thickness"`: width of a wall's collision strip.
  float wall_thickness() const {
    return cached_field_or<float>(*this, wall_thickness_field_, bison::key_t{"wall_thickness"}, 4.0f);
  }

  /// @brief True the first time only: the "cannot draw this map's walls"
  ///        warning is logged once.
  bool warn_walls_once() const { return !std::exchange(warned_walls_, true); }

  /// @brief The ramp on level @p level of cell @p c, or `floor` if there is
  ///        none. A flat map has none.
  tile_face ramp_at(tile_coord c, int32_t level, const page_ref& page = std::nullopt) const;

  /// @brief The run of the ramp on level @p level of cell @p c, or nullopt
  ///        if the cell holds no ramp there. Runs are at most 256 cells.
  std::optional<ramp_run> ramp_run_at(tile_coord c, int32_t level, const page_ref& page = std::nullopt) const;

  /// @brief Height in levels of the walkable surface at @p cell_point (a
  ///        point in cell units, `x + 0.5` being the middle of column x) on
  ///        level @p level: the ramp's height there, else @p level if the
  ///        cell has a floor (level 0 always does), else nullopt.
  std::optional<float> floor_height_at(vec2 cell_point, int32_t level, const page_ref& page = std::nullopt) const;

  // ── Blocks (spec/71_block_shapes DESIGN 3.5, 8) ────────────────────────

  /// @brief The block of @p c on @p level. A default one (thin walls on the
  ///        painted sides) where none was set.
  block_ref block_at(tile_coord c, int32_t level, const page_ref& page = std::nullopt) const;
  /// @brief The sides of @p c with a thin wall on @p level (`block_side_bit()`):
  ///        those its block names and those with a tile. 0 when another shape
  ///        fills the cell.
  uint8_t thin_wall_sides(tile_coord c, int32_t level, const page_ref& page = std::nullopt) const;
  /// @brief Puts @p block in @p cells; a default one removes what is there. The
  ///        tiles of the cells' sides stay. A Ramp also makes its ramp tile
  ///        (`kSolidRampTile` unless the cell has one), and any other block
  ///        removes the cell's ramp. Warns and does nothing on a map that
  ///        cannot `takes_structure()`.
  void set_blocks(const std::vector<tile_coord>& cells, int32_t level, const block_ref& block,
      const page_ref& page = std::nullopt);
  /// @brief World height of the surface at the world point @p world on
  ///        @p level: a block's or ramp's top there, else the level's floor.
  float block_height_at(vec2 world, int32_t level) const;
  /// @brief The block palette: `[i - 1]` is color `i`. The map's
  ///        `"block_colors"`, or `default_block_colors()`.
  std::vector<color3> block_colors() const;
  void set_block_colors(const std::vector<color3>& colors);

  /// @brief The grid line segment nearest to world point @p world.
  tile_edge world_to_edge(const tileset_asset* tileset, vec2 world) const;

  /// @brief Rebuilds the chunk index of the active page (repairing malformed
  ///        entries: wrong lengths padded/truncated, bad coordinates
  ///        dropped) and bumps `revision()`.
  void invalidate();

  // ── Pages ──────────────────────────────────────────────────────────────

  /// @brief The `"page"` field: the active page's name, or on a tile sprite
  ///        the name of a set of directional ones (`directional()`).
  const std::string& page() const;

  /// @brief The direction sets `"page"` can name, in the
  ///        order of their first pages. Empty on anything but a tile sprite.
  std::vector<std::string> page_sets() const;

  /**
   * @brief Whether `"page"` names a direction set: a tile sprite without a
   *        page of that name has at least two called `<page>-<direction>`
   *        (`split_direction()`). Each view then shows the page of the side
   *        it sees (spec/64_directional_sprites/DESIGN.md section 6).
   */
  bool directional() const;

  /// @brief How finely the object should turn to show every page of the set
  ///        (`directions_shown()`): 8 or 16, or 0 unless `directional()`.
  int directions_shown() const;

  /// @brief The page used where none is named: `page()`, or of a direction
  ///        set the one for the object's facing that the simulation uses,
  ///        whatever any view shows.
  const std::string& active_page() const;

  /// @brief The page a view looking @p heading draws, as the argument of the
  ///        functions above: nullopt (the active one) unless `directional()`.
  page_ref shown_page(view_heading heading) const;

  /// @brief The pages some view may show, without repeats.
  std::vector<std::string> shown_pages() const;

  /// @brief Makes @p name the active page. A name with no page is kept (it
  ///        draws nothing) and logs one warning.
  void set_page(const std::string& name);

  /// @brief Whether @p name is a page (`""` always is).
  bool has_page(const std::string& name) const;

  /// @brief The named pages, in order (the default page is not listed).
  std::vector<std::string> page_names() const;

  /// @brief Bytes of cell ids held in chunks, over every page.
  uint64_t memory_bytes() const;

  /// @brief Position of @p name in `page_names()`, or -1.
  int32_t page_position(const std::string& name) const;

  /// @brief Adds page @p name at @p index (-1: last) with a copy of
  ///        @p chunks (null: empty).
  /// @throws std::runtime_error for an empty or taken name.
  void add_page(const std::string& name, int32_t index = -1, const bison::dynamic_ptr& chunks = {});

  /// @brief Adds page @p name after @p source, with its tiles.
  /// @throws std::runtime_error if @p source is unknown or @p name is taken.
  void duplicate_page(const std::string& source, const std::string& name);

  /// @brief Renames a named page; the active page stays active.
  /// @throws std::runtime_error if @p from is not a named page or @p to is
  ///         empty or taken.
  void rename_page(const std::string& from, const std::string& to);

  /// @brief Removes a named page; removing the active one activates `""`.
  /// @throws std::runtime_error if @p name is not a named page.
  void remove_page(const std::string& name);

  /// @brief A deep copy of @p page's chunk array (null if it has none).
  bison::dynamic_ptr copy_chunks(const std::string& page) const;

  // ── Mirroring ──────────────────────────────────────────────────────────

  bool flip_x() const {
    return cached_field_or<bool>(*this, flip_x_field_, bison::key_t{"flip_x"}, false);
  }
  bool flip_y() const {
    return cached_field_or<bool>(*this, flip_y_field_, bison::key_t{"flip_y"}, false);
  }
  /// @brief `"flip_pivot"`: the mirrored-around point, in cells.
  vec2 flip_pivot() const;

  /// @brief Sets `"flip_pivot"` to the centre of the painted cells of all
  ///        pages (`[0, 0]` for an empty map).
  void center_flip_pivot(const tileset_asset* tileset);

  /// @brief The mirror as a local-space transform (identity when unflipped).
  transform2d mirror(const tileset_asset* tileset) const;

  // ── Playback ───────────────────────────────────────────────────────────

  /// @brief Cached `"texture_filter"`: how the tiles are sampled; none
  ///        (`"Inherit"`): as the layer says (spec/73_texture_filtering).
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(*this, texture_filter_field_);
  }

  /// @brief `"loop"`: false plays each tile animation once.
  bool loop() const {
    return cached_field_or<bool>(*this, loop_field_, bison::key_t{"loop"}, true);
  }
  /// @brief `"playing"`: false pauses the tile animations.
  bool playing() const {
    return cached_field_or<bool>(*this, playing_field_, bison::key_t{"playing"}, true);
  }
  /// @brief Whether each tile sorts on its own on `YSort`/`Axis` layers.
  ///        Always true for a `TilemapComponent` (its floors are ground and
  ///        its walls sort by rows); a tile sprite's `"sort_per_tile"`
  ///        field (default false) decides for it.
  bool sort_per_tile() const {
    return !tile_sprite_ || cached_field_or<bool>(*this, sort_per_tile_field_, bison::key_t{"sort_per_tile"}, false);
  }

  /// @brief `"time_offset"`: seconds a looping map's animations run ahead of
  ///        their clock, so maps sharing one do not animate in step.
  float time_offset() const {
    return cached_field_or<float>(*this, time_offset_field_, bison::key_t{"time_offset"}, 0.0f);
  }

  /// @brief The time tile animations are shown at: `playback_time()` when
  ///        set, else @p session_seconds, plus `time_offset()` when looping
  ///        (a page played once always runs from its first frame).
  double tile_time(double session_seconds) const {
    return playback_time_.value_or(session_seconds) + (loop() ? static_cast<double>(time_offset()) : 0.0);
  }

  /// @brief The map's own animation time, set by `animation_manager`; unset,
  ///        tiles follow the session clock. Runtime only.
  std::optional<double> playback_time() const {
    return playback_time_;
  }
  void set_playback_time(std::optional<double> seconds) {
    playback_time_ = seconds;
  }

  /// @brief The session clock time the map was last drawn with (where a
  ///        pause freezes it).
  double drawn_time() const {
    return drawn_time_;
  }
  void set_drawn_time(double seconds) const {
    drawn_time_ = seconds;
  }

  /// @brief Replays the active page from its first frame.
  void restart() {
    ++restart_count_;
    playback_finished_ = false;
  }
  uint32_t restart_count() const {
    return restart_count_;
  }

  /// @brief Whether a page with `"loop"` off has played through, set by
  ///        `animation_manager`. Runtime only.
  bool playback_finished() const {
    return playback_finished_;
  }
  void set_playback_finished(bool finished) {
    playback_finished_ = finished;
  }

  // ── Tileset and geometry ───────────────────────────────────────────────

  /// @brief Sets the tileset lookup path and drops the cached pointer.
  void set_tileset(const std::string& path);

  /// @brief The `"tileset"` path.
  const std::string& tileset_path() const;

  /// @brief The referenced tileset, loaded through @p manager on first use
  ///        (or after `set_tileset()`); null if unset or out of sandbox.
  ///        It may still be loading -- check its `state()`.
  tileset_asset* resolved_tileset(asset_manager& manager);

  /// @brief Uses already-resolved @p tileset and @p atlas (in-process
  ///        callers and tests that hold the assets themselves) instead of
  ///        loading them through an asset manager.
  void use_assets(std::shared_ptr<tileset_asset> tileset, std::shared_ptr<atlas_asset> atlas);

  /// @brief The cached tileset pointer, without loading (null if never
  ///        resolved).
  tileset_asset* cached_tileset() const {
    return tileset_.get();
  }

  /// @brief The tileset's atlas, loaded through @p manager (and re-resolved
  ///        when the tileset's `"atlas"` changes); null without a tileset.
  ///        It may still be loading.
  atlas_asset* resolved_atlas(asset_manager& manager);

  /// @brief The cached atlas pointer, without loading.
  atlas_asset* cached_atlas() const {
    return atlas_.get();
  }

  /// @brief Records the render geometry inputs (DESIGN 6.5): @p stamp
  ///        identifies tileset/atlas identity, revision and load state;
  ///        @p overhang is how far tile images reach past their cells in
  ///        local units (left, up, right, down).
  /// @return Whether @p stamp differs from the last recorded one (the
  ///         owner's quad-tree entries then need rebuilding).
  bool update_geometry(uint64_t stamp, std::array<float, 4> overhang) {
    overhang_ = overhang;
    if (stamp == geometry_stamp_)
      return false;
    geometry_stamp_ = stamp;
    return true;
  }

  /// @brief The last recorded overhang (all 0 before `update_geometry()`).
  std::array<float, 4> overhang() const {
    return overhang_;
  }

  /**
   * @brief The map's cell. On the scene grid (`on_scene_grid()`) it is the
   *        scene's `"cell_size"` divided by `divisions()`, square; off it,
   *        `authored_cell_size()` (spec/56_scene_grid/DESIGN.md 3.4).
   */
  vec2 cell_size(const tileset_asset* tileset) const;

  /// @brief `"cell_size"`, or @p tileset's `tile_size` when it is zero: the
  ///        cell of a map off the scene grid, and the hint that picks
  ///        `divisions()` when `"cell_divisions"` is 0.
  vec2 authored_cell_size(const tileset_asset* tileset) const;

  /// @brief `"cell_divisions"` (0 = from the authored cell size): how many
  ///        map cells span one scene cell along each axis.
  int32_t cell_divisions() const {
    return cached_field_or<int32_t>(*this, cell_divisions_field_, bison::key_t{"cell_divisions"}, 0);
  }

  /**
   * @brief Map cells per scene cell in use, 1..8: `"cell_divisions"` when
   *        set, else the scene cell over the authored cell height, rounded.
   *        A map with structure (`has_structure()`) always uses 1: its
   *        walls and levels are scene cells (spec/57 DESIGN 3.2). Only
   *        meaningful on the scene grid.
   */
  int32_t divisions(const tileset_asset* tileset) const;

  /// @brief The scene whose grid this map lies on: its owner's layer's
  ///        scene, or null when detached.
  const scene* grid_scene() const;

  /// @brief Whether the map's cells are snapped to the scene grid: its owner
  ///        is in a scene's layer, and it is not a tile sprite
  ///        (spec/56_scene_grid/DESIGN.md 3.4).
  bool on_scene_grid() const;

  /**
   * @brief The map's grid origin, in map cells (`cell_size()`): its owner's
   *        world position (`z` from its effective elevation) rounded to the
   *        nearest point of the map's lattice, ties away from zero. Drawing,
   *        collision, navigation and picking place the map there; the
   *        position field keeps its authored value.
   */
  grid_cell grid_origin(const tileset_asset* tileset = nullptr) const;

  /// @brief The scene level the map's own level 0 is on: its grid origin's
  ///        `z` in scene levels (`floor(z / divisions())`) on the scene grid,
  ///        else its owner's elevation rounded.
  int32_t grid_level(const tileset_asset* tileset = nullptr) const;

  /// @brief The map's height in scene levels: its grid origin's `z` over
  ///        `divisions()` on the scene grid (a whole number of map cells),
  ///        else its owner's height over `level_unit()`.
  float grid_elevation(const tileset_asset* tileset = nullptr) const;

  /// @brief World units per level: the scene's cell, or the authored cell
  ///        height of a detached map.
  float level_unit() const;

  /**
   * @brief The depth row of the scene grid that the map's tile row @p row
   *        lies in: `grid_index()` of the row centre's world y, in
   *        `level_unit()` cells (spec/56_scene_grid/DESIGN.md 3.3 and 3.4).
   *        The one rule physics, navigation and occluders use to place a
   *        map's rows in a vertical-plane scene.
   */
  int32_t row_slice(const tileset_asset* tileset, int32_t row) const;

  /// @brief The grid of `cell_size()` cells in the owning object's local
  ///        space.
  tile_grid grid(const tileset_asset* tileset) const;

  /// @brief Local tile space to world: the owning object's world transform
  ///        (identity when detached) after the mirror. @p tileset gives the
  ///        cell size; omitted, the cached one does.
  transform2d world_transform(const tileset_asset* tileset = nullptr) const;

  /// @brief @p base snapped to the scene grid: translation only, rounded to
  ///        the map's lattice (`on_scene_grid()`), else @p base unchanged.
  transform2d snapped(const transform2d& base, const tileset_asset* tileset) const;

  /// @brief `world_transform()` at the owner's drawn position
  ///        (`object::draw_transform()`).
  transform2d draw_transform(const tileset_asset* tileset = nullptr) const;

  /// @brief The owning object, or null.
  object* owner() const;

  /// @brief Points the `component_owner` back-pointer at @p obj. It is
  ///        never serialized, so a tilemap loaded from disk has none until
  ///        its layer indexes it (`layer::insert_object_cells()`), which
  ///        calls this; without it the map would draw at the origin.
  void bind_owner(object& obj);

  /// @brief Cell under world point @p world.
  tile_coord world_to_cell(const tileset_asset* tileset, vec2 world) const;

  /// @brief World position of @p c's centre.
  vec2 cell_to_world(const tileset_asset* tileset, tile_coord c) const;

  // ── Appearance (cached for the render pass) ────────────────────────────

  color4 color() const;
  float emissive() const {
    return cached_field_or<float>(*this, emissive_field_, bison::key_t{"emissive"}, 0.0f);
  }
  bool collision_enabled() const {
    return cached_field_or<bool>(*this, collision_field_, bison::key_t{"collision"}, true);
  }
  int32_t seed() const {
    return cached_field_or<int32_t>(*this, seed_field_, bison::key_t{"seed"}, 0);
  }

  // ── Shadows (spec/33_2d_shadows/DESIGN.md section 5.3) ─────────────────
  // One setting for the whole map: either every tile is a standing card or
  // every tile is floor.

  /// @brief `"cast_shadows"`: every tile of a tile sprite throws a shadow.
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"receive_shadows"`: shadows falling on the tiles darken them.
  bool receives_shadows() const {
    return cached_field_or<bool>(*this, receive_shadows_field_, bison::key_t{"receive_shadows"}, true);
  }
  /// @brief Whether the tiles are part of the ground (never cast). True for
  ///        every `TilemapComponent`: its walls are faces. False
  ///        for a `TileSpriteComponent`, whose tiles stand upright (a
  ///        billboard under perspective; spec/56_scene_grid/DESIGN.md 3.5).
  bool flat_on_ground() const { return !tile_sprite_; }

  /// @brief Whether this is a `TileSpriteComponent`: upright tile art that
  ///        moves freely with its pose, never snapped to the scene grid
  ///        (spec/56_scene_grid/DESIGN.md section 3.5).
  bool tile_sprite() const { return tile_sprite_; }
  /// @brief `"occlusion"`: the map's occluder tiles block light
  ///        (spec/50_light_occlusion/DESIGN.md section 3.2); default true.
  bool occludes() const { return cached_field_or<bool>(*this, occlusion_field_, bison::key_t{"occlusion"}, true); }
  /// @brief `"light_mask"`: bit mask of the lights the occluder tiles block.
  uint32_t occluder_light_mask() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, light_mask_field_, bison::key_t{"light_mask"}, 1));
  }

  /// @brief Per-chunk occluder outlines (`tilemap_chunk_occluders()`),
  ///        cached by `gather_occluder_edges()`, by level, chunk x and y.
  ///        `stamp` identifies the tileset state the entries were built for.
  struct occluder_cache {
    uint64_t instance = 0; ///< Set on first use; tells one map's cache from another's.
    uint64_t stamp = 0;
    std::map<std::array<int32_t, 3>, std::pair<uint64_t, tile_occluder_outline>> chunks;
  };
  occluder_cache& occluders() const { return occluder_cache_; }

  // ── Ambient occlusion (spec/60_tilemap_ambient_occlusion/DESIGN.md) ─────

  /// @brief `"ambient_occlusion"`: darken the edges and corners where the
  ///        map's faces meet. A tile sprite ignores it.
  bool ambient_occlusion() const {
    return cached_field_or<bool>(*this, ambient_occlusion_field_, bison::key_t{"ambient_occlusion"}, false);
  }
  /// @brief `"ao_strength"`: how much of its colour an edge loses, 0-1.
  float ao_strength() const {
    return std::clamp(cached_field_or<float>(*this, ao_strength_field_, bison::key_t{"ao_strength"}, 0.5f), 0.0f, 1.0f);
  }
  /// @brief `"ao_radius"`: width of the darkening in cells, 0.05-0.5.
  float ao_radius() const {
    return std::clamp(cached_field_or<float>(*this, ao_radius_field_, bison::key_t{"ao_radius"}, 0.35f), 0.05f, 0.5f);
  }
  /// @brief The masks `prepare_tilemap_ao()` keeps while the map draws
  ///        ambient occlusion; null otherwise.
  std::shared_ptr<tilemap_ao_cache>& ao_cache() const { return ao_cache_; }

  /// @brief `"shadow_height"`: card height of every tile in world units,
  ///        before the object's scale; 0 = each tile image's own height.
  float shadow_height_override() const {
    return cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  }

 protected:
  /// Set by `tile_sprite_component`'s constructor.
  bool tile_sprite_ = false;

 private:
  struct chunk_slot {
    size_t index = 0;          ///< Position in the page's chunk array.
    uint64_t revision = 0;
  };
  /// (cx, cy, face, level).
  using chunk_key = std::array<int32_t, 4>;
  /// @brief The chunk index of one page. It owns the array it indexed, so a
  ///        replaced array is never mistaken for it.
  struct page_state {
    bison::dynamic_ptr array;
    std::map<chunk_key, chunk_slot> index;
    size_t structure = 0; ///< Chunks of a face other than the level-0 floor.
    /// `faces()`, rebuilt when `faces_valid` is cleared (a chunk added or
    /// dropped).
    std::vector<face_ref> faces;
    std::vector<int32_t> block_levels; ///< `block_levels()`, kept with `faces`.
    std::vector<face_ref> buildings; ///< Faces and levels with buildings, kept with `faces`.
    bool faces_valid = false;
    uint64_t buildings_revision = 0; ///< Changes with any building of the page.
    std::shared_ptr<const building_index> building_cells; ///< `buildings()`, for `building_stamp`.
    std::tuple<const void*, int32_t, uint64_t> building_stamp; ///< Tileset, its revision, `buildings_revision`.
  };

  const std::string& resolve(const page_ref& page) const {
    return page ? *page : active_page();
  }
  /// @brief The pages of the set `"page"` names, by slot, found again when
  ///        that name or the list of pages changes.
  struct page_directions {
    std::string base;
    bison::dynamic_ptr pages; ///< The list they were found in (kept alive).
    bool valid = false;
    bool set = false;
    int directions = 0; ///< `directions_shown()` of the set.
    std::array<std::string, kDirectionSlots> by_slot;
  };
  const page_directions& directions() const;
  page_state* ensure_index(const std::string& page) const;
  /// @brief That page's state with `faces` and `block_levels` up to date.
  const page_state* surfaces(const std::string& page) const;
  void check_face(face_ref at) const;
  /// @brief Moves `kTileMirrored` walls of @p page to their own face.
  void migrate_mirrored(const std::string& page);
  void rebuild_index(const std::string& page, page_state& state, bison::dynamic_ptr array) const;
  bison::dynamic* page_record(const std::string& name) const;
  bison::dynamic* pages_array() const;
  bison::dynamic_ptr page_chunks(const std::string& page) const;
  void store_chunks(const std::string& page, const bison::dynamic_ptr& chunks) const;
  static std::vector<int32_t>* chunk_values(const page_state& state, size_t index);
  /// @brief Re-indexes only chunks @p chunks of the owner in its layer.
  void mark_owner_chunks_dirty(const std::vector<tile_coord>& chunks) const;

  mutable std::map<std::string, page_state> states_;
  mutable uint64_t next_chunk_revision_ = 0;
  mutable uint64_t revision_ = 0;
  mutable bool warned_page_ = false;
  mutable page_directions directions_;
  mutable std::string last_active_; ///< Of a direction set; for `revision()`.
  mutable bool warned_flip_ = false;
  mutable bool warned_walls_ = false;
  std::optional<double> playback_time_;
  mutable double drawn_time_ = 0.0;
  uint32_t restart_count_ = 0;
  bool playback_finished_ = false;
  std::shared_ptr<tileset_asset> tileset_;
  std::string tileset_source_; ///< the "tileset" path when tileset_ was resolved
  std::shared_ptr<atlas_asset> atlas_;
  std::string atlas_path_;
  uint64_t geometry_stamp_ = 0;
  std::array<float, 4> overhang_{0, 0, 0, 0};
  mutable bison::field_cache chunks_field_;
  mutable bison::field_cache tileset_field_;
  mutable bison::field_cache cell_size_field_;
  mutable bison::field_cache cell_divisions_field_;
  mutable bool warned_grid_transform_ = false;
  mutable bool warned_grid_cell_ = false;
  mutable bison::field_cache color_field_;
  mutable bison::field_cache emissive_field_;
  mutable bison::field_cache collision_field_;
  mutable bison::field_cache seed_field_;
  mutable bison::field_cache cast_shadows_field_;
  mutable bison::field_cache receive_shadows_field_;
  mutable bison::field_cache shadow_height_field_;
  mutable bison::field_cache occlusion_field_;
  mutable bison::field_cache light_mask_field_;
  mutable occluder_cache occluder_cache_;
  mutable bison::field_cache ambient_occlusion_field_;
  mutable bison::field_cache ao_strength_field_;
  mutable bison::field_cache ao_radius_field_;
  mutable std::shared_ptr<tilemap_ao_cache> ao_cache_;
  mutable bison::field_cache pages_field_;
  mutable bison::field_cache page_field_;
  mutable bison::field_cache flip_x_field_;
  mutable bison::field_cache flip_y_field_;
  mutable bison::field_cache flip_pivot_field_;
  mutable bison::field_cache loop_field_;
  mutable bison::field_cache texture_filter_field_;
  mutable bison::field_cache playing_field_;
  mutable bison::field_cache time_offset_field_;
  mutable bison::field_cache sort_per_tile_field_;
  mutable bison::field_cache wall_thickness_field_;
  mutable bison::field_cache block_colors_field_;
};

/// @brief Inverse of an affine `transform2d` (identity if singular).
transform2d inverse_transform(const transform2d& t);

/// @brief Packs cells as the flat `[x0, y0, x1, y1, ...]` method format.
std::vector<int32_t> pack_cells(const std::vector<tile_coord>& cells);

/// @brief Unpacks the flat method format (an odd trailing value is
///        ignored).
std::vector<tile_coord> unpack_cells(const std::vector<int32_t>& flat);

/**
 * @brief The height, in world units, @p obj is drawn and simulated at: a
 *        tilemap on the scene grid's snapped height (`grid_elevation()`
 *        levels, spec/56_scene_grid/DESIGN.md 3.4), else `height_of(obj)`.
 */
float placed_height(const object& obj);

/**
 * @brief Register `tilemap_component` as `"TilemapComponent"` (parent
 *        `"Component"`) in the `"genie"` bison namespace. Safe to call more
 *        than once.
 */
void register_tilemap_component();

} // namespace bdg::genie
