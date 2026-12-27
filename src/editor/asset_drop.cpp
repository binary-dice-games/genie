// MIT License © 2026 Binary Dice Games
/// @file asset_drop.cpp
/// @brief Asset templates and the objects dropped assets create.
#include "src/editor/asset_drop.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/editor/package_commands.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/scene_grid.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"

#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kPrefabClass = "PrefabAsset";

struct builtin_template {
  const char* asset_class;
  const char* json;
};

// Replaced per project by `editor/asset_templates/<asset_class>.json`.
constexpr builtin_template kBuiltin[] = {
    {"AtlasImage", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "SpriteComponent", "fields": { "image": "{path}" } } ] })JSON"},
    {"SoundAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "AudioSourceComponent", "fields": { "sound_name": "{path}" } } ] })JSON"},
    {"VideoAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "SpriteComponent", "fields": { "width": 320, "height": 180 } },
    { "class": "VideoComponent", "fields": { "video_name": "{path}", "autoplay": true } } ] })JSON"},
    {"FontAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "TextComponent",
      "fields": { "width": 200, "height": 60, "font_size": 24, "text": "Text", "font_name": "{path}" } } ] })JSON"},
    {"ScriptAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "ScriptComponent",
      "calls": [ { "method": "add_slot", "params": { "script": "{path}", "class_name": "" },
                   "undo": "remove_slot", "undo_params": { "index": 0 } } ] } ] })JSON"},
    {"TilesetAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "TilemapComponent", "fields": { "tileset": "{path}" } } ] })JSON"},
    {"AnimationAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "AnimationComponent", "fields": { "asset": "{path}" } } ] })JSON"},
    {"ShaderAsset", R"JSON({ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "SpriteComponent", "fields": { "width": 100, "height": 100, "shader_name": "{path}" } } ] })JSON"},
};

std::filesystem::path project_template_file(
    const std::filesystem::path& project_dir, const std::string& asset_class) {
  // A drag class is a plain name; anything else must not reach the file system.
  if (project_dir.empty() || asset_class.find_first_of("/\\.:") != std::string::npos)
    return {};
  return project_dir / "editor" / "asset_templates" / (asset_class + ".json");
}

/// @brief @p text as the contents of a JSON string.
std::string json_escape(const std::string& text) {
  std::string out;
  for (const char c : text) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += c;
  }
  return out;
}

void replace_all(std::string& text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
    text.replace(at, from.size(), to);
}

/// @brief The image name of an atlas reference, else the file's stem.
std::string asset_name(const std::string& path) {
  if (const auto hash = path.find('#'); hash != std::string::npos)
    return path.substr(hash + 1);
  return std::filesystem::path{path}.stem().string();
}

std::optional<object_template> fill_template(std::string json, const dropped_asset& asset) {
  replace_all(json, "{path}", json_escape(asset.path));
  replace_all(json, "{name}", json_escape(asset_name(asset.path)));
  return parse_object_template(json);
}

} // namespace

std::optional<dropped_asset> parse_asset_payload(std::string_view payload) {
  const auto bar = payload.find('|');
  if (bar == std::string_view::npos || bar == 0 || bar + 1 == payload.size())
    return std::nullopt;
  return dropped_asset{std::string{payload.substr(0, bar)}, std::string{payload.substr(bar + 1)}};
}

std::string builtin_asset_template_json(const std::string& asset_class) {
  for (const auto& t : kBuiltin)
    if (asset_class == t.asset_class)
      return t.json;
  return {};
}

bool accepts_asset_drop(const std::filesystem::path& project_dir, const std::string& asset_class) {
  if (asset_class == kPrefabClass || !builtin_asset_template_json(asset_class).empty())
    return true;
  std::error_code ec;
  const auto file = project_template_file(project_dir, asset_class);
  return !file.empty() && std::filesystem::is_regular_file(file, ec);
}

std::optional<object_template> load_asset_template(
    const std::filesystem::path& project_dir, const dropped_asset& asset) {
  std::error_code ec;
  const auto file = project_template_file(project_dir, asset.asset_class);
  if (!file.empty() && std::filesystem::is_regular_file(file, ec)) {
    std::ifstream in(file);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (auto loaded = fill_template(std::move(text), asset))
      return loaded;
    log_warning(kLogEditor, "asset template: " + file.string() + " is not usable");
  }
  std::string builtin = builtin_asset_template_json(asset.asset_class);
  if (builtin.empty())
    return std::nullopt;
  return fill_template(std::move(builtin), asset);
}

