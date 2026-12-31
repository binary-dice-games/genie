// MIT License © 2026 Binary Dice Games
/**
 * @file baked_prefab.hpp
 * @brief The baked `.prefab`: a binary prefab document
 *        (spec/40_binary_baked_assets/DESIGN.md "Baked prefabs are a binary
 *        prefab document", spec/24_prefabs/DESIGN.md section 5.1).
 *
 * The source is prefab JSON (`{"genie_prefab": 1, "root": {...}}`, written
 * by `to_prefab_text()`). The baked file stores the same document node for
 * node -- class, key, prefab node id, fields as typed `{name, kind, v}`
 * records, components, children -- so the engine rebuilds the identical
 * JSON value (and from it the object tree, with its class prototypes)
 * without parsing text, and the baker needs no engine classes.
 */
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief @p f as the shortest decimal that reads back to the same float, so
///        sources say 0.93 instead of 0.9300000071525574.
double short_double(float f);

/// @brief @p values as the text of a `{"$ints": text}` value: its numbers with
///        spaces between, `7*3` for 7 7 7. A tilemap's chunks are mostly runs.
std::string int_runs_text(const std::vector<int32_t>& values);

/// @brief Inverse of int_runs_text().
/// @throws std::runtime_error on anything else, or more than 16 million numbers.
std::vector<int32_t> int_runs_from_text(const std::string& text);

/// @brief The `{"$ints": ...}` value of @p values: int_runs_text() for more
///        than 16 numbers, such as a tilemap's chunk, else an array.
nlohmann::json ints_value(const std::vector<int32_t>& values);

/// @brief Version of the baked `.prefab` format.
inline constexpr uint32_t kPrefabBakedVersion = 1;

/// @brief Newest `"genie_prefab"` document version the encoder accepts.
inline constexpr int kPrefabDocumentVersion = 1;

/**
 * @brief Check @p doc is a prefab document the engine can load: a
 *        `"genie_prefab"` version, a `"root"` object node, and in every node
 *        a string `"class"`/`"key"`, an object `"fields"` of supported
 *        values (bool, 32-bit int, float, string, number array,
 *        `{"$key": name}`, `{"$ints": numbers or int_runs_text()}`,
 *        `{"$bison": base64}`), and arrays of component
 *        and child nodes.
 * @throws std::runtime_error naming the first problem and where it is.
 */
void validate_prefab_document(const nlohmann::json& doc);

/// @brief Parse prefab JSON source text and validate it.
/// @throws std::runtime_error on malformed JSON or an invalid document.
nlohmann::json prefab_document_from_text(const std::string& text);

/// @brief The baked `.prefab` bytes of @p doc (validated first).
/// @throws std::runtime_error if @p doc is invalid.
std::vector<uint8_t> encode_prefab(const nlohmann::json& doc);

/**
 * @brief Inverse of encode_prefab(): the prefab document, equal to the one
 *        encoded up to number representation (an integral float stays a
 *        float, every float is single precision).
 * @throws baked_error on a non-baked, stale, truncated or corrupt file.
 */
nlohmann::json decode_prefab(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
