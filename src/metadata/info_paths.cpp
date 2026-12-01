// MIT License © 2026 Binary Dice Games
/// @file info_paths.cpp
#include "src/metadata/info_paths.hpp"

namespace bdg::genie::metadata {

namespace fs = std::filesystem;

namespace {

bool safe_relative(const std::string& p) {
  if (p.empty())
    return false;
  fs::path path(p);
  if (path.is_absolute() || path.has_root_name() || path.has_root_directory())
    return false;
  for (const auto& part : path.lexically_normal())
    if (part == "..")
      return false;
  return true;
}

} // namespace

asset_address split_address(const std::string& address) {
  auto pos = address.find('#');
  if (pos == std::string::npos)
    return {address, {}};
  return {address.substr(0, pos), address.substr(pos + 1)};
}

std::optional<fs::path> resolve_info_path(const fs::path& source_dir, const std::string& resource_path) {
  if (!safe_relative(resource_path))
    return std::nullopt;
  fs::path rel = fs::path(resource_path).lexically_normal();
  std::error_code ec;
  while (!rel.empty() && rel.has_extension() || !rel.empty()) {
    fs::path meta = source_dir / rel;
    meta += ".meta";
    // `<path>.meta` (stem form) or `<stem>.meta`.
    fs::path stem_meta = source_dir / rel.parent_path() / (rel.stem().string() + ".meta");
    if (fs::is_regular_file(stem_meta, ec)) {
      fs::path info = stem_meta;
      info.replace_extension(".info");
      return info;
    }
    if (fs::is_regular_file(meta, ec)) {
      fs::path info = source_dir / rel;
      info += ".info";
      return info;
    }
    if (!rel.has_extension())
      break;
    rel.replace_extension(); // strip one trailing extension and retry
  }
  return std::nullopt;
}

std::optional<fs::path> folder_info_path(const fs::path& source_dir, const std::string& folder) {
  if (folder.empty())
    return source_dir / "_folder.info";
  if (!safe_relative(folder))
    return std::nullopt;
  return source_dir / fs::path(folder).lexically_normal() / "_folder.info";
}

} // namespace bdg::genie::metadata
