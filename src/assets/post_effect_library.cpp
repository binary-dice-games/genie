// MIT License © 2026 Binary Dice Games
/// @file post_effect_library.cpp
/// @brief Implements the effect listing (spec/34_post_processing section 9).
#include "src/assets/post_effect_library.hpp"

#include "src/baked/baked_postfx.hpp"
#include "src/packaging/vfs.hpp"

#include <algorithm>
#include <fstream>
#include <map>

namespace bdg::genie {

namespace {

bool is_manifest(const std::filesystem::path& p) {
  return p.extension() == ".postfx" && !p.stem().empty();
}

bool read_entry(const std::filesystem::path& file, post_effect_entry& out) {
  auto text = vfs::read_all(file);
  if (!text)
    return false;
  baked::postfx_data m;
  try {
    m = baked::decode_postfx(reinterpret_cast<const uint8_t*>(text->data()), text->size());
  } catch (const std::exception&) {
    return false;
  }
  out.display_name = m.display_name;
  out.category = m.category;
  out.stage = m.is_preset() ? std::string{} : m.stage;
  out.description = m.description;
  out.base = m.base;
  if (out.display_name.empty())
    out.display_name = file.stem().string();
  return true;
}

} // namespace

std::vector<post_effect_entry> list_post_effects(const std::filesystem::path& project_dir) {
  std::map<std::string, post_effect_entry> by_path;
  std::error_code ec;
  if (!project_dir.empty() && std::filesystem::is_directory(project_dir, ec)) {
    for (auto it = std::filesystem::recursive_directory_iterator(project_dir, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (ec)
        break;
      // Local play data (save games), never project content.
      if (it->is_directory() && it->path().filename() == ".genie") {
        it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file() || !is_manifest(it->path()))
        continue;
      post_effect_entry e;
      if (!read_entry(it->path(), e))
        continue;
      const std::string rel = std::filesystem::relative(it->path(), project_dir, ec).generic_string();
      e.path = rel;
      by_path[e.path] = e;
    }
  }
  // A preset's stage is its base's.
  for (auto& [path, e] : by_path) {
    if (!e.base.empty() && e.stage.empty()) {
      if (auto it = by_path.find(e.base); it != by_path.end())
        e.stage = it->second.stage;
    }
  }
  std::vector<post_effect_entry> out;
  for (auto& [path, e] : by_path)
    out.push_back(std::move(e));
  std::sort(out.begin(), out.end(), [](const post_effect_entry& a, const post_effect_entry& b) {
    return a.category != b.category ? a.category < b.category : a.display_name < b.display_name;
  });
  return out;
}

} // namespace bdg::genie
