// MIT License © 2026 Binary Dice Games
/// @file world_commands.cpp
#include "src/editor/world_commands.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/baked/baked_file.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/rebake.hpp"
#include "src/toolchains/world_toolchain.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;
namespace fs = std::filesystem;

// ── edit_world_command ───────────────────────────────────────────────────────

edit_world_command::edit_world_command(
    std::string path, world_definition before, world_definition after, std::string label)
    : path_(std::move(path)), before_(std::move(before)), after_(std::move(after)), label_text_(std::move(label)) {}

void edit_world_command::redo(context& ctx) {
  apply(ctx, after_);
}

void edit_world_command::undo(context& ctx) {
  apply(ctx, before_);
}

bool edit_world_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<edit_world_command*>(&next);
  if (!other || other->path_ != path_)
    return false;
  after_ = other->after_;
  label_text_ = other->label_text_;
  return true;
}

void edit_world_command::apply(context& ctx, const world_definition& data) {
  if (!ctx.asset_manager)
    return;
  if (auto world = std::dynamic_pointer_cast<world_asset>(ctx.asset_manager->find(path_, "WorldAsset"_key)))
    world->set_data(data);
  save_world(ctx, path_, data);
}

bool save_world(context& ctx, const std::string& path, const world_definition& data) {
  std::string error;
  const fs::path& source_dir = ctx.asset_manager->source_dir();
  if (source_dir.empty()) {
    const fs::path file = ctx.resource_dir / path;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (baked::write_file(file, encode_world(data), error))
      return true;
    log_error(kLogAssets, "cannot write " + path + ": " + error);
    return false;
  }
  const fs::path rel{path};
  const fs::path base = ctx.asset_manager->sources().resolve(rel.parent_path() / rel.stem());
  const fs::path source = base.string() + ".world";
  const fs::path meta = base.string() + ".meta";
  std::error_code ec;
  fs::create_directories(source.parent_path(), ec);
  {
    std::ofstream out(source, std::ios::binary | std::ios::trunc);
    out << world_to_json(data);
    if (!out) {
      log_error(kLogAssets, "cannot write world source " + source.string());
      return false;
    }
  }
  toolchains::write_meta_if_missing(meta, "world", "world", source.filename().string());
  if (toolchains::rebake(ctx.asset_manager->sources(), ctx.resource_dir, meta, toolchains::register_world_toolchain, error))
    return true;
  log_error(kLogAssets, "world bake failed: " + error);
  return false;
}

bool world_path_taken(const context& ctx, const std::string& path) {
  std::error_code ec;
  if (fs::exists(ctx.resource_dir / path, ec))
    return true;
  if (!ctx.asset_manager || ctx.asset_manager->source_dir().empty())
    return false;
  return fs::exists(ctx.asset_manager->sources().resolve(fs::path(path).replace_extension(".meta")), ec);
}

std::string create_world(context& ctx, std::string path, const world_definition& data) {
  if (!ctx.asset_manager)
    return {};
  if (path.empty()) {
    path = "worlds/new_world.world";
    for (int i = 2; world_path_taken(ctx, path); ++i)
      path = "worlds/new_world_" + std::to_string(i) + ".world";
  }
  return save_world(ctx, path, data) && load_world(ctx, path) ? path : std::string{};
}

// ── Finding worlds ───────────────────────────────────────────────────────────

