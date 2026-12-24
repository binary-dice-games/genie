// MIT License © 2026 Binary Dice Games
/// @file tools_world.cpp
/// @brief MCP tools `get_world`, `create_world` and `edit_world`: laying
///        scenes out on a world's map (docs/worlds.md).

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/editor/world_commands.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

namespace fs = std::filesystem;

json obj_schema(json props, std::vector<std::string> required = {}) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

json pair_json(vec2 v) {
  return json::array({v.x, v.y});
}

/// @brief The [x, y] argument @p field of @p a.
vec2 require_pair(const json& a, const char* field) {
  const json& v = a[field];
  if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number())
    throw tool_error("invalid_argument", std::string("'") + field + "' must be [x, y]");
  return {v[0].get<float>(), v[1].get<float>()};
}

/// @brief Applies the `plane` and `grid` arguments, if given.
void apply_settings(const json& a, world_definition& world) {
  if (a.contains("plane")) {
    const std::string plane = require_string(a, "plane");
    if (plane != "Floor" && plane != "Side")
      throw tool_error("invalid_argument", "'plane' must be Floor or Side");
    world.plane = plane == "Side" ? world_plane::side : world_plane::floor;
  }
  if (a.contains("grid")) {
    if (!a["grid"].is_number() || !std::isfinite(a["grid"].get<float>()) || a["grid"].get<float>() < 0.0f)
      throw tool_error("invalid_argument", "'grid' must be a number, 0 (no snapping) or more");
    world.grid = a["grid"].get<float>();
  }
}

/// @brief The world the call names: `path`, else the World panel's.
std::pair<std::string, std::shared_ptr<world_asset>> require_world(tool_context& tc, const json& a) {
  const std::string path = a.contains("path") ? require_string(a, "path") : tc.em.world_path();
  if (path.empty())
    throw tool_error("not_found", "no world is shown in the editor", "pass 'path'; get_world lists the worlds");
  auto world = load_world(tc.ctx, path);
  if (!world)
    throw tool_error("not_found", "no world '" + path + "'", "get_world without 'path' lists the worlds");
  return {path, world};
}

/// @brief What @p scene_path shows: of the loaded scene, else from its
///        preview; nullopt while neither is there.
std::optional<scene_preview_info> scene_content(tool_context& tc, const std::string& scene_path) {
  for (const std::string& name : scene_names(tc)) {
    const scene_handle h = find_scene(tc, name);
    if (!h.sc || (h.sc->source_path() != scene_path && tc.em.scene_path(h.key) != scene_path))
      continue;
    const world_plane plane = scene_plane(*h.sc);
    if (const auto area = scene_content_bounds(*h.sc, plane))
      return scene_preview_info{*area, plane};
  }
  return read_scene_preview_info(tc.ctx.resource_dir / (scene_path + kScenePreviewSuffix));
}

/// @brief Whether @p a and @p b share a stretch of an edge, so that a player
///        can walk from one into the other.
bool touching(const rect& a, const rect& b) {
  const float w = std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x);
  const float h = std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y);
  return (w == 0.0f && h > 0.0f) || (h == 0.0f && w > 0.0f);
}

bool overlapping(const rect& a, const rect& b) {
  return std::min(a.max.x, b.max.x) > std::max(a.min.x, b.min.x) &&
      std::min(a.max.y, b.max.y) > std::max(a.min.y, b.min.y);
}

json world_json(const std::string& path, const world_definition& world) {
  json scenes = json::array();
  for (const world_scene& s : world.scenes) {
    json e = {{"scene", s.scene}, {"position", pair_json(s.position)}, {"size", pair_json(s.size)},
        {"origin", pair_json(s.origin)}};
    if (!s.name.empty())
      e["name"] = s.name;
    json neighbours = json::array(), overlaps = json::array();
    for (const world_scene& o : world.scenes) {
      if (&o == &s)
        continue;
      if (touching(s.world_bounds(), o.world_bounds()))
        neighbours.push_back(o.scene);
      else if (overlapping(s.world_bounds(), o.world_bounds()))
        overlaps.push_back(o.scene);
    }
    e["neighbours"] = std::move(neighbours);
    if (!overlaps.empty())
      e["overlaps"] = std::move(overlaps);
    scenes.push_back(std::move(e));
  }
  return {{"path", path}, {"plane", world.plane == world_plane::side ? "Side" : "Floor"}, {"grid", world.grid},
      {"scenes", std::move(scenes)}};
}

