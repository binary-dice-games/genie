// MIT License © 2026 Binary Dice Games
/// @file input_controls.cpp
/// @brief Implements the canonical device/control/axis_role/kind name
///        tables (SDL-free -- see input_controls.hpp).
#include "src/input/input_controls.hpp"

#include <string>
#include <unordered_set>

namespace bdg::genie::input_controls {

namespace {

const std::unordered_set<std::string>& keyboard_controls() {
  static const std::unordered_set<std::string> names = {
      "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p", "q", "r", "s", "t", "u", "v",
      "w", "x", "y", "z", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "space", "enter", "escape", "tab",
      "backspace", "up", "down", "left", "right", "left_shift", "right_shift", "left_ctrl", "right_ctrl",
      "left_alt", "right_alt", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10",
      "f11", "f12"};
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

// touchN_down/x/y for N in [0, kMaxTouchSlots) -- built once, not a literal
// table, so kMaxTouchSlots stays the single source of truth for the slot
// count (see input_manager.cpp's identical slot-assignment scheme).
const std::unordered_set<std::string>& touch_controls() {
  static const std::unordered_set<std::string> names = [] {
    std::unordered_set<std::string> s;
    for (int i = 0; i < kMaxTouchSlots; ++i) {
      std::string n = std::to_string(i);
      s.insert("touch" + n + "_down");
      s.insert("touch" + n + "_x");
      s.insert("touch" + n + "_y");
    }
    return s;
  }();
  return names;
}

const std::unordered_set<std::string>& accelerometer_controls() {
  static const std::unordered_set<std::string> names = {"accel_x", "accel_y", "accel_z"};
  return names;
}

// Recognized gesture types -- the only valid "control" values for the
// "gesture" device, one per `input_action` of kind "gesture"
// (spec/12_input/DESIGN.md's "`input_gesture_recognizer.hpp/.cpp`" section).
// Not a raw device sample table like the others above -- these name recognizer
// outputs, not device inputs.
const std::unordered_set<std::string>& gesture_controls() {
  static const std::unordered_set<std::string> names = {"tap", "long_press", "pan", "swipe", "pinch", "rotate"};
  return names;
}

} // namespace

bool is_valid_device(const std::string& device) {
  return device == "keyboard" || device == "mouse" || device == "gamepad" || device == "touch" ||
         device == "accelerometer" || device == "gesture";
}

bool is_valid_control(const std::string& device, const std::string& control) {
  if (device == "keyboard")
    return keyboard_controls().count(control) > 0;
  if (device == "mouse")
    return mouse_controls().count(control) > 0;
  if (device == "gamepad")
    return gamepad_controls().count(control) > 0;
  if (device == "touch")
    return touch_controls().count(control) > 0;
  if (device == "accelerometer")
    return accelerometer_controls().count(control) > 0;
  if (device == "gesture")
    return gesture_controls().count(control) > 0;
  return false;
}

bool is_valid_axis_role(const std::string& axis_role) {
  static const std::unordered_set<std::string> roles = {"none", "positive", "negative", "positive_x", "negative_x",
      "positive_y", "negative_y", "x", "y"};
  return roles.count(axis_role) > 0;
}

bool is_valid_action_kind(const std::string& kind) {
  return kind == "button" || kind == "axis1d" || kind == "axis2d" || kind == "gesture";
}

bool is_valid_gesture_type(const std::string& gesture_type) {
  return gesture_controls().count(gesture_type) > 0;
}

} // namespace bdg::genie::input_controls
