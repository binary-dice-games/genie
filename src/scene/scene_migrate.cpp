// MIT License © 2026 Binary Dice Games
/// @file scene_migrate.cpp
/// @brief Implementation of the spec/56_scene_grid scene document migration.
#include "src/scene/scene_migrate.hpp"

namespace bdg::genie {

using nlohmann::json;

void migrate_scene_document(json& doc) {
  if (!doc.is_object())
    return;
  auto fields = doc.find("fields");
  if (fields == doc.end() || !fields->is_object())
    return;
  // "level_height" was the volume cell edge; it is the scene grid's cell now.
  if (auto old = fields->find("level_height"); old != fields->end()) {
    if (!fields->contains("cell_size"))
      (*fields)["cell_size"] = *old;
    fields->erase(old);
  }
}

} // namespace bdg::genie
