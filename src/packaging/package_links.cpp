// MIT License © 2026 Binary Dice Games
/**
 * @file package_links.cpp
 * @brief Visible sets, used-file discovery and the link check (spec/36).
 */
#include "src/packaging/package_links.hpp"

#include "src/loading/asset_dependencies.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bool is_manifest_class(key_t klass) {
  return klass == "AtlasAsset"_key || klass == "MaterialAsset"_key || klass == "TilesetAsset"_key ||
      klass == "PostEffectAsset"_key || klass == "PrefabAsset"_key || klass == "ShaderAsset"_key;
}

/// @brief The file part of a dependency path (`atlas#image` -> `atlas`).
std::string file_of(const std::string& path) {
  const auto hash = path.find('#');
  return hash == std::string::npos ? path : path.substr(0, hash);
}

} // namespace

std::vector<std::string> visible_set(
    const std::string& own_package, const std::string& startup_package, const std::vector<std::string>& linked) {
  std::vector<std::string> out;
  auto add = [&](const std::string& n) {
    if (!n.empty() && std::find(out.begin(), out.end(), n) == out.end())
      out.push_back(n);
  };
  add(own_package);
  add(startup_package);
  for (const auto& n : linked)
    add(n);
  return out;
}

std::vector<used_file> discover_used_files(scene& sc, asset_manager& assets) {
  struct pending_dep {
    asset_dependency dep;
    std::string via;
  };
  std::vector<pending_dep> pending;
  for (auto& d : collect_scene_dependencies(sc))
    pending.push_back({d, d.path});
  std::set<std::pair<uint32_t, std::string>> seen;
  std::map<std::string, std::string> files; // path -> via
  for (std::size_t i = 0; i < pending.size(); ++i) {
    const auto dep = pending[i].dep;
    const auto via = pending[i].via;
    if (dep.path.empty() || dep.path.rfind("genie:", 0) == 0)
      continue;
    if (!seen.emplace(static_cast<uint32_t>(dep.klass.id), dep.path).second)
      continue;
    files.emplace(file_of(dep.path), via);
    if (dep.klass.id == 0U || !is_manifest_class(dep.klass))
      continue;
    try {
      asset_ptr a = assets.load_sync(file_of(dep.path), dep.klass);
      if (!a || a->state() != "loaded"_key)
        continue;
      std::vector<asset_dependency> next;
      {
        auto lk = a->read_lock();
        collect_asset_dependencies(*a, file_of(dep.path), next);
      }
      for (auto& n : next)
        pending.push_back({n, via});
    } catch (const std::exception&) {
      // A missing or broken asset still counts as used (reported by path).
    }
  }
  std::vector<used_file> out;
  for (auto& [path, via] : files)
    out.push_back({path, via == path ? std::string{} : via});
  return out;
}

std::vector<link_issue> check_scene_links(const std::string& scene_path, const std::vector<std::string>& linked,
    const std::vector<used_file>& used, const std::map<std::string, std::string>& owner,
    const std::set<std::string>& known_packages, const std::string& startup_package) {
  std::vector<link_issue> out;
  auto owner_of = [&](const std::string& f) {
    auto it = owner.find(f);
    return it == owner.end() ? std::string{} : it->second;
  };
  const std::string own = owner_of(scene_path);
  for (const auto& l : linked)
    if (!known_packages.count(l))
      out.push_back({true, scene_path, {}, l, scene_path + ": links unknown package \"" + l + "\""});
  const auto visible = visible_set(own, startup_package, linked);
  std::set<std::string> used_packages;
  for (const auto& u : used) {
    const std::string pkg = owner_of(u.path);
    const std::string via = u.via.empty() ? std::string{} : " (via " + u.via + ")";
    if (pkg.empty()) {
      out.push_back({true, scene_path, u.path, {}, scene_path + ": uses \"" + u.path + "\"" + via +
                                                         ", which is in no package"});
      continue;
    }
    used_packages.insert(pkg);
    if (std::find(visible.begin(), visible.end(), pkg) == visible.end())
      out.push_back({true, scene_path, u.path, pkg, scene_path + ": uses \"" + u.path + "\"" + via +
                                                        " from package \"" + pkg + "\", which is not linked"});
  }
  for (const auto& l : linked)
    if (known_packages.count(l) && !used_packages.count(l) && l != own && l != startup_package)
      out.push_back({false, scene_path, {}, l, scene_path + ": links package \"" + l +
                                                  "\" but uses nothing from it (scripts may still use it)"});
  return out;
}

} // namespace bdg::genie
