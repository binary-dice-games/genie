// MIT License © 2026 Binary Dice Games
/**
 * @file ui_touch_controls.hpp
 * @brief On-screen buttons and analog sticks for touch screens, as widgets of
 *        the game UI (spec/44_game_ui/DESIGN.md section 6.15).
 */
#pragma once

#include "src/game_ui/ui_widgets.hpp"
#include "src/input/touch_overlay.hpp"

#include <algorithm>
#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief Shows its object, and so the touch controls below it, while they are
 *        of use: `"show"` is `Touch` (on a touch screen, unless a gamepad is
 *        in use and no player has the device `touch`) or `Always`. Hidden in both cases while a panel is open in
 *        front of it and after `genie.input.show_touch_controls(False)`.
 *        Only while the game runs; it then owns the object's `"visible"`.
 */
class ui_touch_controls_component : public component {
 public:
  explicit ui_touch_controls_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_touch_controls_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief `"show"` is `Always`.
  bool always() const;
};

/**
 * @brief Base of the controls a finger holds: `"action"`, the input action
 *        they stand for (`"<map>/<action>"`, or a name in any map), plus the
 *        interactable fields. The `Pressed` state shows while held,
 *        `Disabled` while no enabled action map has the action.
 *
 * Several fingers hold several controls at once, and each keeps its own
 * wherever it moves until it lifts. The mouse does not work them, nor does
 * the focus reach them.
 */
class ui_touch_control : public ui_interactable {
 public:
  explicit ui_touch_control(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  std::string action() const {
    return get_as<std::string>(bison::key_t{"action"}, std::string{});
  }

  /// Runtime, set by `ui_manager`: a finger holds it, its action can be used.
  bool held = false;
  bool usable = true;
};

/// @brief Presses its action while held: `"value"` is what an axis action
///        gets (e.g. -1 for left).
class ui_touch_button_component : public ui_touch_control {
 public:
  explicit ui_touch_button_component(bison::dynamic&& base) : ui_touch_control(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_touch_button_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float value() const {
    return get_as<float>(bison::key_t{"value"}, 1.0f);
  }
};

/**
 * @brief An analog stick. Its rect is where a finger takes it; `"base"` (a
 *        child; empty: the object itself) is the picture it rests in and
 *        `"knob"` (a child of the base) the part that follows the finger.
 *
 * `"travel"` is the knob's way to full tilt as a part of the base's radius,
 * `"dead_zone"` the tilt that counts as none, `"axes"` `Both`, `Horizontal`
 * or `Vertical`. With `"floating"` the base jumps to where the finger goes
 * down.
 */
class ui_touch_stick_component : public ui_touch_control {
 public:
  explicit ui_touch_stick_component(bison::dynamic&& base) : ui_touch_control(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_touch_stick_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float travel() const {
    return std::clamp(get_as<float>(bison::key_t{"travel"}, 0.7f), 0.05f, 4.0f);
  }
  float dead_zone() const {
    return std::clamp(get_as<float>(bison::key_t{"dead_zone"}, 0.15f), 0.0f, 1.0f);
  }
  bool floating() const {
    return get_as<bool>(bison::key_t{"floating"}, false);
  }
  touch_axes axes() const;
};

/// @brief Register `UiTouchControlsComponent`, `UiTouchButtonComponent` and
///        `UiTouchStickComponent` (parent `"Component"`).
void register_ui_touch_controls();

} // namespace bdg::genie
