// MIT License © 2026 Binary Dice Games
/**
 * @file post_effect_library.hpp
 * @brief Lists a project's post-processing effects: its baked
 *        `*.postfx.json` manifests (spec/34_post_processing/DESIGN.md
 *        section 5.6). Reads only the manifests' display data.
 */
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief One listed effect.
struct post_effect_entry {
  std::string path;         ///< Asset path for a camera slot (`postfx/crt.postfx.json`).
  std::string display_name;
  std::string category;
  std::string stage;        ///< `Scene` or `Final`; a preset's is its base's (empty if unknown).
  std::string description;
  std::string base;         ///< A preset's base effect path, else empty.
};

/**
 * @brief Every effect manifest under @p project_dir (recursively), sorted by
 *        category then display name. Unreadable manifests are skipped.
 */
std::vector<post_effect_entry> list_post_effects(const std::filesystem::path& project_dir);

} // namespace bdg::genie