// ── The tools ────────────────────────────────────────────────────────────────

json get_world(tool_context& tc, const json& a) {
  const json worlds = list_resource_files(tc.ctx.resource_dir, ".world");
  if (!a.contains("path") && !load_world(tc.ctx, tc.em.world_path()))
    return {{"worlds", worlds}};
  const auto [path, world] = require_world(tc, a);
  const auto data = world->data();
  json out = world_json(path, *data);
  json unplaced = json::array();
  for (const std::string& scene : list_resource_files(tc.ctx.resource_dir, ".scene"))
    if (!data->find(scene))
      unplaced.push_back(scene);
  out["unplaced_scenes"] = std::move(unplaced);
  out["worlds"] = worlds;
  return out;
}

json create_world_tool(tool_context& tc, const json& a) {
  std::string path;
  if (a.contains("path")) {
    const fs::path p = fs::path(require_string(a, "path")).lexically_normal();
    if (p.extension() != ".world" || p.stem().empty() || p.is_absolute() || p.has_root_name() || *p.begin() == "..")
      throw tool_error("invalid_argument", "'path' must be a relative .world path such as worlds/overworld.world");
    path = p.generic_string();
    if (world_path_taken(tc.ctx, path))
      throw tool_error("conflict", "'" + path + "' is taken by an existing asset", "edit_world changes a world");
  }
  world_definition data;
  apply_settings(a, data);
  path = create_world(tc.ctx, path, data);
  if (path.empty())
    throw tool_error("internal", "the world could not be written", "see get_log");
  tc.em.set_world_path(path);
  return world_json(path, data);
}

/// @brief Adds or changes the entry of one element of `scenes`.
void place_scene(tool_context& tc, world_definition& world, const json& a) {
  if (!a.is_object())
    throw tool_error("invalid_argument", "each of 'scenes' must be an object");
  const std::string scene = require_string(a, "scene");
  auto index = world.find(scene);
  const bool added = !index;
  if (added) {
    std::error_code ec;
    if (fs::path(scene).extension() != ".scene" || !fs::is_regular_file(tc.ctx.resource_dir / scene, ec))
      throw tool_error("not_found", "no scene file '" + scene + "'",
          "get_world lists the scenes that can be added; save_scene writes a new one");
    world_scene s;
    s.position = free_world_position(world);
    s.scene = scene;
    world.scenes.push_back(std::move(s));
    index = world.scenes.size() - 1;
  }
  world_scene& s = world.scenes[*index];
  if (a.contains("name"))
    s.name = require_string(a, "name");
  const bool fit = a.contains("size") ? false : a.value("fit", added);
  if (a.contains("size"))
    s.size = require_pair(a, "size");
  // `position` is where the rectangle ends up, so it is set after a fit.
  const bool align = added && !fit && !a.contains("origin");
  if (fit || align) {
    const auto content = scene_content(tc, scene);
    if (fit && !content) {
      if (tc.ctx.thumbnails)
        tc.ctx.thumbnails->request_preview(scene);
      throw tool_error("wrong_state", "the bounds of '" + scene + "' are not known yet",
          "its preview is being rendered: try again in a moment, or give 'size' and 'origin'");
    }
    if (added && content)
      apply_scene_content(world, s, *content, fit);
    if (fit && content->plane != world.plane)
      throw tool_error("invalid_argument", "'" + scene + "' is not played on this world's plane",
          "give its 'size' and 'origin', or add it to a world with the other 'plane'");
    if (fit && !added)
      fit_world_scene(s, content->area, world.grid);
  }
  if (a.contains("origin"))
    s.origin = require_pair(a, "origin");
  if (a.contains("position"))
    s.position = require_pair(a, "position");
}

