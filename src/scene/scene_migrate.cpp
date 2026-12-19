// MIT License © 2026 Binary Dice Games
/// @file scene_migrate.cpp
/// @brief Implementation of the spec/56_scene_grid scene document migration.
#include "src/scene/scene_migrate.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"

#include <vector>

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

bool migrate_legacy_pose(pose_component& pose, float cell_size) {
  using bdg::bison::field;
  bool changed = false;
  float elevation = 0.0f;
  if (const field* e = pose.findField(bdg::bison::key_t{"elevation"})) {
    if (e->is<float>())
      elevation = e->as<float>();
    else if (e->is<int32_t>())
      elevation = static_cast<float>(e->as<int32_t>());
    pose.erase(bdg::bison::key_t{"elevation"});
    changed = true;
  }
  field* f = pose.findField(bdg::bison::key_t{"position"});
  if (f && f->is<std::vector<float>>()) {
    auto& v = f->as<std::vector<float>>();
    if (v.size() < 3) {
      v.resize(3, 0.0f);
      changed = true;
    }
    v[2] += elevation * cell_size;
  } else if (elevation != 0.0f) {
    const vec3 at = pose.position();
    pose[bdg::bison::key_t{"position"}] = std::vector<float>{at.x, at.y, at.z + elevation * cell_size};
  }
  return changed;
}

void migrate_legacy_poses(object& root, float cell_size) {
  if (auto* pose = dynamic_cast<pose_component*>(root.find_component(bdg::bison::key_t{"PoseComponent"})))
    migrate_legacy_pose(*pose, cell_size);
  auto* children = root.findField<bdg::bison::dynamic_ptr>(bdg::bison::key_t{"children"});
  if (children && *children)
    (*children)->forEachChild<object>(
        [&](bdg::bison::key_t, object& child) { migrate_legacy_poses(child, cell_size); });
}

} // namespace bdg::genie
