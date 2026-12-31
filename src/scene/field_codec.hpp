// MIT License © 2026 Binary Dice Games
/**
 * @file field_codec.hpp
 * @brief Exact bison field <-> JSON value codec used by `.prefab` files
 *        (spec/24_prefabs/DESIGN.md section 5.1).
 *
 * Plain JSON for bool, int, float, string, key (registered name, or
 * `"#xxxxxxxx"` for an unregistered hash) and number arrays. Nested objects
 * stay readable: `{"$list": [...]}` for a classless collection keyed 0..n-1,
 * `{"$obj": {"class": name?, "fields": {...}}}` for any other (`null` for an
 * empty pointer), and `{"$ints": [...]}` for an int array no prototype names
 * (a long one as text, `baked::int_runs_text()`).
 * Anything else (byte and bool arrays, raw hashes, empty fields) is written
 * as `{"$bison": "<base64>"}` holding the field's bison serialization, so
 * every value round-trips exactly. Unlike MCP's `field_json`, nothing here
 * validates ranges, resolves assets or loses data.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace bdg::genie {

using json = nlohmann::json;

/// @brief Readable name for @p k: its registered name, else `"#xxxxxxxx"`.
std::string codec_key_name(bison::key_t k);

/// @brief Inverse of codec_key_name(): `"#xxxxxxxx"` parses back to the
///        hash, any other string hashes (and registers) as a name.
bison::key_t codec_parse_key(const std::string& name);

/// @brief Convert @p value to its exact JSON form, assuming no prototype.
json field_to_value(const bison::field& value);

/**
 * @brief Convert @p value to its exact JSON form.
 *
 * @param proto  The field's prototype, or null. When it holds the same type
 *               as @p value, key and int-array values are written plainly
 *               (the reader recovers the type from the same prototype);
 *               otherwise they are tagged (`{"$key": name}` / `$bison`).
 */
json field_to_value(const bison::field& value, const bison::field* proto);

/**
 * @brief Convert JSON written by field_to_value() back to a field.
 *
 * @param value  JSON value.
 * @param proto  The field's prototype, when known: a JSON number becomes the
 *               prototype's numeric type (int or float), a string becomes a
 *               key for a key prototype, and an array becomes an int array
 *               for an int-array prototype. Null to infer from the JSON.
 * @throws std::runtime_error on a malformed `$bison` value.
 */
bison::field value_to_field(const json& value, const bison::field* proto);

/// @brief The prototype field @p field_key of class @p klass (searching
///        its parent chain in the "genie" namespace), or null.
const bison::field* class_field_proto(
    bison::key_t klass,
    bison::key_t field_key);

/**
 * @brief Whether scene and prefab files leave out fields that hold their
 *        class default: the setting `editor.omit_default_values`, on by
 *        default. A missing field reads as the class default either way.
 */
bool omits_default_values();

/**
 * @brief The `"fields"` of a document node: every field @p d itself holds,
 *        without class defaults when omits_default_values().
 *
 * Reading an inherited field gives the object a copy of its default, so an
 * object holds defaults nobody set.
 *
 * @param klass  The class whose prototypes give the defaults. A field no
 *               prototype has is always written.
 * @param skip   Whether to leave out a field stored elsewhere in the node.
 */
json fields_to_json(const bison::dynamic& d, bison::key_t klass, bool (*skip)(bison::key_t));

/// @brief Standard base64 (RFC 4648) encode.
std::string base64_encode(const bison::buffer& bytes);

/// @brief Standard base64 decode.
/// @throws std::runtime_error on an invalid character or length.
bison::buffer base64_decode(const std::string& text);

} // namespace bdg::genie
