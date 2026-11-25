// MIT License © 2026 Binary Dice Games
/**
 * @file input_controls.hpp
 * @brief Canonical device/control name tables shared by input_config.cpp
 *        (parse-time validation) and input_manager.cpp (runtime SDL
 *        mapping) -- kept SDL-free so config validation never depends on
 *        SDL headers, while guaranteeing every control name config
 *        validation accepts is one input_manager's backend actually knows
 *        how to resolve.
 */
#pragma once

#include <string>

namespace bdg::genie::input_controls {

/// @brief Maximum number of simultaneous touch points tracked as raw
///        bindable controls (`touch0`.."touch3") and fed to the gesture
///        recognizer -- see spec/12_input/DESIGN.md's "Multitouch,
///        accelerometer, and gestures" section.
inline constexpr int kMaxTouchSlots = 4;

/// @brief Whether @p device is one of the recognized device families
///        (`"keyboard"`, `"mouse"`, `"gamepad"`, `"touch"`,
///        `"accelerometer"`, `"gesture"`).
bool is_valid_device(const std::string& device);

/// @brief Whether @p control is a recognized control name for @p device.
///        @p device is assumed already validated via `is_valid_device()`;
///        returns `false` for an unrecognized @p device too.
bool is_valid_control(const std::string& device, const std::string& control);

/// @brief Whether @p axis_role is one of the recognized binding axis
///        roles (`"none"`, `"positive"`/`"negative"`,
///        `"positive_x"`/`"negative_x"`/`"positive_y"`/`"negative_y"`,
///        `"x"`/`"y"`).
bool is_valid_axis_role(const std::string& axis_role);

/// @brief Whether @p kind is one of the recognized action kinds
///        (`"button"`, `"axis1d"`, `"axis2d"`, `"gesture"`).
bool is_valid_action_kind(const std::string& kind);

/// @brief Whether @p gesture_type is one of the recognized gesture control
///        names for the `"gesture"` device (`"tap"`, `"long_press"`,
///        `"pan"`, `"swipe"`, `"pinch"`, `"rotate"`) -- a convenience
///        wrapper over `is_valid_control("gesture", gesture_type)`, named
///        separately since a `"gesture"`-kind action's single binding reads
///        more clearly as "gesture type" than "control".
bool is_valid_gesture_type(const std::string& gesture_type);

} // namespace bdg::genie::input_controls
