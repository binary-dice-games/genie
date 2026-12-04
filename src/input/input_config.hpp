// MIT License © 2026 Binary Dice Games
/**
 * @file input_config.hpp
 * @brief Builds `input_action_map` instances from input-map records -- no
 *        file I/O, no SDL. Parsing and validation of the JSON/YAML source
 *        live in `src/baked/baked_input_map.hpp` (shared with the
 *        `input_map` toolchain); `input_manager::load_action_maps()` reads a
 *        baked `.inputmap` and builds its maps here
 *        (spec/40_binary_baked_assets).
 */
#pragma once

#include "src/baked/baked_input_map.hpp"
#include "src/input/input_action_map.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

/// @brief The engine object of one validated action-map record.
input_action_map_ptr build_action_map(const baked::input_map_record& record);

/**
 * @brief Parse one already-parsed bison `dynamic` (an `{"name": ...,
 * "actions": [...]}` object) into an `input_action_map`.
 * @throws std::runtime_error naming the offending map/action/binding and
 *         field (see `baked::input_map_from_dynamic()`).
 */
input_action_map_ptr parse_action_map(const bison::dynamic& raw);

/**
 * @brief Parse a JSON document shaped `{"action_maps": [ {...}, ... ]}`
 * into one `input_action_map` per element (tests and tools; the engine
 * loads baked `.inputmap` files).
 * @throws std::runtime_error if @p json_text is not valid JSON, has no
 *         `"action_maps"` array, or any element is invalid.
 */
std::vector<input_action_map_ptr> parse_action_maps_json(const std::string& json_text);

/// @brief YAML counterpart of `parse_action_maps_json()`, same root shape.
std::vector<input_action_map_ptr> parse_action_maps_yaml(const std::string& yaml_text);

/**
 * @brief Decode a baked `.inputmap` into its action maps.
 * @throws baked::baked_error on a stale or corrupt file.
 */
std::vector<input_action_map_ptr> load_baked_action_maps(const uint8_t* bytes, size_t size);

} // namespace bdg::genie
