// MIT License © 2026 Binary Dice Games
/**
 * @file input_config.hpp
 * @brief Pure parsing/validation of input-mapping config text (JSON or
 *        YAML) into `input_action_map` instances -- no file I/O, no SDL.
 *        `input_manager::load_action_maps()` is the thin I/O wrapper that
 *        reads a file and dispatches here by extension.
 */
#pragma once

#include "src/input/input_action_map.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Parse one already-parsed bison `dynamic` (an `{"name": ...,
 * "actions": [...]}` object, e.g. one element of a JSON/YAML
 * `"action_maps"` array) into an `input_action_map`.
 *
 * @param raw  The action map's fields, as produced by
 *             `bison::extensions::from_json()`/`from_yaml()` -- i.e. plain
 *             `std::string`/numeric/bool/array fields, not yet the
 *             `key_t`-typed fields `input_binding`/`input_action` register.
 * @throws std::runtime_error with a descriptive message (naming the
 *         offending map/action/binding and field) if @p raw's shape is
 *         invalid: a missing/wrong-typed required field, or an
 *         unrecognized `"kind"`/`"device"`/`"control"`/`"axis_role"` value
 *         (validated against `input_controls.hpp`'s canonical tables).
 */
input_action_map_ptr parse_action_map(const bison::dynamic& raw);

/**
 * @brief Parse a JSON document shaped `{"action_maps": [ {...}, ... ]}`
 * into one `input_action_map` per element.
 * @throws std::runtime_error if @p json_text is not valid JSON, has no
 *         `"action_maps"` array, or any element fails `parse_action_map()`.
 */
std::vector<input_action_map_ptr> parse_action_maps_json(const std::string& json_text);

/// @brief YAML counterpart of `parse_action_maps_json()`, same root shape.
std::vector<input_action_map_ptr> parse_action_maps_yaml(const std::string& yaml_text);

} // namespace bdg::genie
