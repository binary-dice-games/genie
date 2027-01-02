// MIT License © 2026 Binary Dice Games
/// @file scene_start.cpp
#include "src/loading/scene_start.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/texture_streamer.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

void scene_start::reset() {
  started_ = 0;
  waiting_ = 0;
  pending_.clear();
  seen_.clear();
}

bool scene_start::ready(scene& sc, scene* global, asset_manager& assets, const std::filesystem::path& resource_dir,
    deferred_capable_renderer* gpu) {
  if (started(sc))
    return true;
  if (waiting_ != sc.serial()) {
    reset();
    waiting_ = sc.serial();
    for (const asset_dependency& dep : collect_scene_dependencies(sc))
      add(dep, resource_dir);
    if (global)
      for (const asset_dependency& dep : collect_scene_dependencies(*global))
        add(dep, resource_dir);
  }
  // What settles may name more, appended to pending_ and looked at right away.
  std::vector<asset_dependency> waiting;
  for (size_t i = 0; i < pending_.size(); ++i) {
    const asset_dependency dep = pending_[i];
    if (!settle(dep, assets, resource_dir, gpu))
      waiting.push_back(dep);
  }
  pending_ = std::move(waiting);
  if (!pending_.empty())
    return false;
  reset();
  started_ = sc.serial();
  return true;
}

void scene_start::add(const asset_dependency& dep, const std::filesystem::path& resource_dir) {
  if (seen_.emplace(static_cast<uint32_t>(dep.klass.id), dep.path).second && dependency_exists(dep, resource_dir))
    pending_.push_back(dep);
}

bool scene_start::settle(const asset_dependency& dep, asset_manager& assets,
    const std::filesystem::path& resource_dir, deferred_capable_renderer* gpu) {
  if (dep.klass.id == 0U) {
    texture_streamer* streamer = gpu ? &gpu->state<texture_streamer>() : nullptr;
    if (!streamer || !streamer->enabled())
      return true;
    const std::string file = dependency_file(dep, resource_dir);
    return file.empty() || gpu->has_cached_texture(file) || !streamer->request(file, dep.path);
  }
  asset_ptr a;
  try {
    a = assets.load(dep.path, dep.klass);
  } catch (const std::runtime_error&) {
    return true; // a path outside the sandbox
  }
  if (!a || a->state() == "loading"_key)
    return !a;
  std::vector<asset_dependency> named;
  {
    const auto lock = a->read_lock();
    collect_asset_dependencies(*a, dep.path, named);
  }
  // A texture asset only checks its file; its pixels are an image.
  if (dep.klass == "TextureAsset"_key)
    named.push_back({key_t{0U}, dep.path});
  for (const asset_dependency& next : named)
    add(next, resource_dir);
  return true;
}

} // namespace bdg::genie
