// MIT License © 2026 Binary Dice Games
/**
 * @file baked_input_map.hpp
 * @brief The input-map schema: JSON or YAML source (`{"action_maps": [...]}`,
 *        spec/12_input/DESIGN.md) and binary baked `.inputmap`
 *        (spec/40_binary_baked_assets/DESIGN.md). The source parser
 *        validates every device, control, axis role and action kind against
 *        `src/input/input_controls.hpp`, so the engine never sees an invalid
 *        map.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.inputmap` format.
inline constexpr uint32_t kInputMapFormatVersion = 2;

struct input_binding_record {
  std::string device = "keyboard";
  std::string control;
  std::string axis_role = "none";
  float scale = 1.0f;
  std::string scheme; ///< Keyboard and mouse: the part of the keyboard it belongs to, e.g. `"left"`.
  bool operator==(const input_binding_record&) const = default;
};

struct input_action_record {
  std::string name;
  std::string kind = "button";
  float deadzone = 0.15f;
  std::vector<std::string> channels;
  std::vector<input_binding_record> bindings;
  bool operator==(const input_action_record&) const = default;
};

struct input_map_record {
  std::string name;
  std::vector<input_action_record> actions;
  bool operator==(const input_map_record&) const = default;
};

/**
 * @brief Parse and validate one action map from a parsed JSON/YAML object
 *        (`{"name", "actions": [{"name", "kind", "deadzone", "channels",
 *        "bindings": [{"device", "control", "axis_role", "scale", "scheme"}]}]}`).
 * @throws std::runtime_error naming the offending map, action, binding and
 *         field.
 */
input_map_record input_map_from_dynamic(const bison::dynamic& raw);

/// @brief Parse a `{"action_maps": [...]}` JSON document.
/// @throws std::runtime_error on invalid JSON or any invalid map.
std::vector<input_map_record> input_maps_from_json(const std::string& text);

/// @brief YAML counterpart of input_maps_from_json().
std::vector<input_map_record> input_maps_from_yaml(const std::string& text);

/// @brief @p maps as an indented `{"action_maps": [...]}` JSON document that
///        input_maps_from_json() reads back. Bindings omit a "none" axis role
///        and a scale of 1.
std::string input_maps_to_json(const std::vector<input_map_record>& maps);

/// @brief The baked `.inputmap` bytes of @p maps.
std::vector<uint8_t> encode_input_maps(const std::vector<input_map_record>& maps);

/// @brief Inverse of encode_input_maps().
/// @throws baked_error on a bad or stale file.
std::vector<input_map_record> decode_input_maps(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
