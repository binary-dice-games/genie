// MIT License © 2026 Binary Dice Games
/**
 * @file floor_agent_component.hpp
 * @brief genie::floor_agent_component -- moves its object between the levels
 *        of volume tilemaps over ramps and ledges, registered as
 *        "FloorAgentComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <cstdint>

namespace bdg::genie {

class tilemap_component;

/**
 * @brief Keeps its object's height (pose `z`) on the walkable surface under it
 * (spec/54_tilemap_levels/DESIGN.md section 3.2): up and down ramps, onto
 * the floor of its level, and, when there is none, falls under the scene's
 * `"gravity"` to the highest surface below over the following steps. A fall
 * sends `"falling"` from the object when it starts (scripts:
 * `on_falling()`) and `"landed"` (params `"value"`: the height fallen, in
 * world units) when it ends (scripts: `on_landed(height)`).
 *
 * Runs after each physics step of a scene whose physics plane is `Floor`
 * (`physics_manager`), whether the object moves by its rigidbody or by
 * script. Its slice (`scene::slice_of()`, spec/56_scene_grid/DESIGN.md 3.3)
 * picks the physics world its rigidbody and triggers are simulated in, so
 * reaching the top of a ramp moves them from one level's world to the
 * other's. A level change sends
 * `"level_changed"` (params `"value"`: the new level) from the object;
 * scripts receive it as `on_level_changed(level)`. No fields: it needs no
 * input, so players, AI and replicas use it alike.
 */
class floor_agent_component : public component {
 public:
  explicit floor_agent_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Keeps clones of this class (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<floor_agent_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/// @brief How much higher a block's surface may be for an agent to step onto it.
inline constexpr float kBlockStepLevels = 0.25f;

/// @brief What a floor agent stands on (`floor_contact_at()`).
struct floor_contact {
  enum class kind : uint8_t { drop, floor, ramp };
  kind on = kind::drop;
  float elevation = 0.0f; ///< In the map's levels.
  /// The ramp's own (lower) level, relative to the map, when `on` is `ramp`:
  /// the agent is on levels `level` and `level + 1` at once.
  int32_t level = 0;
};

/// @brief Ramp heights within this many levels of an agent's elevation
///        carry it: it walked onto the ramp's end.
inline constexpr float kRampSnapLevels = 0.25f;

/**
 * @brief The surface under an agent at @p cell_point (cell units of
 *        @p map, `x + 0.5` being the middle of column x) and @p elevation
 *        (levels, relative to the map), by the rule of
 *        spec/54_tilemap_levels/DESIGN.md section 3.2:
 *        0. a solid block of either level (spec/71_block_shapes DESIGN 6.1)
 *           whose surface there is at most `kBlockStepLevels` above
 *           @p elevation or `kRampSnapLevels` below: a `ramp` when it leads
 *           up to the next level, else a `floor`;
 *        1. a ramp of the agent's level, or of the level below, whose height
 *           there is within `kRampSnapLevels` of @p elevation (`ramp`);
 *        2. else the floor of the level it is nearest, `floor(elevation +
 *           0.5)`; level 0 is always ground (`floor`);
 *        3. else the highest floor below (`drop`).
 *        The nearest level is the agent's surface search only: the slice
 *        that places its body is `scene::slice_of()` (spec/56_scene_grid
 *        3.3), which changes once the agent stands on the upper floor.
 */
floor_contact floor_contact_at(const tilemap_component& map, vec2 cell_point, float elevation);

/**
 * @brief The highest walkable surface of @p map at or below @p elevation
 *        under @p cell_point (both as for `floor_contact_at()`), in levels
 *        relative to the map: what a falling agent lands on. Ramps of the
 *        agent's level and the one below count at their height there, floors
 *        at their level; level 0 and below is always ground, so the result
 *        is at least `min(elevation, 0)`.
 */
float surface_below(const tilemap_component& map, vec2 cell_point, float elevation);

/// @brief Registers `floor_agent_component` as `"FloorAgentComponent"`
///        (parent `"Component"`). Safe to call more than once.
void register_floor_agent_component();

} // namespace bdg::genie
