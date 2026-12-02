// MIT License © 2026 Binary Dice Games
/**
 * @file post_effect_library.hpp
 * @brief Lists the post-processing effects a camera can use: the built-in
 *        library (`genie:postfx/...`) and a project's own baked
 *        `*.postfx.json` manifests (spec/34_post_processing/DESIGN.md
 *        sections 5.6 and 9). Reads only the manifests' display data.
 */
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief One listed effect.
struct post_effect_entry {
  std::string path;         ///< Asset path for a camera slot (`genie:postfx/crt.postfx.json`).
  std::string display_name;
  std::string category;
  std::string stage;        ///< `Scene` or `Final`; a preset's is its base's (empty if unknown).
  std::string description;
  std::string base;         ///< A preset's base effect path, else empty.
  bool builtin = false;
};

/**
 * @brief Every effect manifest under the built-in dir's `postfx/` and, when
 *        @p project_dir is non-empty, under @p project_dir (recursively),
 *        sorted by category then display name. A project manifest at the
 *        same relative path as a built-in one replaces it (it is what
 *        `genie:` resolves to). Unreadable manifests are skipped.
 */
std::vector<post_effect_entry> list_post_effects(const std::filesystem::path& project_dir);

} // namespace bdg::genie