std::vector<std::string> list_resource_files(const fs::path& resource_dir, const std::string& extension) {
  std::vector<std::string> out;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(resource_dir, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (it->path().extension() != extension || !it->is_regular_file(ec))
      continue;
    const std::string rel = it->path().lexically_relative(resource_dir).generic_string();
    if (rel.rfind("res/", 0) != 0 && rel.rfind("genie/", 0) != 0) // wish's and the editor's own files
      out.push_back(rel);
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::shared_ptr<world_asset> load_world(context& ctx, const std::string& path) {
  if (path.empty() || !ctx.asset_manager)
    return nullptr;
  auto found = ctx.asset_manager->find(path, "WorldAsset"_key);
  if (!found || found->state() != "loaded"_key) {
    std::error_code ec;
    if (!fs::is_regular_file(ctx.resource_dir / path, ec))
      return nullptr; // renamed or deleted: nothing worth an error every frame
    try {
      found = ctx.asset_manager->load_sync(path, "WorldAsset"_key);
    } catch (const std::exception& e) {
      log_warning(kLogAssets, path + ": " + e.what());
      return nullptr;
    }
  }
  if (found->state() != "loaded"_key)
    return nullptr;
  return std::dynamic_pointer_cast<world_asset>(found);
}

void follow_world(context& ctx, const std::string& scene_path) {
  auto* em = ctx.editor_manager.get();
  if (!em)
    return;
  const auto current = load_world(ctx, em->world_path());
  if (current && current->data()->find(scene_path))
    return;
  const auto worlds = list_resource_files(ctx.resource_dir, ".world");
  for (const std::string& path : worlds)
    if (auto world = load_world(ctx, path); world && world->data()->find(scene_path)) {
      em->set_world_path(path);
      return;
    }
  if (!current)
    em->set_world_path(worlds.empty() ? std::string{} : worlds.front());
}

// ── Layout ───────────────────────────────────────────────────────────────────

vec2 snap_to_grid(vec2 v, float grid) {
  if (!(grid > 0.0f))
    return v;
  return {std::round(v.x / grid) * grid, std::round(v.y / grid) * grid};
}

world_scene world_scene_between(vec2 a, vec2 b, float grid) {
  a = snap_to_grid(a, grid);
  b = snap_to_grid(b, grid);
  const float least = std::max(grid, kMinWorldSceneSize);
  world_scene s;
  s.position = {std::min(a.x, b.x), std::min(a.y, b.y)};
  s.size = {std::max(std::abs(a.x - b.x), least), std::max(std::abs(a.y - b.y), least)};
  return s;
}

void resize_world_scene(world_scene& s, int edges, vec2 to) {
  rect r = s.world_bounds();
  if (edges & world_edge_left)
    r.min.x = std::min(to.x, r.max.x - kMinWorldSceneSize);
  if (edges & world_edge_top)
    r.min.y = std::min(to.y, r.max.y - kMinWorldSceneSize);
  if (edges & world_edge_right)
    r.max.x = std::max(to.x, r.min.x + kMinWorldSceneSize);
  if (edges & world_edge_bottom)
    r.max.y = std::max(to.y, r.min.y + kMinWorldSceneSize);
  s.origin += r.min - s.position;
  s.position = r.min;
  s.size = r.max - r.min;
}

void fit_world_scene(world_scene& s, const rect& content, float grid) {
  rect r = content;
  if (grid > 0.0f) {
    r.min = {std::floor(r.min.x / grid) * grid, std::floor(r.min.y / grid) * grid};
    r.max = {std::ceil(r.max.x / grid) * grid, std::ceil(r.max.y / grid) * grid};
  }
  s.position += r.min - s.origin;
  s.origin = r.min;
  s.size = {std::max(r.max.x - r.min.x, kMinWorldSceneSize), std::max(r.max.y - r.min.y, kMinWorldSceneSize)};
}

void align_world_scene(world_scene& s, const rect& content, float grid) {
  s.origin = grid > 0.0f ? vec2{std::floor(content.min.x / grid) * grid, std::floor(content.min.y / grid) * grid}
                         : content.min;
}

void apply_scene_content(world_definition& world, world_scene& s, const scene_preview_info& content, bool fit) {
  const auto scenes = std::count_if(
      world.scenes.begin(), world.scenes.end(), [](const world_scene& e) { return !e.scene.empty(); });
  if (scenes == 1)
    world.plane = content.plane;
  if (content.plane != world.plane)
    return;
  if (fit) {
    const vec2 position = s.position;
    fit_world_scene(s, content.area, world.grid);
    s.position = position;
  } else {
    align_world_scene(s, content.area, world.grid);
  }
}

void assign_world_scene(world_definition& world, size_t index, const std::string& scene) {
  if (index >= world.scenes.size())
    return;
  if (const auto other = world.find(scene); other && *other != index)
    world.scenes[*other].scene.clear();
  world.scenes[index].scene = scene;
}

vec2 free_world_position(const world_definition& world) {
  if (world.scenes.empty())
    return {};
  vec2 out = {world.scenes.front().world_bounds().max.x, world.scenes.front().position.y};
  for (const world_scene& s : world.scenes)
    out = {std::max(out.x, s.world_bounds().max.x), std::min(out.y, s.position.y)};
  return out;
}

} // namespace bdg::genie
