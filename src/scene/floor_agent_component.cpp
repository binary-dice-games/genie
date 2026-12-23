// MIT License © 2026 Binary Dice Games
/// @file floor_agent_component.cpp
/// @brief Registers the FloorAgentComponent prototype and its floor rule.
#include "src/scene/floor_agent_component.hpp"

#include "src/scene/tilemap_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

floor_contact floor_contact_at(const tilemap_component& map, vec2 cell_point, float elevation) {
  const int32_t level = static_cast<int32_t>(std::floor(elevation + 0.5f));
  const tile_coord c{static_cast<int32_t>(std::floor(cell_point.x)), static_cast<int32_t>(std::floor(cell_point.y))};
  floor_contact out;
  float best = kRampSnapLevels;
  for (int32_t ramp_level : {level - 1, level}) {
    if (map.ramp_at(c, ramp_level) == tile_face::floor)
      continue;
    if (const auto h = map.floor_height_at(cell_point, ramp_level); h && std::abs(*h - elevation) <= best) {
      best = std::abs(*h - elevation);
      out = {floor_contact::kind::ramp, *h, ramp_level};
    }
  }
  if (out.on == floor_contact::kind::ramp)
    return out;
  const auto has_floor = [&](int32_t l) {
    return l <= 0 || map.get_tile(c, std::nullopt, {tile_face::floor, l}) != 0;
  };
  if (has_floor(level))
    return {floor_contact::kind::floor, static_cast<float>(std::max(level, 0)), std::max(level, 0)};
  int32_t below = level - 1;
  while (!has_floor(below))
    --below;
  return {floor_contact::kind::drop, static_cast<float>(std::max(below, 0)), std::max(below, 0)};
}

float surface_below(const tilemap_component& map, vec2 cell_point, float elevation) {
  // Standing exactly on a surface counts as at or below it.
  constexpr float kSlack = 1e-4f;
  const tile_coord c{static_cast<int32_t>(std::floor(cell_point.x)), static_cast<int32_t>(std::floor(cell_point.y))};
  const int32_t top = static_cast<int32_t>(std::floor(elevation + kSlack));
  float best = std::min(elevation, 0.0f);
  for (int32_t ramp_level : {top - 1, top}) {
    if (map.ramp_at(c, ramp_level) == tile_face::floor)
      continue;
    if (const auto h = map.floor_height_at(cell_point, ramp_level); h && *h <= elevation + kSlack)
      best = std::max(best, std::min(*h, elevation));
  }
  for (int32_t level = top; level > 0 && static_cast<float>(level) > best; --level)
    if (map.get_tile(c, std::nullopt, {tile_face::floor, level}) != 0)
      return std::max(best, static_cast<float>(level));
  return best;
}

void register_floor_agent_component() {
  auto proto = dynamic_ptr{"FloorAgentComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("floor_agent"));
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Floor Agent Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Physics"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Floor-plane scenes: keeps the object's height (z) on the floor under it, walking up and "
                        "down ramps and falling off ledges under the scene's gravity, so its rigidbody moves to "
                        "the physics world of its new level. Sends level_changed (scripts: "
                        "on_level_changed(level)), falling (on_falling()) and landed (on_landed(height))."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<floor_agent_component>("genie"_key, "FloorAgentComponent"_key));
}

} // namespace bdg::genie
