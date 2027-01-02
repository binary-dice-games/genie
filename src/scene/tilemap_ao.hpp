// MIT License © 2026 Binary Dice Games
/**
 * @file tilemap_ao.hpp
 * @brief Tilemap ambient occlusion (spec/60_tilemap_ambient_occlusion/
 *        DESIGN.md): which edges and corners of a tile face are creases, read
 *        from the grid, and the darkened bands drawn along them.
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/tilemap_component.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class tileset_asset;

/// @brief The occluded edges and outer corners of a face, in the face's own
///        frame: up is its image's top. An inner corner is two adjacent edges.
using ao_mask = uint8_t;
inline constexpr ao_mask kAoUp = 1 << 0;
inline constexpr ao_mask kAoRight = 1 << 1;
inline constexpr ao_mask kAoDown = 1 << 2;
inline constexpr ao_mask kAoLeft = 1 << 3;
inline constexpr ao_mask kAoUpRight = 1 << 4;
inline constexpr ao_mask kAoDownRight = 1 << 5;
inline constexpr ao_mask kAoDownLeft = 1 << 6;
inline constexpr ao_mask kAoUpLeft = 1 << 7;

/// @brief The mask of the face @p at of @p cell (DESIGN 3.1), computed from
///        the tiles around it; 0 for an empty face and a raised floor tile.
/// @param tileset  Loaded, or null for a map that only has blocks.
ao_mask tile_ao_mask(const tilemap_component& map, const tileset_asset& tileset, tile_coord cell, face_ref at = {});

/// @brief One quad of darkening on a face (DESIGN 3.4). Drawn as the triangles
///        0-1-2 and 0-2-3; a triangle doubles a corner.
struct ao_band {
  std::array<vec2, 4> at;         ///< In the face's unit square, (0, 0) the image's top left.
  std::array<float, 4> occlusion; ///< Fraction of the surface colour lost at each vertex.
};

/// @brief The bands of @p mask, which never overlap.
/// @param radius    Depth of a band as a fraction of the cell, (0, 0.5].
/// @param strength  Occlusion on an edge, 0-1.
/// @return How many entries of @p out are used.
size_t ao_bands(ao_mask mask, float radius, float strength, std::array<ao_band, 8>& out);

/// @brief Appends to @p out the darkening of the floor of @p cell on @p level
///        around the blocks there and in the cells beside it whose shape does
///        not fill its cell: it follows their outline (DESIGN 3.4). Nothing
///        for an empty face, a raised tile and a floor under a full block.
/// @param tileset  Loaded, or null for a map that only has blocks.
/// @param radius   As for `ao_bands()`. Occlusion is for strength 1.
void tile_ao_rings(
    const tilemap_component& map,
    const tileset_asset* tileset,
    tile_coord cell,
    int32_t level,
    float radius,
    std::vector<ao_band>& out);

/**
 * @brief The masks of the faces of one map that were drawn, by chunk
 *        (DESIGN section 4). A chunk is rebuilt when next asked for, if it or
 *        one of its eight neighbours changed.
 */
class tilemap_ao_cache {
 public:
  /// @brief Notes the state of @p map. Call before `mask()` in every frame,
  ///        and after any change; an unchanged map costs one comparison.
  void sync(const tilemap_component& map, const tileset_asset* tileset);

  /// @brief `tile_ao_mask()` of the map last given to `sync()`.
  ao_mask mask(tile_coord cell, face_ref at);

  /// @brief `tile_ao_rings()` of the map last given to `sync()`, for its radius.
  ///        Valid until the next call of a member.
  const std::vector<ao_band>& rings(tile_coord cell, int32_t level);

  /// @brief Bytes of the stored masks and rings.
  uint64_t memory_bytes() const;
  /// @brief Chunk surfaces computed since construction.
  uint64_t rebuilt_chunks() const { return rebuilt_; }

 private:
  struct chunk_entry {
    uint64_t stamp = 0;
    uint64_t generation = 0; ///< `generation_` the stamp was last checked in.
    std::array<ao_mask, kTileChunkCells> masks{};
    std::unordered_map<int32_t, std::vector<ao_band>> rings; ///< By index in the chunk, where there are any.
  };
  /// The up-to-date chunk of @p cell, and in @p index the cell's place in it.
  chunk_entry& entry_of(tile_coord cell, face_ref at, int32_t& index);
  uint64_t chunk_stamp(tile_coord chunk) const;

  const tilemap_component* map_ = nullptr;
  const tileset_asset* tileset_ = nullptr;
  uint64_t map_revision_ = 0;
  float radius_ = 0.0f;
  int32_t tileset_revision_ = 0;
  uint64_t generation_ = 0;
  uint64_t rebuilt_ = 0;
  std::map<std::array<int32_t, 4>, chunk_entry> chunks_; ///< By (cx, cy, face, level).
  chunk_entry* last_ = nullptr; ///< The entry of `last_key_`.
  std::array<int32_t, 4> last_key_{};
};

/**
 * @brief The synced cache of @p map when it draws ambient occlusion, else
 *        null after releasing the cache.
 * @param enabled  The `render.ambient_occlusion` setting.
 * @param tileset  Must be loaded.
 */
tilemap_ao_cache* prepare_tilemap_ao(const tilemap_component& map, const tileset_asset* tileset, bool enabled);

} // namespace bdg::genie
