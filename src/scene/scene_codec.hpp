// MIT License © 2026 Binary Dice Games
/**
 * @file scene_codec.hpp
 * @brief Scene tree <-> scene source JSON
 *        (spec/40_binary_baked_assets/DESIGN.md "Baked scenes").
 *
 * @code
 * { "genie_scene": 1,
 *   "fields": { "name": "Level" },
 *   "layers": [
 *     { "class": "Layer", "key": "Default", "fields": { "order": 0 },
 *       "objects": [ { "class": "Object", "key": "Hero", "id": "#1a2b3c4d",
 *                      "fields": {}, "components": [] } ] } ] }
 * @endcode
 * Object nodes are prefab_codec.hpp's, with every stable `"id"`. `"fields"`
 * leaves out class defaults (field_codec.hpp's fields_to_json()).
 */
#pragma once

#include "src/scene/field_codec.hpp"
#include "src/scene/scene.hpp"

#include <string>

namespace bdg::genie {

/// @brief The scene document of @p sc.
json to_scene_json(const scene& sc);

/// @brief Deterministic scene source text (baked::document_text()).
std::string to_scene_text(const scene& sc);

/**
 * @brief Build a scene from a scene document. Parent back-pointers and the
 *        id index are not set up (scene::load() does that).
 * @throws std::runtime_error on an invalid document or a corrupt value.
 */
scene_ptr from_scene_json(const json& doc);

} // namespace bdg::genie
