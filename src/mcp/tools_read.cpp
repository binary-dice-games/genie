// MIT License © 2026 Binary Dice Games
/// @file tools_read.cpp
/// @brief The read-only MCP tools (spec/22_mcp_server/DESIGN.md section 5.2).
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_file.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/editor/scene_preview.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/editor/building_tools.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

json obj_schema(json props = json::object(), std::vector<std::string> required = {}) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

const json kObjectAddr = {
    {"description", "Object id (integer) or {\"scene\": name, \"id\": n}."},
    {"oneOf", json::array({json{{"type", "integer"}}, json{{"type", "object"}}})}};

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

const char* play_state_name(editor_manager::play_state s) {
  switch (s) {
  case editor_manager::play_state::playing:
    return "playing";
  case editor_manager::play_state::paused:
    return "paused";
  default:
    return "editing";
  }
}

json get_editor_state(tool_context& tc, const json&) {
  json sel = json::array();
  for (const auto& ref : tc.em.selected_objects())
    if (auto* obj = resolve_object(tc.ctx, ref))
      sel.push_back({{"scene", key_name(ref.scene_name)},
                     {"id", ref.object_id.id},
                     {"name", obj->get_as<std::string>("name"_key, std::string{})}});
  std::string active;
  try {
    active = key_name(resolve_scene(tc, json::object()).key);
  } catch (const tool_error&) {
  }
  return {{"play_state", play_state_name(tc.em.current_play_state(tc.ctx))},
          {"active_scene", active},
          {"scenes", scene_names(tc)},
          {"selection", sel},
          {"selection_revision", tc.em.selection_revision()},
          {"revision", tc.em.revision()},
          {"undo_depth", tc.em.undo_depth()},
          {"redo_depth", tc.em.redo_depth()},
          {"undo_label", tc.em.undo_description()},
          {"redo_label", tc.em.redo_description()},
          {"editor_ui_attached", tc.em.ui_attached()}};
}

struct hierarchy_limits {
  int max_depth;
  size_t limit;
  bool components;
  bool info = true;
  size_t emitted = 0;
  bool truncated = false;
};

json object_node(tool_context& tc, scene_handle& sc, object& obj, int depth, hierarchy_limits& lim) {
  object_ref ref{sc.key, obj.id()};
  ++lim.emitted;
  json n = {{"id", ref.object_id.id},
            {"name", obj.get_as<std::string>("name"_key, std::string{})},
            {"class", key_name(class_of(obj))}};
  if (!obj.visible())
    n["visible"] = false;
  if (lim.info) {
    json info = object_info_summary(obj, false);
    if (!info.is_null())
      n["info"] = std::move(info);
  }
  if (lim.components) {
    json comps = json::array();
    for_each_component_of(obj, [&](key_t k, component&) { comps.push_back(key_name(k)); });
    n["components"] = comps;
  }
  json kids = json::array();
  size_t child_count = 0;
  for_each_child_of(obj, [&](key_t, object&) { ++child_count; });
  if (depth >= lim.max_depth) {
    if (child_count) {
      n["child_count"] = child_count;
      lim.truncated = true;
    }
    return n;
  }
  for_each_child_of(obj, [&](key_t, object& c) {
    if (lim.emitted >= lim.limit) {
      lim.truncated = true;
      return;
    }
    kids.push_back(object_node(tc, sc, c, depth + 1, lim));
  });
  if (!kids.empty())
    n["children"] = kids;
  return n;
}

