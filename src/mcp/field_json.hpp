// MIT License © 2026 Binary Dice Games
/**
 * @file field_json.hpp
 * @brief Reflection-driven bridge between bison fields and JSON, shared by
 *        every MCP tool (spec/22_mcp_server/DESIGN.md section 5.3).
 *
 * Nothing here names a genie class or field: classes and fields are found
 * through the bison class registry and their attributes (`DisplayName`,
 * `Description`, `Range`, `Enum`, `Hidden`, `ColorField`, `DropTarget`),
 * exactly as `wish::object_inspector` does for the Inspector.
 */
#pragma once

#include "src/mcp/mcp_json.hpp"

#include "src/bison/bison_object.hpp"

#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

namespace mcp {

/// @brief Readable name for @p k: its registered name, else `"#<hex>"`.
std::string key_name(bison::key_t k);

/// @brief Hash @p name and remember it, so it can be shown back later.
bison::key_t make_key(const std::string& name);

/// @brief One field of a class, resolved across its parent chain.
struct reflected_field {
  bison::key_t key;
  const bison::field* proto;
};

/// @brief Look a class prototype up in namespace @p ns; null if unknown.
bison::dynamic_ptr find_prototype(bison::key_t ns, bison::key_t klass);

/// @brief Fields of @p klass and all its parents in the `"genie"`
///        namespace, most-derived definition wins, ordered by `Order`.
///        Hidden/obsolete fields are skipped unless @p include_hidden;
///        references and `NestedData` fields, which tools can set, are not.
std::vector<reflected_field> reflect_class(bison::key_t klass, bool include_hidden = false);

/// @return Whether @p klass is @p base or descends from it.
bool class_descends_from(bison::key_t klass, bison::key_t base);

/**
 * @brief Resolve a class given by registered name or `DisplayName`
 *        (case-insensitive).
 * @return The class key, or nullopt if no registered class matches.
 */
std::optional<bison::key_t> resolve_class(const std::string& name);

/// @brief JSON description of a class: names, category, fields (type,
///        default, range, enum values, asset-reference hint) and methods.
json describe_class(bison::key_t klass, bool include_hidden = false);

/// @brief Convert a field's current value to JSON (enums as their label,
///        keys as names, asset references as `{"asset": path}`, a
///        `NestedData` field as an array or object).
json field_to_json(const bison::field& value, const bison::field* proto);

/// @brief All visible fields of @p target as a JSON object `{name: value}`,
///        and the value bindings it carries (`"<field>_binding"`).
json fields_to_json(const bison::dynamic& target, bison::key_t klass, bool include_hidden = false);

/**
 * @brief Convert @p value to the field type declared by @p proto and store it
 *        as `out[key]` (the single-entry wrapper `set_field_command` takes).
 *
 * Validates `Range` and enum names; resolves an asset path string through
 * @p ctx's `asset_manager` for `DropTarget` fields. A `NestedData` field
 * takes an array or object; `{"object": id}` and `{"key": name}` in it are
 * key values.
 * @throws tool_error `invalid_argument` or `out_of_range` on a bad value.
 */
void json_to_field_wrapper(
    context& ctx, bison::key_t key, const std::string& name, const bison::field& proto, const json& value, bison::dynamic& out);

/**
 * @brief Set one value inside a `NestedData` field: @p path is
 *        `"<field>.<entry>..."`, e.g. `"slots.0.params.speed"`.
 *
 * Stores a changed copy of @p current's whole field in @p out, as
 * json_to_field_wrapper() does. Missing dict entries are created, and an
 * index one past the end of a list appends to it.
 *
 * @param current  The field's present value, or null if it has none.
 * @throws tool_error `invalid_argument` or `unknown_field` on a bad path.
 */
void json_to_nested_wrapper(const reflected_field& rf, const std::string& path, const bison::field* current,
    const json& value, bison::dynamic& out);

/**
 * @brief The value binding field @p name (`"<field>_binding"`,
 *        spec/44_game_ui/DESIGN.md section 8.2) of a class with fields
 *        @p fields, stored in @p out; an empty string removes the binding.
 * @return false if @p name does not name a binding of one of @p fields.
 * @throws tool_error `invalid_argument` on a source that cannot be parsed.
 */
bool json_to_binding_wrapper(
    const std::vector<reflected_field>& fields, const std::string& name, const json& value, bison::dynamic& out);

/// @brief Candidate field names closest to @p wanted, for error hints.
std::string suggest_fields(const std::vector<reflected_field>& fields, const std::string& wanted);

} // namespace mcp
} // namespace bdg::genie
