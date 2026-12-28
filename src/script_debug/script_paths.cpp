// MIT License © 2026 Binary Dice Games
/// @file script_paths.cpp
/// @brief Script path mapping for the debugger (spec/58_script_debugger
///        section 4.4).
#include "src/script_debug/script_paths.hpp"

#include <algorithm>
#include <cctype>
#include <utility>
#include <system_error>

namespace bdg::genie {

namespace {

std::string normalized(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
#if defined(_WIN32)
  std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
#endif
  return path;
}

std::string base_name(const std::string& path) {
  std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool is_file(const std::filesystem::path& p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

} // namespace

// ── project_script_paths ─────────────────────────────────────────────────────

project_script_paths::project_script_paths(
    source_tree sources,
    std::filesystem::path resource_dir,
    std::function<std::optional<std::string>(const std::string&)> read_source)
    : sources_(std::move(sources)),
      resource_dir_(std::move(resource_dir)),
      read_source_(std::move(read_source)) {}

void project_script_paths::set_client_root(std::filesystem::path root) {
  std::lock_guard lock(mutex_);
  client_assets_ = root.empty() ? std::filesystem::path{} : root / "assets";
}

std::optional<std::string> project_script_paths::relative_to(
    const std::filesystem::path& root,
    const std::string& path) const {
  if (root.empty()) {
    return std::nullopt;
  }
  std::string r = normalized(root.lexically_normal().generic_string());
  std::string p = normalized(std::filesystem::path{path}.lexically_normal().generic_string());
  if (!r.empty() && r.back() != '/') {
    r += '/';
  }
  if (p.size() <= r.size() || p.compare(0, r.size(), r) != 0) {
    return std::nullopt;
  }
  // Keep the original spelling of the remainder (case matters for assets).
  std::string original = std::filesystem::path{path}.lexically_normal().generic_string();
  return original.substr(original.size() - (p.size() - r.size()));
}

nlohmann::json project_script_paths::to_source(const std::string& asset_path) {
  std::lock_guard lock(mutex_);
  nlohmann::json source = {{"name", base_name(asset_path)}};
  // The client's checkout first (its breakpoints use those paths), then
  // the engine's own source and baked copies.
  if (!client_assets_.empty() && is_file(client_assets_ / asset_path)) {
    source["path"] = (client_assets_ / asset_path).lexically_normal().string();
  } else if (!sources_.empty() && is_file(sources_.resolve(asset_path))) {
    source["path"] = sources_.resolve(asset_path).lexically_normal().string();
  } else if (is_file(resource_dir_ / asset_path)) {
    source["path"] = (resource_dir_ / asset_path).lexically_normal().string();
  } else {
    auto [it, inserted] = references_.try_emplace(asset_path, 0);
    if (inserted) {
      it->second = static_cast<int>(references_.size());
      reference_paths_[it->second] = asset_path;
    }
    source["sourceReference"] = it->second;
    source["origin"] = "package";
  }
  return source;
}

std::optional<std::string> project_script_paths::to_asset(const nlohmann::json& source) {
  std::lock_guard lock(mutex_);
  if (!source.is_object()) {
    return std::nullopt;
  }
  if (int ref = source.value("sourceReference", 0); ref > 0) {
    auto it = reference_paths_.find(ref);
    if (it != reference_paths_.end()) {
      return it->second;
    }
  }
  std::string path = source.value("path", "");
  if (path.empty()) {
    return std::nullopt;
  }
  if (auto rel = relative_to(client_assets_, path)) {
    return rel;
  }
  for (const source_folder& folder : sources_.folders()) {
    if (auto rel = relative_to(folder.dir, path)) {
      return folder.name + "/" + *rel;
    }
  }
  for (const auto* root : {&sources_.root(), &std::as_const(resource_dir_)}) {
    if (auto rel = relative_to(*root, path)) {
      return rel;
    }
  }
  if (!std::filesystem::path{path}.is_absolute()) {
    return normalized(path); // already an asset path
  }
  return std::nullopt;
}

std::optional<std::string> project_script_paths::source_text(int reference) {
  std::string asset;
  {
    std::lock_guard lock(mutex_);
    auto it = reference_paths_.find(reference);
    if (it == reference_paths_.end()) {
      return std::nullopt;
    }
    asset = it->second;
  }
  return read_source_ ? read_source_(asset) : std::nullopt;
}

} // namespace bdg::genie
