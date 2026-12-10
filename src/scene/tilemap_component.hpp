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
#include "src/math/tile_grid.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class asset_manager;
class atlas_asset;
class object;

/// @brief Tiles per chunk (`kTileChunkSize` squared).
inline constexpr int32_t kTileChunkCells = kTileChunkSize * kTileChunkSize;

/**
 * @brief One tile layer of a tilemap (DESIGN 3.3).
 *
 * Tiles live in sparse 16 x 16 chunks in the `"chunks"` field: an
 * index-keyed array whose entries are `vector<int32_t>` of
 * `2 + 256` values, `[cx, cy, id(0,0), id(1,0), ...]` (row-major, 0 =
 * empty). Bison keys are hashes, so chunk coordinates are stored in the
 * value rather than as named keys. Empty chunks are dropped.
 *
 * All writes go through `set_tiles()`, which keeps the C++ chunk index and
 * per-chunk revisions in step and marks the owning object dirty in its
 * layer's quad tree. After a raw write to `"chunks"` (deserialization,
 * prefab revert) call `invalidate()`; the index is also rebuilt lazily when
 * the field's array object changes identity.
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

  /// @brief Tile id at @p c, or 0.
  int32_t get_tile(tile_coord c) const;

  /// @brief Writes @p ids at @p cells (same length; extra entries of the
  ///        longer one are ignored). Cells out of the `int16` range are
  ///        skipped.
  /// @return The previous id of each written cell (the undo payload).
  std::vector<int32_t> set_tiles(const std::vector<tile_coord>& cells, const std::vector<int32_t>& ids);

  /// @brief Visits every stored chunk: its chunk coordinate and its
  ///        `kTileChunkCells` ids (row-major).
  void for_each_chunk(const std::function<void(tile_coord chunk, const int32_t* ids)>& fn) const;

  /// @brief Coordinates of every stored chunk, sorted.
  std::vector<tile_coord> chunk_coords() const;

  /// @brief Increments whenever a tile of chunk @p chunk changes; 0 for a
  ///        chunk never written since load. Not serialized.
  uint64_t chunk_revision(tile_coord chunk) const;

  /// @brief Increments on every tile change (any chunk) and on
  ///        `invalidate()`. Not serialized.
  uint64_t revision() const {
    return revision_;
  }

  /// @brief Inclusive bounds `{x0, y0, x1, y1}` of non-empty cells, or
  ///        `std::nullopt` for an empty map.
  std::optional<std::array<int32_t, 4>> bounds() const;

  /// @brief Rebuilds the chunk index from `"chunks"` (repairing malformed
  ///        entries: wrong lengths padded/truncated, bad coordinates
  ///        dropped) and bumps `revision()`.
  void invalidate();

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

  /// @brief `"cell_size"`, or @p tileset's `tile_size` when it is zero.
  vec2 cell_size(const tileset_asset* tileset) const;

  /// @brief The grid in the owning object's local space: the tileset's
  ///        orientation (orthogonal without one), scaled to `cell_size()`.
  tile_grid grid(const tileset_asset* tileset) const;

  /// @brief The owning object's world transform (identity when detached).
  transform2d world_transform() const;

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

  /// @brief `"cast_shadows"`: every tile of an `Upright` map throws a shadow.
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"receive_shadows"`: shadows falling on the tiles darken them.
  bool receives_shadows() const {
    return cached_field_or<bool>(*this, receive_shadows_field_, bison::key_t{"receive_shadows"}, true);
  }
  /// @brief Whether `"shadow_surface"` is `"Flat"` (the default: tiles are
  ///        floor, never cast). `"Upright"` makes every tile a standing card.
  bool shadow_surface_flat() const {
    return cached_field_or<bison::key_t>(
               *this, shadow_surface_field_, bison::key_t{"shadow_surface"}, bison::key_t{"Flat"})
        == bison::key_t{"Flat"};
  }
  /// @brief `"shadow_height"`: card height of every tile in world units,
  ///        before the object's scale; 0 = each tile image's own height.
  float shadow_height_override() const {
    return cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  }

 private:
  struct chunk_slot {
    size_t index = 0;          ///< Position in the `"chunks"` array.
    uint64_t revision = 0;
  };
  using chunk_key = std::pair<int32_t, int32_t>;

  void ensure_index() const;
  void rebuild_index() const;
  std::vector<int32_t>* chunk_values(size_t index) const;
  bison::dynamic* chunks_array() const;
  void mark_owner_dirty() const;

  mutable std::map<chunk_key, chunk_slot> index_;
  mutable const bison::dynamic* indexed_array_ = nullptr;
  mutable uint64_t revision_ = 0;
  std::shared_ptr<tileset_asset> tileset_;
  std::shared_ptr<atlas_asset> atlas_;
  std::string atlas_path_;
  uint64_t geometry_stamp_ = 0;
  std::array<float, 4> overhang_{0, 0, 0, 0};
  mutable bison::field* chunks_field_ = nullptr;
  mutable bison::field* tileset_field_ = nullptr;
  mutable bison::field* cell_size_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
  mutable bison::field* emissive_field_ = nullptr;
  mutable bison::field* collision_field_ = nullptr;
  mutable bison::field* seed_field_ = nullptr;
  mutable bison::field* cast_shadows_field_ = nullptr;
  mutable bison::field* receive_shadows_field_ = nullptr;
  mutable bison::field* shadow_surface_field_ = nullptr;
  mutable bison::field* shadow_height_field_ = nullptr;
};

/// @brief Inverse of an affine `transform2d` (identity if singular).
transform2d inverse_transform(const transform2d& t);

/// @brief Packs cells as the flat `[x0, y0, x1, y1, ...]` method format.
std::vector<int32_t> pack_cells(const std::vector<tile_coord>& cells);

/// @brief Unpacks the flat method format (an odd trailing value is
///        ignored).
std::vector<tile_coord> unpack_cells(const std::vector<int32_t>& flat);

/**
 * @brief Register `tilemap_component` as `"TilemapComponent"` (parent
 *        `"Component"`) in the `"genie"` bison namespace. Safe to call more
 *        than once.
 */
void register_tilemap_component();

} // namespace bdg::genie