json get_scene_hierarchy(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  hierarchy_limits lim{a.value("depth", 8), a.value("limit", size_t{500}), a.value("include_components", true), a.value("include_info", true)};
  json out = {{"scene", key_name(sc.key)}};
  if (a.contains("root")) {
    auto ref = parse_object_ref(tc, a["root"], sc);
    out["root"] = object_node(tc, sc, require_object(tc, ref), 0, lim);
  } else {
    if (lim.info)
      if (json info = text_info_summary(*sc.sc); !info.is_null())
        out["info"] = std::move(info);
    json layers = json::array();
    sc.sc->for_each_layer_ordered([&](key_t lk, layer& lyr) {
      if (auto* sk = dynamic_cast<sketch_layer*>(&lyr)) {
        // Sketch layers hold drawn elements, not objects: summarize them;
        // read the content with get_sketch (spec/32_sketch_layer DESIGN 8).
        layers.push_back({{"layer", layer_display_name(lyr, lk)}, {"kind", "sketch"}, {"visible", lyr.visible()},
            {"locked", lyr.locked()}, {"element_count", sk->element_count()},
            {"description", sk->get_as<std::string>("description"_key, std::string{})}, {"objects", json::array()}});
        return;
      }
      json objs = json::array();
      for_each_layer_object(lyr, [&](key_t, object& o) {
        if (lim.emitted >= lim.limit) {
          lim.truncated = true;
          return;
        }
        objs.push_back(object_node(tc, sc, o, 0, lim));
      });
      json entry = {{"layer", layer_display_name(lyr, lk)}, {"visible", lyr.visible()}, {"objects", objs}};
      if (lim.info)
        if (json info = text_info_summary(lyr); !info.is_null())
          entry["info"] = std::move(info);
      layers.push_back(std::move(entry));
    });
    out["layers"] = layers;
  }
  out["truncated"] = lim.truncated;
  out["object_count"] = lim.emitted;
  return out;
}

json get_object(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a.contains("object") && a["object"].is_object() ? a["object"] : a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  object& obj = require_object(tc, ref);
  json out = object_brief(tc, ref, obj);
  out["scene"] = key_name(ref.scene_name);
  if (auto loc = locate_object(tc.ctx, ref)) {
    out["layer"] = layer_name(tc, ref.scene_name, loc->layer_key);
    if (loc->parent_object)
      out["parent"] = loc->parent_object->object_id.id;
  }
  // Hidden fields of the Inspector's header row, but what one asks first.
  out["visible"] = obj.visible();
  out["visible_in_tree"] = visible_in_tree(obj);
  out["fields"] = fields_to_json(obj, class_of(obj), a.value("include_hidden", false));
  json comps = json::object();
  for_each_component_of(obj, [&](key_t k, component& c) {
    comps[key_name(k)] = fields_to_json(c, class_of(c), a.value("include_hidden", false));
  });
  out["components"] = comps;
  json kids = json::array();
  for_each_child_of(obj, [&](key_t, object& c) {
    kids.push_back({{"id", c.id().id}, {"name", c.get_as<std::string>("name"_key, std::string{})}});
  });
  out["children"] = kids;
  // Not a field: whether the panel shows now (a script opens and closes it).
  if (auto* panel = dynamic_cast<ui_panel_component*>(obj.find_component(key_t{"UiPanelComponent"})))
    out["panel_open"] = panel->is_open();
  out["prefab"] = prefab_info(obj);
  out["info"] = object_info_summary(obj, true);
  return out;
}

json find_objects(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  const std::string name = lower(a.value("name", std::string{}));
  const std::string want_tag = lower(a.value("tag", std::string{}));
  const std::string want_role = lower(a.value("role", std::string{}));
  std::optional<key_t> klass, comp;
  if (a.contains("class"))
    klass = require_class(a["class"].get<std::string>());
  if (a.contains("component"))
    comp = require_class(a["component"].get<std::string>());
  const size_t limit = a.value("limit", size_t{100});
  json found = json::array();
  bool truncated = false;
  std::function<void(object&)> visit = [&](object& o) {
    bool ok = true;
    if (!name.empty() && lower(o.get_as<std::string>("name"_key, std::string{})).find(name) == std::string::npos)
      ok = false;
    if (ok && (!want_tag.empty() || !want_role.empty() || a.contains("has_info"))) {
      json info = object_info_summary(o, true);
      const bool has = !info.is_null();
      if (a.contains("has_info") && a["has_info"].is_boolean() && a["has_info"].get<bool>() != has)
        ok = false;
      if (ok && !want_tag.empty()) {
        ok = false;
        if (has)
          for (const auto& t : info["tags"])
            if (lower(t.get<std::string>()) == want_tag)
              ok = true;
      }
      if (ok && !want_role.empty())
        ok = has && lower(info["role"].get<std::string>()) == want_role;
    }
    if (ok && klass && !class_descends_from(class_of(o), *klass))
      ok = false;
    if (ok && comp) {
      bool has = false;
      for_each_component_of(o, [&](key_t k, component&) { has = has || k == *comp; });
      ok = has;
    }
    if (ok) {
      if (found.size() >= limit) {
        truncated = true;
        return;
      }
      object_ref ref{sc.key, o.id()};
      found.push_back(object_brief(tc, ref, o));
    }
    for_each_child_of(o, [&](key_t, object& c) { visit(c); });
  };
  sc.sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    for_each_layer_object(lyr, [&](key_t, object& o) { visit(o); });
  });
  return {{"objects", found}, {"truncated", truncated}};
}

