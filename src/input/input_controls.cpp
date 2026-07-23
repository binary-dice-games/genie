// MIT License © 2026 Binary Dice Games
/// @file input_controls.cpp
/// @brief Implements the canonical device/control/axis_role/kind name
///        tables (SDL-free -- see input_controls.hpp).
#include "src/input/input_controls.hpp"

#include <unordered_set>

namespace bdg::genie::input_controls {

namespace {

const std::unordered_set<std::string>& keyboard_controls() {
  static const std::unordered_set<std::string> names = {
      "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p", "q", "r", "s", "t", "u", "v",
      "w", "x", "y", "z", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "space", "enter", "escape", "tab",
      "backspace", "up", "down", "left", "right", "left_shift", "right_shift", "left_ctrl", "right_ctrl",
      "left_alt", "right_alt"};
  return names;
}

const std::unordered_set<std::string>& mouse_controls() {
  static const std::unordered_set<std::string> names = {
      "mouse_left", "mouse_right", "mouse_middle", "mouse_x", "mouse_y"};
  return names;
}

const std::unordered_set<std::string>& gamepad_controls() {
  static const std::unordered_set<std::string> names = {"left_stick_x", "left_stick_y", "right_stick_x",
      "right_stick_y", "left_trigger", "right_trigger", "button_south", "button_east", "button_west",
      "button_north", "button_start", "button_back", "dpad_up", "dpad_down", "dpad_left", "dpad_right",
      "left_shoulder", "right_shoulder", "left_stick_button", "right_stick_button"};
  return names;
}

} // namespace

bool is_valid_device(const std::string& device) {
  return device == "keyboard" || device == "mouse" || device == "gamepad";
}

bool is_valid_control(const std::string& device, const std::string& control) {
  if (device == "keyboard")
    return keyboard_controls().count(control) > 0;
  if (device == "mouse")
    return mouse_controls().count(control) > 0;
  if (device == "gamepad")
    return gamepad_controls().count(control) > 0;
  return false;
}

bool is_valid_axis_role(const std::string& axis_role) {
  static const std::unordered_set<std::string> roles = {"none", "positive", "negative", "positive_x", "negative_x",
      "positive_y", "negative_y", "x", "y"};
  return roles.count(axis_role) > 0;
}

bool is_valid_action_kind(const std::string& kind) {
  return kind == "button" || kind == "axis1d" || kind == "axis2d";
}

} // namespace bdg::genie::input_controls
