// MIT License © 2026 Binary Dice Games
/**
 * @file scene_migrate.hpp
 * @brief Converts scene documents written before spec/56_scene_grid to the
 *        current form, before any engine class sees them
 *        (spec/56_scene_grid/DESIGN.md section 6).
 */
#pragma once

#include <nlohmann/json.hpp>

namespace bdg::genie {

/**
 * @brief Rewrites an old scene document (the JSON `from_scene_json()` reads,
 *        source or baked) in place: `"level_height"` becomes `"cell_size"`;
 *        a `Depth` layer (or one with no `"sort_mode"`, the old default)
 *        becomes `Index`, each list of siblings getting `"sort_order"` from
 *        the rank of its pose `"depth"` (larger depth, smaller order; the
 *        most common depth is 0); every pose `"depth"` is erased; a planar
 *        tilemap with `"ground_orientation": "Upright"` becomes a
 *        `TileSpriteComponent` (spec/56_scene_grid/DESIGN.md 3.5);
 *        `"space"` and `"nav_mode"` are erased: every scene is the 3D grid
 *        (3.6). Idempotent; a current document is left unchanged.
 * @return true when @p doc was a planar side-scroller (`"nav_mode":
 *         "Sideview"` without `"space": "Volume"`): the loader then turns
 *         the built scene with `convert_side_scroller()`.
 */
bool migrate_scene_document(nlohmann::json& doc);

/**
 * @brief Rewrites an old prefab document in place, as
 *        `migrate_scene_document()` does its objects: pose `"depth"` is
 *        erased and an `Upright` planar tilemap becomes a
 *        `TileSpriteComponent`. Idempotent.
 */
void migrate_prefab_document(nlohmann::json& doc);

class object;
class pose_component;

/**
 * @brief Converts a pose written before spec/56_scene_grid step 3: a
 *        two-component `"position"` gains `z`, and an `"elevation"` (levels)
 *        is added to `z` as `elevation * cell_size` and erased; a
 *        `"depth"` is erased. Idempotent.
 * @return Whether anything changed.
 */
bool migrate_legacy_pose(pose_component& pose, float cell_size);

/// @brief `migrate_legacy_pose()` on @p root and every descendant. Run when
///        an object subtree joins a layer of a scene, the first point where
///        the scene's cell size is known (scene files, prefabs, save slots
///        and network spawns all attach there).
void migrate_legacy_poses(object& root, float cell_size);

} // namespace bdg::genie
