// MIT License © 2026 Binary Dice Games
/**
 * @file json_write.hpp
 * @brief Minimal hand-written JSON string escaping, shared by
 *        `asset_processor.cpp` (the bake cache) and `rebake.cpp` (`.meta`
 *        files) (spec/13_asset_toolchains/DESIGN.md). Baked resources are
 *        binary (spec/40_binary_baked_assets); never use this for them.
 *
 * Both files write small, fixed-shape JSON documents containing a JSON
 * *array* (`"outputs"`, `"sources"`) -- something
 * `bison::extensions::to_json()` cannot produce (it always renders a
 * `dynamic` as a JSON object, even one built index-keyed like an array;
 * see `bison.cpp`'s `dynamic_to_json()` doc comment) -- so both hand-write
 * their output text directly instead. This header covers just the shared
 * "safely quote a string" primitive that hand-writing needs; the rest of
 * each document's shape is specific enough to each caller that factoring
 * it further wouldn't remove real duplication.
 */
#pragma once

#include <cstdio>
#include <string>

namespace bdg::genie::toolchains {

/// @brief Escapes @p s for embedding inside a JSON string literal.
inline std::string json_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\r':
        out += "\\r";
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

/// @brief Renders @p s as a complete, quoted JSON string literal.
inline std::string json_string(const std::string& s) {
  return "\"" + json_escape(s) + "\"";
}

} // namespace bdg::genie::toolchains
