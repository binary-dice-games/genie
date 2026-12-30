// MIT License © 2026 Binary Dice Games
/// @file floor_agent_component.cpp
/// @brief Registers the FloorAgentComponent prototype and its floor rule.
#include "src/scene/floor_agent_component.hpp"

#include "src/scene/block_shape.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Height above @p level of the solid block's surface at @p cell_point.
std::optional<float> block_surface(const tilemap_component& map, vec2 cell_point, tile_coord c, int32_t level) {
  if (!tilemap_block_solid(map, map.cached_tileset(), c, level))
    return std::nullopt;
  return shape_of(map.block_at(c, level))
      .height_at({cell_point.x - static_cast<float>(c.x), cell_point.y - static_cast<float>(c.y)});
}

/// @brief Whether the floor tile of @p level is drawn on the shape below it, and
///        so is no floor of its own.
bool on_shape(const tilemap_component& map, tile_coord c, int32_t level) {
  const block_ref b = map.block_at(c, level - 1);
  return !b.thin() && b.shape != ramp_shape_id() && shape_of(b).takes_top_tile();
}

} // namespace

floor_contact floor_contact_at(const tilemap_component& map, vec2 cell_point, float elevation) {
  const int32_t level = static_cast<int32_t>(std::floor(elevation + 0.5f));
  const tile_coord c{static_cast<int32_t>(std::floor(cell_point.x)), static_cast<int32_t>(std::floor(cell_point.y))};
  floor_contact out;
  float best = kRampSnapLevels;
  const bool blocks = !map.block_levels().empty();
  if (blocks) {
    std::optional<floor_contact> stood;
    for (int32_t l : {level - 1, level}) {
      const auto h = block_surface(map, cell_point, c, l);
      const float at = static_cast<float>(l) + h.value_or(0.0f);
      if (!h || at > elevation + kBlockStepLevels + 1e-3f || at < elevation - kRampSnapLevels)
        continue;
      const block_shape& shape = shape_of(map.block_at(c, l));
      const bool leads_up = shape.walkable && shape.top > 0.99f && !(shape.covers & kCoversTop);
      if (!stood || at > stood->elevation)
        stood = floor_contact{leads_up ? floor_contact::kind::ramp : floor_contact::kind::floor, at, l};
    }
    if (stood)
      return *stood;
  }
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
    return l <= 0 ||
        (map.get_tile(c, std::nullopt, {tile_face::floor, l}) != 0 && !(blocks && on_shape(map, c, l)));
  };
  if (has_floor(level))
    return {floor_contact::kind::floor, static_cast<float>(std::max(level, 0)), std::max(level, 0)};
  if (blocks) {
    // What is below may be a block's top.
    const float at = surface_below(map, cell_point, elevation);
    return {floor_contact::kind::drop, std::max(at, 0.0f), static_cast<int32_t>(std::floor(std::max(at, 0.0f)))};
  }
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
  const bool blocks = !map.block_levels().empty();
  if (blocks)
    for (int32_t level = top; static_cast<float>(level) + 1.0f > best; --level)
      if (const auto h = block_surface(map, cell_point, c, level))
        if (const float at = static_cast<float>(level) + *h; at <= elevation + kSlack)
          best = std::max(best, std::min(at, elevation));
  for (int32_t level = top; level > 0 && static_cast<float>(level) > best; --level)
    if (map.get_tile(c, std::nullopt, {tile_face::floor, level}) != 0 && !(blocks && on_shape(map, c, level)))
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
