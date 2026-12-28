// MIT License © 2026 Binary Dice Games
/// @file file_preview.cpp
#include "src/editor/file_preview.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_map>

namespace bdg::genie {

namespace {

/// @brief The lowercase extension of @p file, without its dot.
std::string extension_of(const std::filesystem::path& file) {
  std::string ext = file.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext.empty() ? ext : ext.substr(1);
}

} // namespace

bool is_text_file(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return false;
  std::string head(4096, '\0');
  in.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(in.gcount()));
  const bool cut = head.size() == 4096; // possibly inside a character
  for (size_t i = 0; i < head.size();) {
    const auto c = static_cast<unsigned char>(head[i]);
    if (c < 0x80) {
      if ((c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f') || c == 0x7f)
        return false;
      ++i;
      continue;
    }
    const size_t length = c >= 0xc2 && c <= 0xdf ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (length == 0)
      return false;
    for (size_t k = 1; k < length; ++k) {
      if (i + k >= head.size())
        return cut;
      if ((static_cast<unsigned char>(head[i + k]) & 0xc0) != 0x80)
        return false;
    }
    i += length;
  }
  return true;
}

file_preview file_preview_of(const std::filesystem::path& file) {
  static const std::unordered_map<std::string, file_preview> kinds{
      {"ttf", file_preview::font}, {"otf", file_preview::font}, //
      {"wav", file_preview::audio}, {"mp3", file_preview::audio}, {"flac", file_preview::audio},
      {"ogg", file_preview::audio}, //
      {"ogv", file_preview::video}, //
      {"scene", file_preview::thumbnail}, {"prefab", file_preview::thumbnail}, //
      {"world", file_preview::world}, //
      {"strings", file_preview::strings}, {"languages", file_preview::strings},
      {"inputmap", file_preview::input_map},
      // Shown by asset_preview.
      {"postfx", file_preview::none}, {"shader", file_preview::none}};
  if (const auto it = kinds.find(extension_of(file)); it != kinds.end())
    return it->second;
  return is_text_file(file) ? file_preview::text : file_preview::none;
}

std::string text_language(const std::filesystem::path& file) {
  static const std::unordered_map<std::string, std::string> languages{{"py", "python"}, {"json", "json"},
      {"meta", "json"}, {"info", "json"}, {"yaml", "yaml"}, {"yml", "yaml"}, {"md", "markdown"}, {"glsl", "glsl"},
      {"frag", "glsl"}, {"vert", "glsl"}, {"hlsl", "hlsl"}, {"lua", "lua"}, {"sql", "sql"}, {"c", "c"}, {"h", "cpp"},
      {"hpp", "cpp"}, {"cpp", "cpp"}, {"cs", "cs"}, {"log", "log"}};
  const auto it = languages.find(extension_of(file));
  return it == languages.end() ? "none" : it->second;
}

} // namespace bdg::genie
