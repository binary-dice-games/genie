// MIT License © 2026 Binary Dice Games
/**
 * @file file_preview.hpp
 * @brief Which preview the Inspector shows for a selected asset file
 *        (spec/09_editor/DESIGN.md "Asset previews").
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace bdg::genie {

/// @brief The Inspector's previews of whole files. Post effects and sprite
///        shaders have their own (`is_previewable_asset()`).
enum class file_preview {
  none,
  font,      ///< `FontPreview`
  text,      ///< wish's `TextEditor`, read-only
  audio,     ///< `AudioPreview`
  video,     ///< `VideoPreview`
  thumbnail, ///< The file's thumbnail: scenes and prefabs
  world,     ///< `WorldPreview`
  strings,   ///< `StringTableEditor`: localization, to edit
  input_map, ///< A baked `.inputmap` decoded to JSON, in the `TextEditor`
};

/// @brief Larger text files get no preview: the text editor would stall.
inline constexpr std::uintmax_t kMaxTextPreviewBytes = 1024 * 1024;

/// @brief The preview of the resource file @p file: by its extension, or
///        `text` for any other file that holds text, whatever its extension.
file_preview file_preview_of(const std::filesystem::path& file);

/// @brief Whether the start of @p file is UTF-8 text without control
///        characters. An empty file is text, a missing one is not.
bool is_text_file(const std::filesystem::path& file);

/// @brief The `"language"` of wish's `TextEditor` for @p file, "none" if it
///        has no highlighting.
std::string text_language(const std::filesystem::path& file);

} // namespace bdg::genie
