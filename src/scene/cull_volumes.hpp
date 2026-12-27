// MIT License © 2026 Binary Dice Games
/**
 * @file cull_volumes.hpp
 * @brief What the cull volumes of a scene hide: how they combine, and the
 *        point each drawn thing is tested by
 *        (spec/67_cull_volumes/DESIGN.md sections 3.2, 3.3 and 3.5).
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/cull_volume_component.hpp"
#include "src/scene/tilemap_component.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace bdg::genie {

class layer;
class object;
class scene;

/// @brief One volume with an effect.
struct cull_volume {
  cull_box box;
  bool include = false;        ///< Hides what is outside.
  float weight = 1.0f;         ///< Above 0, at most 1.
  const layer* only = nullptr; ///< The one layer it affects; null: all.
};

class map_cull;

/**
 * @brief The volumes in effect, and the opacity they leave a point.
 *
 * A point shows when it is in at least one include volume (or there is none)
 * and in no exclude volume. While weights are partial they are summed, so two
 * volumes that hand over to each other never show what both, or neither, hold.
 */
class cull_volume_set {
 public:
  cull_volume_set() = default;
  /// @param cell_size  The scene's `cell_size()`: walls and standing objects
  ///                   are tested half of it above their floor.
  explicit cull_volume_set(float cell_size) : cell_size_(cell_size) {}

  bool empty() const { return volumes_.empty(); }
  const std::vector<cull_volume>& volumes() const { return volumes_; }
  float cell_size() const { return cell_size_; }

  /// @brief Adds @p volume unless its weight is 0.
  void add(cull_volume volume);

  /// @brief The volumes that affect @p lyr; none for a screen-space layer.
  cull_volume_set for_layer(const layer& lyr) const;

  /// @brief The opacity (0-1) left at world point @p p; 0 is hidden.
  float alpha_at(const vec3& p) const;

  /// @brief The opacity left to an object's sprite, text, particles or tile
  ///        sprite (`cull_point()`). 1 for the object of a ground map, whose
  ///        faces are tested one by one (`for_map()`).
  float alpha_of(const object& obj) const;

  /// @brief The volumes as ranges of @p map's cells and levels. Keeps a
  ///        pointer to this set and to @p map: use it within one pass.
  map_cull for_map(const tilemap_component& map) const;

 private:
  float cell_size_ = 32.0f;
  std::vector<cull_volume> volumes_;
};

/// @brief A `cull_volume_set` for the faces of one map: a face is tested by
///        integer comparisons (its cell and level), a chunk often at once.
class map_cull {
 public:
  /// @brief The opacity left to the face @p at of @p cell. A floor or ramp is
  ///        tested at its cell's centre on its level's floor, a wall half a
  ///        level above it.
  float alpha(tile_coord cell, face_ref at) const;

  /// @brief The opacity of every face of kind and level @p at in chunk
  ///        @p chunk, or nothing when they may differ.
  std::optional<float> alpha_over(tile_coord chunk, face_ref at) const;

 private:
  friend class cull_volume_set;

  struct range {
    int32_t lo = 0, hi = 0; ///< Half-open.
    bool has(int32_t v) const { return v >= lo && v < hi; }
  };
  struct cells {
    range x, y, floors, walls;
    bool include;
    float weight;
  };

  std::vector<cells> volumes_;
  std::optional<float> whole_; ///< The map is one thing (`CullTargetComponent`).
  /// A map turned off the axes has no cell ranges: each face is tested by its
  /// point.
  const cull_volume_set* points_ = nullptr;
  tile_grid grid_;
  transform2d world_;
  float base_ = 0.0f;
  float unit_ = 32.0f;
};

/// @brief The volumes of @p sc with a weight above 0, whatever layer they are
///        on. @p settled takes each volume's final weight instead of the
///        faded one (the editor's preview).
cull_volume_set gather_cull_volumes(const scene& sc, bool settled = false);

/// @brief The point volumes test @p obj by: its world position, half of
///        @p cell_size above its floor unless its sprite or text lies flat (or
///        it is a ground map). That of the nearest ancestor (or itself) with a
///        `CullTargetComponent`; nothing when that one ignores volumes.
std::optional<vec3> cull_point(const object& obj, float cell_size);

} // namespace bdg::genie