json list_classes(tool_context&, const json& a) {
  const std::string kind = a.value("kind", std::string{"component"});
  key_t base{kind == "object" ? "Object" : kind == "asset" ? "Asset" : "Component"};
  if (kind != "object" && kind != "asset" && kind != "component")
    throw tool_error("invalid_argument", "kind must be object, component or asset");
  const std::string cat = lower(a.value("category", std::string{}));
  json out = json::array();
  std::vector<key_t> keys;
  {
    auto lp = dynamic::getRegistry().rlock();
    auto ns = lp->find(key_t{"genie"});
    if (ns != lp->end())
      for (const auto& [k, proto] : ns->second)
        keys.push_back(k);
  }
  std::sort(keys.begin(), keys.end(), [](key_t x, key_t y) { return key_name(x) < key_name(y); });
  for (key_t k : keys) {
    if (k == base || !class_descends_from(k, base))
      continue;
    auto proto = find_prototype(key_t{"genie"}, k);
    json e = {{"class", key_name(k)}};
    const field& cf = (*proto)[dynamic::CLASS];
    if (const auto* dn = cf.findAttribute<DisplayName>())
      e["display_name"] = dn->name();
    std::string c;
    if (const auto* ca = cf.findAttribute<Category>()) {
      c = ca->name();
      e["category"] = c;
    }
    if (!cat.empty() && lower(c) != cat)
      continue;
    if (const auto* d = cf.findAttribute<Description>())
      e["description"] = d->text();
    out.push_back(std::move(e));
  }
  return {{"kind", kind}, {"classes", out}};
}

json describe_class_tool(tool_context&, const json& a) {
  auto k = require_class(require_string(a, "class"));
  return describe_class(k, a.value("include_hidden", false));
}

bool has_suffix(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string asset_type_of(const std::string& ext) {
  if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "tga")
    return "texture";
  if (ext == "atlas")
    return "atlas";
  if (ext == "ttf" || ext == "otf")
    return "font";
  if (ext == "wav" || ext == "mp3" || ext == "ogg" || ext == "flac")
    return "sound";
  if (ext == "ogv")
    return "video";
  if (ext == "scene")
    return "scene";
  if (ext == "world")
    return "world";
  if (ext == "json" || ext == "yaml" || ext == "yml")
    return "data";
  if (ext == "spv" || ext == "glsl" || ext == "frag" || ext == "shader")
    return "shader";
  if (ext == "postfx")
    return "post_effect";
  return "file";
}