std::optional<object_ref> create_from_asset(
    context& ctx, key_t scene_name, const dropped_asset& asset, const asset_drop_target& target) {
  auto* em = ctx.editor_manager.get();
  if (!em || is_sketch_layer(ctx, scene_name, target.layer_key))
    return std::nullopt;

  std::optional<object_template> tmpl;
  if (asset.asset_class != kPrefabClass) {
    tmpl = load_asset_template(ctx.project_dir, asset);
    if (!tmpl)
      return std::nullopt;
  }

  // spec/36 section 6.6
  drop_link_scope link_scope(ctx, scene_name, asset.path.substr(0, asset.path.find('#')));

  if (!tmpl) {
    std::optional<key_t> layer_key;
    if (!target.parent)
      layer_key = target.layer_key;
    auto cmd = std::make_unique<instantiate_prefab_command>(
        asset.path, scene_name, layer_key, target.parent, std::string{}, target.position);
    auto* raw = cmd.get();
    if (!em->execute(ctx, std::move(cmd)) || raw->created_id().id == 0U)
      return std::nullopt;
    return object_ref{scene_name, raw->created_id()};
  }

  const bool own_group = em->begin_group("Add " + tmpl->name);
  auto created = instantiate_object_template(ctx, *tmpl, scene_name, target.layer_key, target.parent);
  if (created && target.position) {
    object* obj = resolve_object(ctx, *created);
    if (obj && !obj->find_component("PoseComponent"_key))
      em->execute(ctx, std::make_unique<add_component_command>(*created, "PoseComponent"_key));
    const auto& p = *target.position;
    dynamic value;
    value["position"_key] = std::vector<float>{p[0], p[1], p[2]};
    em->execute(ctx,
        std::make_unique<set_field_command>(*created, "position"_key, std::move(value), "PoseComponent"_key));
  }
  if (own_group)
    em->end_group();
  return created;
}

std::optional<object_ref> drop_asset_at(context& ctx, key_t scene_name, const dropped_asset& asset,
    const view_2d& base, vec2 screen_point) {
  if (!ctx.editor_manager || base.zoom == 0.0f)
    return std::nullopt;
  // Under the selected object (of this scene), else on the active layer.
  asset_drop_target target;
  object* parent = nullptr;
  if (auto sel = ctx.editor_manager->current_selection(); sel && sel->scene_name == scene_name) {
    parent = resolve_object(ctx, *sel);
    if (parent)
      target.parent = sel;
  }
  if (parent) {
    const auto location = locate_object(ctx, *target.parent);
    if (!location)
      return std::nullopt;
    target.layer_key = location->layer_key;
  } else {
    const auto active = ctx.editor_manager->active_layer(ctx, scene_name);
    if (!active)
      return std::nullopt;
    target.layer_key = *active;
  }
  const layer* lyr = resolve_layer(ctx, scene_name, target.layer_key);
  const view_2d view = lyr ? layer_view(base, *lyr) : base;
  vec2 position = view.to_world(screen_point);
  // From the side the pointer also gives a height, on the camera's depth row.
  float elevation = 0.0f;
  // With "Snap to Grid", the new object lands on a tile centre or corner.
  const scene* sc = lyr ? lyr->owning_scene() : nullptr;
  const float cell = ctx.editor_manager->snap_to_grid() && sc ? sc->cell_size() : 0.0f;
  if (view.pitch == view_pitch::side && view.level_height > 0.0f) {
    const vec2 on_row = view.point_on_row(screen_point, view.turn(view.camera).y);
    position = view.unturn({on_row.x, view.turn(view.camera).y});
    // Each axis on its own here, as dragging does from the side: half cells.
    position = {snap_half_cell(position.x, cell), snap_half_cell(position.y, cell)};
    elevation = snap_half_cell(on_row.y, cell) - (parent ? height_of(*parent) : 0.0f);
  } else {
    snap_center_or_corner(position.x, position.y, cell);
  }
  if (parent)
    position = parent->world_transform().inverse().apply(position);
  target.position = std::array<float, 3>{position.x, position.y, elevation};

  return create_from_asset(ctx, scene_name, asset, target);
}

} // namespace bdg::genie
