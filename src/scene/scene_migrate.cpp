// MIT License © 2026 Binary Dice Games
/// @file scene_migrate.cpp
/// @brief Implementation of the spec/56_scene_grid scene document migration.
#include "src/scene/scene_migrate.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace bdg::genie {

using nlohmann::json;

namespace {

/// @brief The `"fields"` of @p obj's `PoseComponent` in a scene document,
///        or null.
json* pose_fields(json& obj) {
  auto comps = obj.find("components");
  if (comps == obj.end() || !comps->is_array())
    return nullptr;
  for (json& c : *comps)
    if (c.is_object() && c.value("class", std::string{}) == "PoseComponent") {
      auto f = c.find("fields");
      return f != c.end() && f->is_object() ? &*f : nullptr;
    }
  return nullptr;
}

float pose_depth(json& obj) {
  const json* f = pose_fields(obj);
  if (!f)
    return 0.0f;
  auto d = f->find("depth");
  return d != f->end() && d->is_number() ? d->get<float>() : 0.0f;
}

/**
 * @brief Turns the `"depth"` order of one list of siblings into
 *        `"sort_order"`: a larger depth was drawn first, so it gets a
 *        smaller sort order. Equal depths share a value; the most common
 *        depth maps to 0, so a list that never set depth is unchanged.
 *        Recurses into each sibling's `"children"`.
 */
void rank_depths(json& list) {
  if (!list.is_array())
    return;
  std::map<float, int> count; // ascending depth
  for (json& obj : list)
    if (obj.is_object())
      ++count[pose_depth(obj)];
  if (count.size() > 1) {
    // Most common depth, ties to the one nearest 0: sort order 0.
    float base = count.begin()->first;
    for (const auto& [d, n] : count)
      if (n > count[base] || (n == count[base] && std::abs(d) < std::abs(base)))
        base = d;
    std::vector<float> descending;
    for (auto it = count.rbegin(); it != count.rend(); ++it)
      descending.push_back(it->first);
    auto rank = [&](float d) {
      return static_cast<int32_t>(std::find(descending.begin(), descending.end(), d) - descending.begin());
    };
    const int32_t base_rank = rank(base);
    for (json& obj : list) {
      json* f = obj.is_object() ? pose_fields(obj) : nullptr;
      if (!f)
        continue; // no pose: depth 0, and no sort order to give
      const int32_t order = rank(pose_depth(obj)) - base_rank;
      if (order != 0 || f->contains("sort_order"))
        (*f)["sort_order"] = order;
    }
  }
  for (json& obj : list)
    if (obj.is_object())
      if (auto kids = obj.find("children"); kids != obj.end())
        rank_depths(*kids);
}

/**
 * @brief Converts the components of every object of @p list and its
 *        descendants: a planar `TilemapComponent` with
 *        `"ground_orientation": "Upright"` becomes a `TileSpriteComponent`
 *        keeping its per-tile look (`"sort_per_tile"` as it was, default
 *        on); every `"ground_orientation"` of a tilemap is erased
 *        (spec/56_scene_grid/DESIGN.md 3.5).
 */
void convert_upright_maps(json& list) {
  if (!list.is_array())
    return;
  for (json& obj : list) {
    if (!obj.is_object())
      continue;
    if (auto comps = obj.find("components"); comps != obj.end() && comps->is_array()) {
      for (json& c : *comps) {
        if (!c.is_object() || c.value("class", std::string{}) != "TilemapComponent")
          continue;
        auto f = c.find("fields");
        if (f == c.end() || !f->is_object())
          continue;
        auto orient = f->find("ground_orientation");
        if (orient == f->end())
          continue;
        const bool upright = orient->is_string() && orient->get<std::string>() == "Upright";
        f->erase(orient);
        if (!upright || f->value("volume", false))
          continue; // a volume map's walls are faces already
        c["class"] = "TileSpriteComponent";
        if (!f->contains("sort_per_tile"))
          (*f)["sort_per_tile"] = true; // the old default: each tile stands on its row
      }
    }
    if (auto kids = obj.find("children"); kids != obj.end())
      convert_upright_maps(*kids);
  }
}

/// @brief Erases `"depth"` from every pose of @p list and its descendants.
void drop_depths(json& list) {
  if (!list.is_array())
    return;
  for (json& obj : list) {
    if (!obj.is_object())
      continue;
    if (json* f = pose_fields(obj))
      f->erase("depth");
    if (auto kids = obj.find("children"); kids != obj.end())
      drop_depths(*kids);
  }
}

} // namespace

bool migrate_scene_document(json& doc) {
  if (!doc.is_object())
    return false;
  auto fields = doc.find("fields");
  if (fields == doc.end() || !fields->is_object())
    return false;
  // Every scene is the 3D grid (DESIGN 3.6): a planar scene's content lies
  // at z = 0, except a side-scroller's, which the loader converts.
  const auto key_field = [&](const char* name, const char* fallback) {
    auto it = fields->find(name);
    return it != fields->end() && it->is_string() ? codec_parse_key(it->get<std::string>()) : bdg::bison::key_t{fallback};
  };
  const bool side_scroller =
      key_field("space", "Planar") != bdg::bison::key_t{"Volume"} && key_field("nav_mode", "Topdown") == bdg::bison::key_t{"Sideview"};
  fields->erase("space");
  fields->erase("nav_mode");
  // "level_height" was the volume cell edge; it is the scene grid's cell now.
  if (auto old = fields->find("level_height"); old != fields->end()) {
    if (!fields->contains("cell_size"))
      (*fields)["cell_size"] = *old;
    fields->erase(old);
  }
  // The Depth sort mode is gone (DESIGN 3.7): a Depth layer (the old
  // default, so also a layer with no "sort_mode") becomes Index, its
  // objects ordered among their siblings by their old depth.
  auto layers = doc.find("layers");
  if (layers == doc.end() || !layers->is_array())
    return side_scroller;
  for (json& lyr : *layers) {
    if (!lyr.is_object())
      continue;
    json& lf = lyr["fields"];
    if (!lf.is_object())
      lf = json::object();
    auto objects = lyr.find("objects");
    const bool has_objects = objects != lyr.end() && objects->is_array();
    if (lf.value("sort_mode", std::string{"Depth"}) == "Depth") {
      lf["sort_mode"] = "Index";
      if (has_objects)
        rank_depths(*objects);
    }
    if (has_objects) {
      drop_depths(*objects);
      convert_upright_maps(*objects);
    }
  }
  return side_scroller;
}

void migrate_prefab_document(json& doc) {
  if (!doc.is_object())
    return;
  auto root = doc.find("root");
  if (root == doc.end() || !root->is_object())
    return;
  json list = json::array({std::move(*root)});
  drop_depths(list);
  convert_upright_maps(list);
  *root = std::move(list[0]);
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
  // "depth" is gone (DESIGN 3.7); a prefab or save slot may still hold it.
  if (pose.findField(bdg::bison::key_t{"depth"})) {
    pose.erase(bdg::bison::key_t{"depth"});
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