/// @brief Atlas manifest summary: image names and animation names (image
///        names minus a trailing "_NN" frame number, deduplicated).
json read_atlas(const std::filesystem::path& file) {
  json out = {{"images", json::array()}, {"animations", json::array()}};
  baked::atlas_data manifest;
  try {
    const auto bytes = baked::read_file(file);
    manifest = baked::decode_atlas(bytes.data(), bytes.size());
  } catch (const std::exception&) {
    return out;
  }
  std::set<std::string> anims;
  for (const auto& image : manifest.images) {
    const std::string& name = image.name;
    if (name.empty())
      continue;
    out["images"].push_back(name);
    auto us = name.rfind('_');
    if (us != std::string::npos && us + 1 < name.size() &&
        std::all_of(name.begin() + us + 1, name.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
      anims.insert(name.substr(0, us));
  }
  for (const auto& a : anims)
    out["animations"].push_back(a);
  return out;
}

json list_assets(tool_context& tc, const json& a) {
  const std::string folder = a.value("folder", std::string{});
  const std::string type = a.value("type", std::string{});
  const std::string search = lower(a.value("search", std::string{}));
  const size_t limit = a.value("limit", size_t{200});
  std::vector<std::string> want_tags;
  if (a.contains("tags") && a["tags"].is_array())
    for (const auto& t : a["tags"])
      if (t.is_string())
        want_tags.push_back(lower(t.get<std::string>()));
  namespace fs = std::filesystem;
  fs::path root = tc.ctx.resource_dir;
  fs::path start = root;
  if (!folder.empty()) {
    start = (root / folder).lexically_normal();
    auto rel = start.lexically_relative(root.lexically_normal());
    if (rel.empty() || *rel.begin() == "..")
      throw tool_error("invalid_argument", "folder must stay inside the resource directory");
  }
  json items = json::array();
  bool truncated = false;
  std::error_code ec;
  auto it = fs::recursive_directory_iterator(start, fs::directory_options::skip_permission_denied, ec);
  for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec))
      continue;
    std::string rel = fs::relative(it->path(), root, ec).generic_string();
    if (rel == "res" || rel.rfind("res/", 0) == 0 || rel.rfind("genie/", 0) == 0 || has_suffix(rel, ".thumbnail.png") ||
        is_scene_preview_file(rel))
      continue;
    if (rel.find(".thumbnails/") != std::string::npos)
      continue;
    if (rel.find(".albedo.") != std::string::npos || rel.find(".normal.") != std::string::npos ||
        rel.find(".depth.") != std::string::npos)
      continue; // packed atlas pages
    std::string ext = lower(it->path().extension().string());
    if (!ext.empty())
      ext.erase(0, 1);
    std::string t = asset_type_of(ext);
    if (!type.empty() && t != type)
      continue;
    json entry = {{"path", rel}, {"type", t}};
    if (t == "atlas")
      entry.update(read_atlas(it->path()));
    // Agent metadata (spec/31): the asset's own info, and the described/tag filters.
    {
      json info = asset_info_summary(tc, rel);
      const bool described = !info.is_null();
      if (a.contains("described") && a["described"].is_boolean() && a["described"].get<bool>() != described)
        continue;
      if (!want_tags.empty()) {
        bool all = described;
        for (const auto& wt : want_tags)
          if (all) {
            bool hit = false;
            for (const auto& t2 : info["tags"])
              hit = hit || metadata_tag_matches(t2.get<std::string>(), wt);
            all = hit;
          }
        if (!all)
          continue;
      }
      if (described)
        entry["info"] = std::move(info);
    }
    if (!search.empty() && lower(entry.dump()).find(search) == std::string::npos)
      continue;
    if (items.size() >= limit) {
      truncated = true;
      break;
    }
    items.push_back(std::move(entry));
  }
  json out = {{"assets", items}, {"truncated", truncated}};
  if (!folder.empty()) {
    json fi = folder_info_summary(tc, folder);
    if (!fi.is_null())
      out["folder_info"] = std::move(fi);
  }
  return out;
}

/// @brief The directions building @p group has pictures for, by view.
json building_pictures_json(tool_context& tc, const tileset_asset& tileset, const tile_group& group) {
  json out = json::object();
  const auto atlas = std::dynamic_pointer_cast<atlas_asset>(
      tc.ctx.asset_manager->load_sync(tileset.definition().atlas, "AtlasAsset"_key));
  if (!atlas || atlas->state() != "loaded"_key)
    return out;
  constexpr std::pair<const char*, view_pitch> kViews[] = {
      {"isometric", view_pitch::isometric}, {"top", view_pitch::top}, {"side", view_pitch::side}};
  for (const auto& [name, pitch] : kViews)
    if (const auto drawn = drawn_directions(tileset, *atlas, group, pitch); !drawn.empty())
      out[name] = drawn;
  return out;
}

