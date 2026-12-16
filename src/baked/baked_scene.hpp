// MIT License © 2026 Binary Dice Games
/**
 * @file baked_scene.hpp
 * @brief The baked `.scene`: a binary scene document
 *        (spec/40_binary_baked_assets/DESIGN.md "Baked scenes").
 *
 * The source is scene JSON (`{"genie_scene": 1, "fields": {...}, "layers":
 * [{..., "objects": [...]}]}`, written by `to_scene_text()`). The baked file
 * stores the same document node for node, with the records a baked prefab
 * uses, so the engine loads it without parsing text and the baker needs no
 * engine classes. Implemented in baked_prefab.cpp.
 */
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.scene` format.
inline constexpr uint32_t kSceneBakedVersion = 1;

/// @brief Newest `"genie_scene"` document version the encoder accepts.
inline constexpr int kSceneDocumentVersion = 1;

/// @brief Check @p doc is a scene document: a `"genie_scene"` version,
///        `"fields"` and `"layers"` of nodes as in a prefab document.
/// @throws std::runtime_error naming the first problem and where it is.
void validate_scene_document(const nlohmann::json& doc);

/// @brief Parse scene JSON source text and validate it.
/// @throws std::runtime_error on malformed JSON or an invalid document.
nlohmann::json scene_document_from_text(const std::string& text);

/// @brief The baked `.scene` bytes of @p doc (validated first).
/// @throws std::runtime_error if @p doc is invalid.
std::vector<uint8_t> encode_scene(const nlohmann::json& doc);

/// @brief Inverse of encode_scene().
/// @throws baked_error on a non-baked, stale, truncated or corrupt file.
nlohmann::json decode_scene(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
