// MIT License © 2026 Binary Dice Games
/**
 * @file occluder_index.hpp
 * @brief Collects the occluder edges of a layer for a light
 *        (spec/50_light_occlusion/DESIGN.md section 3.6).
 *
 * Each layer keeps an `occluder_index`: the world edges of every occluder,
 * rebuilt only for those whose inputs changed. Lights, sight and the editor
 * overlay all read it. The inputs are compared, not reported, because a field
 * can be written without notice. The renderer skips rebuilding a light's row
 * when the hash of its edges is unchanged. See PLAN step 2.
 */
#pragma once

#include "src/core/revision.hpp"
#include "src/math/rect.hpp"
#include "src/math/transform2d.hpp"
#include "src/render/occlusion_map.hpp"
#include "src/scene/occluder_component.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class layer;
class tilemap_component;

/// @brief The floor something stands on or hangs over (`storey_under()`).
struct storey {
  int32_t level = 0;   ///< Scene level of that floor.
  float height = 0.0f; ///< World units above level 0.
};

/**
 * @brief The highest floor, block top or ramp of @p lyr's tilemaps at or below
 *        height @p z over the ground point @p at; level 0 is always ground.
 *
 * It decides which occluders count for a light or an eye: those standing on
 * the same level (spec/54_tilemap_levels/DESIGN.md section 3.6). A lamp hung
 * high over level 0 belongs to level 0. Tilesets must be resolved.
 */
storey storey_under(layer& lyr, vec2 at, float z);

/**
 * @brief Appends, in world space, the edges of every enabled occluder of
 *        @p lyr standing on @p level whose shape's bounds intersect @p bounds.
 *
 * Shapes are appended whole (the "light inside" test needs closed loops) and
 * get consecutive polygon ids from @p first_polygon_id.
 * @return The next unused polygon id.
 */
int gather_occluder_edges(layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id = 1,
    int32_t level = 0);

/**
 * @brief The world edges of one layer's occluders, kept between frames
 *        (spec/66 LGT-3). The `sync` calls bring it up to date; the queries
 *        read it.
 */
class occluder_index {
 public:
  /// @brief Rebuilds the edges of the `OccluderComponent`s of @p lyr (the
  ///        layer that owns this index) whose inputs changed.
  void sync_components(layer& lyr);

  /// @brief The same for the outlines of its tilemaps.
  void sync_maps(layer& lyr);

  /// @brief As `gather_occluder_edges()`, from the last synchronization.
  int gather(const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id, int32_t level) const;

  /// @brief The `OccluderComponent` part of `gather_slice_occluder_edges()`.
  int gather_slice_shapes(int32_t row, float level_height, vec2 offset, const rect& bounds,
      std::vector<occlusion::edge>& out, int first_polygon_id) const;

  /// @brief Changes with every synchronization that changed the edges, and
  ///        never the same for two layers.
  uint64_t revision() const { return revision_; }

  /// @brief Shapes whose edges have been built so far.
  uint64_t shapes_built() const { return shapes_built_; }

 private:
  struct shape {
    rect bounds;
    std::vector<occlusion::edge> edges; ///< Empty: no shape.
    int32_t level = 0;                  ///< Scene level it stands on.
  };
  struct component_entry {
    const occluder_component* component = nullptr; ///< Identity only.
    occluder_outline_inputs outline;
    transform2d world;
    uint32_t mask = 0;
    float height = 0.0f;
    shape edges;
  };
  struct map_entry {
    uint64_t instance = 0; ///< Of the map's own cache: unique per map.
    uint64_t tileset = 0;
    uint32_t mask = 0;
    transform2d world;
    int32_t base = 0; ///< Scene level of the map's level 0.
    std::vector<std::pair<std::array<int32_t, 3>, uint64_t>> chunks; ///< Level, chunk x and y, and revision.
    std::vector<shape> shapes;
  };
  void sync_map(tilemap_component& map, map_entry& entry);

  std::vector<component_entry> components_; ///< In component order.
  std::vector<map_entry> maps_;             ///< In component order.
  uint64_t shapes_built_ = 0;
  uint64_t revision_ = next_revision();
};

/// @brief The index of @p lyr, made on first use. Not synchronized.
occluder_index& occluders_of_layer(layer& lyr);

/**
 * @brief Several askers at one moment (the lights of a frame, the viewers of a
 *        tick): each layer's `OccluderComponent`s are compared once for all of
 *        them, so none may change while one of these is in use. Tilemaps are
 *        compared on every ask.
 */
class frame_occluders {
 public:
  /// @brief `occluder_index::revision()` of @p lyr, brought up to date:
  ///        while it stays, `gather()` with the same bounds gives the same.
  uint64_t revision(layer& lyr);

  /// @brief As `gather_occluder_edges()`, with the same result.
  int gather(layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id = 1,
      int32_t level = 0);

  /// @brief As `gather_slice_occluder_edges()`, with the same result.
  int gather_slice(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
      std::vector<occlusion::edge>& out, int first_polygon_id = 1);

 private:
  occluder_index& synced(layer& lyr);

  std::unordered_set<const layer*> synced_;
};

/**
 * @brief The side-view counterpart of `gather_occluder_edges()`: the edges,
 *        in the vertical plane (x, -height) moved by @p offset, of the
 *        occluding faces that volume tilemaps of @p lyr have in the depth row
 *        @p row (rows @p level_height deep). Other rows never occlude
 *        (spec/55_side_view/DESIGN.md section 3.6).
 * @return The next unused polygon id.
 */
int gather_slice_occluder_edges(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id = 1);

/**
 * @brief Cheap test whether anything of @p lyr can occlude: an enabled
 *        `OccluderComponent`, or a tilemap with occlusion on whose tileset
 *        (already resolved) has occluder tiles. When false, edge gathering
 *        and row building can be skipped
 *        (spec/52_visibility/DESIGN.md section 3.9).
 */
bool layer_has_occluders(layer& lyr);

/// @brief FNV-1a hash over the edge data, a cheap "did the occluders this
///        light sees change" key for the row cache.
uint64_t hash_edges(const std::vector<occlusion::edge>& edges);

} // namespace bdg::genie
