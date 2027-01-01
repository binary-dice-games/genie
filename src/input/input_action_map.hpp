// MIT License © 2026 Binary Dice Games
/**
 * @file input_action_map.hpp
 * @brief genie::input_binding / input_action / input_action_map -- the
 *        input system's data model, registered as "InputBinding" /
 *        "InputAction" / "InputActionMap" in the "genie" bison namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief One device control feeding an `input_action`, registered as
 * `"InputBinding"` in the `"genie"` bison namespace.
 *
 * Fields (registered by `register_input_binding()`):
 *  - `"device"` (`key_t`, default `"keyboard"_key`) -- which device family
 *    `"control"` is resolved against: `"keyboard"_key`, `"mouse"_key`, or
 *    `"gamepad"_key`. The fixed control-name tables for each device live in
 *    `input_manager.cpp`, the only file that also knows about SDL.
 *  - `"control"` (`key_t`, default `key_t{0U}`) -- the specific control on
 *    that device, e.g. `"w"_key`, `"space"_key`, `"mouse_left"_key`,
 *    `"left_stick_x"_key`, `"button_south"_key`.
 *  - `"axis_role"` (`key_t`, default `"none"_key`) -- how this binding's
 *    sampled value combines into its owning action's resolved value:
 *    `"none"_key` (Button, or an Axis1D/Axis2D binding that passes an
 *    analog control straight through), `"positive"_key`/`"negative"_key`
 *    (an Axis1D composite half, e.g. D/A), `"positive_x"_key`/
 *    `"negative_x"_key`/`"positive_y"_key`/`"negative_y"_key` (an Axis2D
 *    4-way composite half, e.g. WASD), or `"x"_key`/`"y"_key` (a whole
 *    analog axis feeding one component of an Axis2D action, e.g. a gamepad
 *    stick). See `input_manager.cpp`'s resolution algorithm for exactly how
 *    each role combines.
 *  - `"scale"` (`float`, default `1.0f`) -- multiplier applied to this
 *    binding's sampled contribution before combining.
 *  - `"scheme"` (`std::string`, default empty) -- keyboard and mouse
 *    bindings: the part of the keyboard it belongs to, so that two players
 *    share one (`input_manager::add_player("keyboard/<scheme>")`).
 */
class input_binding : public bison::dynamic {
 public:
  explicit input_binding(bison::dynamic&& base) : dynamic(std::move(base)) {}
};
using input_binding_ptr = std::shared_ptr<input_binding>;

/**
 * @brief A named, semantic input action, registered as `"InputAction"` in
 * the `"genie"` bison namespace.
 *
 * Fields (registered by `register_input_action()`):
 *  - `"name"` (`std::string`) -- looked up by `input_manager`'s
 *    action-query methods and `input_action_map::find_action()`.
 *  - `"kind"` (`key_t`, default `"button"_key`) -- `"button"_key` (discrete
 *    pressed/released), `"axis1d"_key` (continuous scalar, e.g.
 *    walk/run forward-backward), or `"axis2d"_key` (continuous 2D vector,
 *    e.g. WASD movement).
 *  - `"bindings"` (`dynamic_ptr`) -- named collection of `input_binding`,
 *    populated via `add_binding()`. Any number of bindings may drive one
 *    action (a composite axis), and the same physical control may appear
 *    in bindings belonging to many different actions (in this map or
 *    another enabled map) -- nothing here constrains reuse.
 *  - `"channels"` (`dynamic_ptr`, index-keyed collection of plain `key_t`
 *    values, mirroring `scene`'s `"__layers_order__"` cache) -- the
 *    `event_manager` channel names this action's resolved-state changes
 *    are sent to. One action may list any number of channels; every
 *    listed channel receives every emitted event.
 *  - `"deadzone"` (`float`, default `0.15f`) -- for axis kinds: the
 *    resolved value (Axis1D) or resolved vector length (Axis2D) below
 *    which the action reports zero. Unused for `"button"_key`.
 */
class input_action : public bison::dynamic {
 public:
  explicit input_action(bison::dynamic&& base) : dynamic(std::move(base)) {}

  /// @brief Attach or replace a binding, keyed by @p key (insertion order
  ///        is not meaningful -- bindings combine order-independently, see
  ///        `input_manager.cpp`'s resolution algorithm).
  void add_binding(bison::key_t key, bison::dynamic_ptr binding);

  /// @brief Append @p channel to this action's channel list, if not
  ///        already present.
  void add_channel(bison::key_t channel);

  /// @brief This action's configured target channels, in insertion order.
  std::vector<bison::key_t> channels() const;

  /// @brief Visit every attached `input_binding`.
  void for_each_binding(const std::function<void(bison::key_t, input_binding&)>& fn) const;
};
using input_action_ptr = std::shared_ptr<input_action>;

/**
 * @brief A named group of `input_action`s that can be enabled/disabled as a
 * unit (e.g. "Player", "Vehicle", "Menu"), registered as
 * `"InputActionMap"` in the `"genie"` bison namespace.
 *
 * Fields (registered by `register_input_action_map()`):
 *  - `"name"` (`std::string`) -- looked up by
 *    `input_manager::enable_action_map()` and friends.
 *  - `"actions"` (`dynamic_ptr`) -- named collection of `input_action`,
 *    keyed by the action's own `"name"` (mirrors `object::"components"`
 *    being keyed by class name). Several maps may be enabled at the same
 *    time on one `input_manager` (spec/12_input/DESIGN.md) -- nothing here
 *    enforces exclusivity, or even action-name uniqueness *across* maps.
 */
class input_action_map : public bison::dynamic {
 public:
  explicit input_action_map(bison::dynamic&& base) : dynamic(std::move(base)) {}

  /// @brief Attach or replace an action, keyed by its own `"name"` field.
  void add_action(bison::dynamic_ptr action);

  /// @brief Look up a previously added action by name.
  /// @return The action, or `nullptr` if none is attached under @p name.
  input_action* find_action(bison::key_t name) const;

  /// @brief Visit every attached `input_action`.
  void for_each_action(const std::function<void(bison::key_t, input_action&)>& fn) const;
};
using input_action_map_ptr = std::shared_ptr<input_action_map>;

/**
 * @brief Register `input_binding`/`input_action`/`input_action_map` as
 *        `"InputBinding"`/`"InputAction"`/`"InputActionMap"` in the
 *        `"genie"` bison namespace, each with parent `key_t{0U}`.
 *
 * Safe to call more than once (see `register_asset()`). Call in this order
 * (`register_input_binding()` before `register_input_action()` before
 * `register_input_action_map()`) -- consistent with genie's existing
 * "register the referenced-from class first" convention, though nothing
 * here strictly requires it since none of these classes names a bison
 * parent.
 */
void register_input_binding();
void register_input_action();
void register_input_action_map();

} // namespace bdg::genie