json get_asset(tool_context& tc, const json& a) {
  if (!tc.ctx.asset_manager)
    throw tool_error("not_supported", "no asset manager");
  std::string path = require_string(a, "path");
  std::string klass_name = require_string(a, "class");
  auto klass = require_class(klass_name, key_t{"Asset"});
  asset_ptr as = tc.ctx.asset_manager->find(path, klass);
  if (!as || as->state() != "loaded"_key) {
    // Nothing uses it yet: load it now.
    const bool cached = static_cast<bool>(as);
    try {
      as = tc.ctx.asset_manager->load_sync(path, klass);
    } catch (const std::runtime_error& e) {
      throw tool_error("invalid_argument", e.what());
    }
    if (as->state() != "loaded"_key) {
      if (!cached) // do not leave a failed entry behind for a mistyped path
        tc.ctx.asset_manager->unload(path, klass);
      throw tool_error("not_found", "asset '" + path + "' could not be loaded as " + klass_name,
                       "list_assets shows the project's assets; get_log says why loading failed");
    }
  }
  json out = {{"path", path}, {"class", key_name(class_of(*as))}, {"fields", fields_to_json(*as, class_of(*as), true)}};
  // A tileset's groups and tiles are nested data: list what paint_tiles needs.
  if (auto* tileset = dynamic_cast<tileset_asset*>(as.get())) {
    json groups = json::array();
    for (const auto& g : tileset->definition().groups) {
      const bool stamp = g.kind == tile_group_kind::Stamp;
      json group = {{"id", g.id}, {"name", g.name},
          {"kind", stamp ? "stamp" : g.kind == tile_group_kind::Terrain ? "terrain" : "building"}};
      if (stamp)
        group["size"] = g.size;
      if (g.kind == tile_group_kind::Building) {
        group["box"] = g.box;
        group["variants"] = g.variants.size();
        group["pictures"] = building_pictures_json(tc, *tileset, g);
      }
      groups.push_back(std::move(group));
    }
    out["groups"] = std::move(groups);
    json tiles = json::array();
    for (const auto& t : tileset->definition().tiles) {
      json tile = {{"id", t.id}, {"name", t.image.empty() ? t.animation : t.image}};
      if (t.group != 0)
        tile["group"] = t.group;
      tiles.push_back(std::move(tile));
    }
    out["tiles"] = std::move(tiles);
  }
  if (json info = asset_info_summary(tc, path); !info.is_null())
    out["info"] = std::move(info);
  return out;
}

json get_undo_history(tool_context& tc, const json& a) {
  const size_t limit = a.value("limit", size_t{50});
  const bool include_children = a.value("include_children", false);
  const history_snapshot h = tc.em.history(limit);
  json entries = json::array();
  for (size_t i = 0; i < h.entries.size(); ++i) {
    const history_entry& e = h.entries[i];
    const size_t index = h.first_index + i;
    json entry = {{"index", index},
                  {"label", e.label},
                  {"kind", history_kind_name(e.kind)},
                  {"applied", index < h.position},
                  {"child_count", e.child_count}};
    if (include_children && e.child_count)
      entry["children"] = e.children;
    entries.push_back(std::move(entry));
  }
  json points = json::array();
  for (const auto& p : h.save_points)
    points.push_back(save_point_json(p));
  return {{"revision", tc.em.revision()},
          {"serial", h.serial},
          {"position", h.position},
          {"first_index", h.first_index},
          {"total", h.total},
          {"in_group", h.in_group},
          {"entries", std::move(entries)},
          {"save_points", std::move(points)},
          {"undo", tc.em.undo_descriptions(limit)},
          {"redo", tc.em.redo_descriptions(limit)}};
}

json get_log(tool_context&, const json& a) {
  const size_t limit = a.value("limit", size_t{50});
  const std::string comp = a.value("component", std::string{});
  const std::string lvl = a.value("min_level", std::string{"info"});
  log_filter filter;
  filter.min_level = lvl == "debug" ? log_level::debug
                     : lvl == "warning" ? log_level::warning
                     : lvl == "error" ? log_level::error
                                      : log_level::info;
  filter.component = comp;
  json out = json::array();
  auto entries = log_snapshot(filter, limit);
  for (auto it = entries.rbegin(); it != entries.rend(); ++it)
    out.push_back({{"level", log_level_name(it->level)}, {"component", it->component}, {"message", it->message}});
  return {{"entries", out}};
}

} // namespace

