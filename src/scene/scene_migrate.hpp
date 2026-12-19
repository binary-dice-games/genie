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
 *        source or baked) in place: `"level_height"` becomes `"cell_size"`.
 *        Idempotent; a current document is left unchanged.
 */
void migrate_scene_document(nlohmann::json& doc);

} // namespace bdg::genie
