// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_json.hpp
 * @brief JSON readers behind `parse_tileset()`, shared with
 *        `tileset_asset`'s bison methods, which read their parameters the
 *        same way (via `params_json()`).
 */
#pragma once

#include "src/baked/tileset_definition.hpp"

#include "src/bison/bison_object.hpp"
#include <nlohmann/json.hpp>

#include <initializer_list>
#include <optional>
#include <string>

namespace bdg::genie::tileset_json {

using json = nlohmann::json;

/// @brief Checks the `"orientation"` of a tileset's `"grid"` object: every
///        grid is orthogonal, so only `"Orthogonal"` (or none) is accepted.
/// @return `false` with @p error set otherwise.
bool check_orientation(const json& grid, std::string& error);

const char* property_type_name(tile_property_type t);
/// @brief "Terrain", "Stamp" or "Building".
const char* group_kind_name(tile_group_kind kind);
std::optional<tile_property_type> parse_property_type(const std::string& s);

/// @brief Whether @p v holds the alternative @p t stores.
bool value_matches(tile_property_type t, const tile_property_value& v);

/// @brief Converts @p v to type @p t where that is lossless enough (int to
///        float, float to int when integral); `std::nullopt` otherwise.
std::optional<tile_property_value> coerce(tile_property_type t, const tile_property_value& v);

/// @brief Member @p name of object @p j, null if absent or JSON null.
const json* member(const json& j, const char* name);
std::optional<float> read_float(const json* j);
std::optional<int32_t> read_int(const json* j);
std::optional<std::string> read_string(const json* j);
std::optional<std::vector<float>> read_floats(const json* j);
std::optional<std::vector<int32_t>> read_ints(const json* j);
std::optional<tile_property_value> read_value(const json& j);

/// @brief Reads the fields of @p d present into @p g / @p t / @p p.
/// @return `false` with @p error set on a malformed field.
bool read_group(const json& d, tile_group& g, std::string& error);
bool read_tile(const json& d, tile_def& t, std::string& error);
bool read_schema_entry(const json& d, tile_property_def& p, std::string& error);

/// @brief JSON for a bison field value (scalars, keys as their names when
///        registered, numeric vectors, and index-keyed arrays of those).
json field_json(const bison::field& f);

/// @brief The named members @p names of method parameters @p p as JSON
///        (bison keys are hashes, so only known names can be recovered).
json params_json(const bison::dynamic& p, std::initializer_list<const char*> names);

/// @brief Member names of a group / tile record, for `params_json()`.
extern const std::initializer_list<const char*> kGroupKeys;
extern const std::initializer_list<const char*> kTileKeys;

/// @brief Adds missing built-ins (front) and coerces every property value
///        to its schema type.
bool normalize(tileset_definition& def, std::string& error);

} // namespace bdg::genie::tileset_json