void register_read_tools(tool_registry& reg) {
  auto q = [&](std::string name, std::string desc, json schema, tool_fn fn) {
    tool_def d;
    d.name = std::move(name);
    d.description = std::move(desc);
    d.input_schema = std::move(schema);
    d.kind = tool_kind::query;
    d.fn = std::move(fn);
    reg.add(std::move(d));
  };
  const json scene_prop = {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}};

  q("get_editor_state",
    "Current editor state: play state, active scene, loaded scenes, selection, undo/redo labels and the "
    "revision counter. Call this first.",
    obj_schema(),
    get_editor_state);
  q("get_scene_hierarchy",
    "The layer/object tree of a scene (ids, names, classes, component class names). Bounded by depth and limit.",
    obj_schema({{"scene", scene_prop},
                {"root", kObjectAddr},
                {"depth", {{"type", "integer"}, {"description", "Max nesting depth (default 8)."}}},
                {"limit", {{"type", "integer"}, {"description", "Max objects returned (default 500)."}}},
                {"include_components", {{"type", "boolean"}}},
                {"include_info", {{"type", "boolean"}, {"description", "Add the authored info of the scene, its layers and objects (default true)."}}}}),
    get_scene_hierarchy);
  q("get_object",
    "One object: class, own fields, every component with all field values, parent, layer and children.",
    obj_schema({{"object", kObjectAddr}, {"scene", scene_prop}, {"include_hidden", {{"type", "boolean"}}}}, {"object"}),
    get_object);
  q("find_objects",
    "Find objects by name substring, class and/or attached component class.",
    obj_schema({{"scene", scene_prop},
                {"name", {{"type", "string"}}},
                {"class", {{"type", "string"}}},
                {"component", {{"type", "string"}}},
                {"tag", {{"type", "string"}, {"description", "Agent-info tag (also matches the object's gameplay tags)."}}},
                {"role", {{"type", "string"}}},
                {"has_info", {{"type", "boolean"}}},
                {"limit", {{"type", "integer"}}}}),
    find_objects);
  q("list_classes",
    "Registered classes of a kind (object, component or asset) with display name, category and description.",
    obj_schema({{"kind", {{"type", "string"}, {"enum", json::array({"object", "component", "asset"})}}},
                {"category", {{"type", "string"}}}}),
    list_classes);
  q("describe_class",
    "A class's fields (type, default, range, enum values, asset-reference hint, units) and methods. Call it "
    "before setting a class's fields.",
    obj_schema({{"class", {{"type", "string"}, {"description", "Class name or display name."}}},
                {"include_hidden", {{"type", "boolean"}}}},
               {"class"}),
    describe_class_tool);
  q("list_assets",
    "Asset files available to the session (textures, atlases with their image and animation names, fonts, sounds, "
    "...). Atlas images are referenced as \"<atlas path>#<image name>\".",
    obj_schema({{"folder", {{"type", "string"}}},
                {"type", {{"type", "string"}, {"description", "texture, atlas, font, sound, video, scene, shader, data"}}},
                {"search", {{"type", "string"}}},
                {"tags", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Only assets with all of these tags (theme:* prefix)."}}},
                {"described", {{"type", "boolean"}, {"description", "false lists what still needs a description."}}},
                {"limit", {{"type", "integer"}}}}),
    list_assets);
  q("get_asset",
    "An asset's fields (loaded if needed), e.g. a tileset (class TilesetAsset), a shader (class ShaderAsset) or an atlas (class AtlasAsset).",
    obj_schema({{"path", {{"type", "string"}}}, {"class", {{"type", "string"}, {"description", "Asset class, e.g. AtlasAsset."}}}},
               {"path", "class"}),
    get_asset);
  q("get_undo_history",
    "The undo/redo history as the editor's History panel shows it: entries oldest first with index, label, "
    "kind and whether each is applied; the current position (entries [0, position) are applied); save points "
    "(a position written to a file, e.g. by Save or Save As); and the serial to pass to jump_to_history / "
    "collapse_history. Also the undo/redo label lists, newest first. Agent actions are prefixed \"AI:\".",
    obj_schema({{"limit", {{"type", "integer"}, {"description", "Most entries around the position (default 50)."}}},
                {"include_children", {{"type", "boolean"}, {"description", "Child labels of grouped entries."}}}}),
    get_undo_history);
  q("get_log",
    "Recent engine log entries (newest first), e.g. to find out why an asset failed to load.",
    obj_schema({{"min_level", {{"type", "string"}, {"enum", json::array({"debug", "info", "warning", "error"})}}},
                {"component", {{"type", "string"}}},
                {"limit", {{"type", "integer"}}}}),
    get_log);
  register_sketch_tools(reg);
  register_metadata_tools(reg);
  register_postfx_tools(reg);
  register_package_tools(reg);
  register_perf_tools(reg);
  register_screenshot_tools(reg);
  register_input_tools(reg);
  register_string_tools(reg);
  register_world_tools(reg);
}

} // namespace bdg::genie::mcp