json edit_world(tool_context& tc, const json& a) {
  const auto [path, asset] = require_world(tc, a);
  const world_definition before = *asset->data();
  world_definition after = before;
  apply_settings(a, after); // the grid is used by fitted bounds
  std::vector<std::string> done;
  if (a.contains("remove")) {
    if (!a["remove"].is_array())
      throw tool_error("invalid_argument", "'remove' must be an array of scene paths");
    for (const json& r : a["remove"]) {
      const auto index = r.is_string() ? after.find(r.get<std::string>()) : std::nullopt;
      if (!index)
        throw tool_error("not_found", r.dump() + " is not in this world");
      done.push_back("Remove \"" + after.scenes[*index].label() + "\" from World");
      after.scenes.erase(after.scenes.begin() + static_cast<std::ptrdiff_t>(*index));
    }
  }
  if (a.contains("scenes")) {
    if (!a["scenes"].is_array())
      throw tool_error("invalid_argument", "'scenes' must be an array");
    for (const json& e : a["scenes"]) {
      place_scene(tc, after, e);
      done.push_back("Place \"" + after.scenes[*after.find(e["scene"].get<std::string>())].label() + "\" in World");
    }
  }
  apply_settings(a, after); // a first scene may have set the plane
  try {
    world_from_json(world_to_json(after)); // the checks a hand-written file gets
  } catch (const std::exception& e) {
    throw tool_error("invalid_argument", e.what());
  }
  if (!(after == before) &&
      !tc.em.execute(tc.ctx,
          std::make_unique<edit_world_command>(path, before, after, done.size() == 1 ? done.front() : "Edit World")))
    throw tool_error("internal", "the world edit was refused");
  return world_json(path, after);
}

} // namespace

void register_world_tools(tool_registry& reg) {
  const json path = {{"type", "string"},
      {"description", "Resource path of the .world; default: the one the World panel shows."}};
  const json plane = {{"type", "string"}, {"enum", json::array({"Floor", "Side"})},
      {"description", "Floor: the map is the ground's (x, y), y down. Side: x and height, up is -y on the map. The "
                      "first scene added sets it."}};
  const json grid = {{"type", "number"}, {"description", "Snapping step of the World panel; fitted bounds use it."}};
  const auto pair = [](const char* text) {
    return json{{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2},
        {"description", text}};
  };

  tool_def d;
  d.name = "get_world";
  d.description =
      "A world: which scenes lie where on one map. For each scene: 'position' and 'size' of its bounds on the map, "
      "'origin' (the point of the scene's own coordinates at the bounds' top-left corner), its 'neighbours' (scenes "
      "sharing an edge, which the player can walk into) and 'overlaps'. A scene point p is at p - origin + position "
      "on the map. Also lists all 'worlds' and the 'unplaced_scenes'.";
  d.input_schema = obj_schema({{"path", path}});
  d.kind = tool_kind::query;
  d.fn = get_world;
  reg.add(std::move(d));

  d = {};
  d.name = "create_world";
  d.description = "Create an empty world asset and show it in the World panel. Fill it with edit_world. Not undoable.";
  d.input_schema = obj_schema({{"path", {{"type", "string"},
                                            {"description", "New resource path, e.g. worlds/overworld.world; default "
                                                            "worlds/new_world.world."}}},
      {"plane", plane}, {"grid", grid}});
  d.kind = tool_kind::editor;
  d.fn = create_world_tool;
  reg.add(std::move(d));

  d = {};
  d.name = "edit_world";
  d.description =
      "Add, move, resize or remove scenes of a world, or change its settings; written to the .world at once. A scene "
      "not in the world yet is added: right of the others and sized to its content unless 'position' and 'size' say "
      "otherwise. For one already in it, only the given fields change. Scenes the player walks between must share an "
      "edge (see 'neighbours' in the result). One undo step.";
  const json entry = obj_schema(
      {{"scene", {{"type", "string"}, {"description", "Resource path of the .scene."}}},
          {"position", pair("Top-left corner of the bounds on the map.")}, {"size", pair("Width and height.")},
          {"origin", pair("The scene's own point at that corner. Default for a new scene: its content's corner.")},
          {"fit", {{"type", "boolean"},
                      {"description", "Size the bounds to the scene's content (default for a new scene without 'size')."}}},
          {"name", {{"type", "string"}, {"description", "Label on the map; default the file name."}}}},
      {"scene"});
  d.input_schema = obj_schema({{"path", path}, {"scenes", {{"type", "array"}, {"items", entry}}},
      {"remove", {{"type", "array"}, {"items", {{"type", "string"}}},
                     {"description", "Scenes to take off the map; their files stay."}}},
      {"plane", plane}, {"grid", grid},
      {"label", {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}}}});
  d.kind = tool_kind::edit;
  d.default_label = "Edit world";
  d.fn = edit_world;
  reg.add(std::move(d));
}

} // namespace bdg::genie::mcp
