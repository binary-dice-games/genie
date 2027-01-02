// MIT License © 2026 Binary Dice Games
/// @file tools_write.cpp
/// @brief The editing and editor-state MCP tools. Every scene or asset change
///        is an `editor_command` run inside the command group
///        `tool_registry::invoke()` opens, so one call is one undo step
///        (spec/22_mcp_server/DESIGN.md sections 4 and 5.2).
#include "src/editor/animation_session.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/server/scene_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <set>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

constexpr float kPi = 3.14159265358979f;

json obj_schema(json props = json::object(), std::vector<std::string> required = {}) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

const json kObjectAddr = {
    {"description", "Object id (integer) or {\"scene\": name, \"id\": n}."},
    {"oneOf", json::array({json{{"type", "integer"}}, json{{"type", "object"}}})}};
const json kSceneProp = {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}};
const json kFieldsProp = {{"type", "object"},
                          {"description", "Map of field name to value. Use describe_class for names, types, ranges. A \"list\" or \"dict\" field "
                              "takes a whole array or object, or one value by path: {\"slots.0.params.speed\": 2.5}. "
                              "\"<field>_binding\" on a Game UI component binds a field to a source: "
                              "{\"value_binding\": \"{{settings:audio.music_volume}}\"} (\"\" unbinds)."}};
const json kVec2 = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}};
/// A position: [x, y] keeps the height (z), [x, y, z] sets it.
const json kPosition = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 3}};

key_t new_key() {
  return rmi::shared::generate_id();
}

/// @brief Run @p cmd through the editor (inside the open group).
template <typename Cmd>
Cmd* run(tool_context& tc, std::unique_ptr<Cmd> cmd) {
  Cmd* raw = cmd.get();
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  return raw;
}

// ── Field and transform writes ───────────────────────────────────────────────

/// @brief Set @p fields on @p ref's object (or on its @p comp component), one
///        `set_field_command` per field.
void apply_fields(tool_context& tc, const object_ref& ref, std::optional<key_t> comp, const json& fields) {
  if (!fields.is_object())
    throw tool_error("invalid_argument", "'fields' must be an object");
  object& obj = require_object(tc, ref);
  dynamic* target = &obj;
  if (comp) {
    target = obj.find_component(*comp);
    if (!target)
      throw tool_error("not_found", "object has no " + key_name(*comp), "add it with add_component");
  }
  const auto reflected = reflect_class(class_of(*target), true);
  for (const auto& [path, value] : fields.items()) {
    const std::string name = path.substr(0, path.find('.')); // "slots.0.enabled" -> "slots"
    const reflected_field* rf = nullptr;
    for (const auto& f : reflected)
      if (key_name(f.key) == name)
        rf = &f;
    if (dynamic binding; !rf && comp && json_to_binding_wrapper(reflected, name, value, binding)) {
      run(tc, std::make_unique<set_field_command>(ref, key_t{name}, std::move(binding), comp));
      continue;
    }
    if (!rf)
      throw tool_error("unknown_field", "no field '" + name + "' on " + key_name(class_of(*target)), suggest_fields(reflect_class(class_of(*target)), name));
    if (name == "id" || name == "components" || name == "children" || name == "objects" || name == "layers")
      throw tool_error("invalid_argument", "field '" + name + "' is structural; use the dedicated tools");
    dynamic wrapper;
    if (path != name)
      json_to_nested_wrapper(*rf, path, target->findField(rf->key), value, wrapper);
    else
      json_to_field_wrapper(tc.ctx, rf->key, name, *rf->proto, value, wrapper);
    run(tc, std::make_unique<set_field_command>(ref, rf->key, std::move(wrapper), comp));
  }
}

const key_t kPose{"PoseComponent"};

/// @brief Move/rotate/scale through `PoseComponent`'s own setters (they mark
///        the layer's quad-tree dirty and are undone with the old values).
void apply_transform(tool_context& tc, const object_ref& ref, const json& t) {
  if (!t.is_object())
    throw tool_error("invalid_argument", "'transform' must be an object");
  object& obj = require_object(tc, ref);
  if (!obj.find_component(kPose))
    run(tc, std::make_unique<add_component_command>(ref, kPose));
  component* pose = require_object(tc, ref).find_component(kPose);
  if (!pose)
    throw tool_error("internal", "object has no pose component");
  auto vec2_of = [&](const char* field, const json& v, float dx, float dy) {
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number())
      throw tool_error("invalid_argument", std::string("'") + field + (std::string(field) == "position" ? "' must be [x, y] or [x, y, z]" : "' must be [x, y]"));
    (void)dx;
    (void)dy;
    return std::pair<float, float>{v[0].get<float>(), v[1].get<float>()};
  };
  auto old_vec = [&](const char* name) {
    const auto* f = pose->findField<std::vector<float>>(key_t{name});
    return (f && f->size() >= 2) ? std::pair<float, float>{(*f)[0], (*f)[1]} : std::pair<float, float>{0.0f, 0.0f};
  };
  auto xy = [](std::pair<float, float> p) {
    dynamic d;
    d["x"_key] = p.first;
    d["y"_key] = p.second;
    return d;
  };
  if (t.contains("position")) {
    // [x, y] keeps the height; [x, y, z] sets it too.
    const json& v = t["position"];
    const bool with_z = v.is_array() && v.size() == 3 && v[2].is_number();
    auto n = vec2_of("position", with_z ? json::array({v[0], v[1]}) : v, 0, 0);
    auto* pc = dynamic_cast<genie::pose_component*>(pose);
    const float old_z = pc ? pc->z() : 0.0f;
    dynamic now = xy(n), before = xy(old_vec("position"));
    if (with_z) {
      now["z"_key] = v[2].get<float>();
      before["z"_key] = old_z;
    }
    run(tc, std::make_unique<call_method_command>(ref, "set_position"_key, std::move(now), "set_position"_key, std::move(before), kPose));
  }
  if (t.contains("scale")) {
    auto n = vec2_of("scale", t["scale"], 1, 1);
    auto o = old_vec("scale");
    run(tc, std::make_unique<call_method_command>(ref, "set_scale"_key, xy(n), "set_scale"_key, xy(o), kPose));
  }
  if (t.contains("rotation_degrees") || t.contains("rotation_radians")) {
    float radians = t.contains("rotation_radians") ? t["rotation_radians"].get<float>()
                                                    : t["rotation_degrees"].get<float>() * kPi / 180.0f;
    float old = pose->get_as<float>("rotation"_key, 0.0f);
    dynamic np, op;
    np["radians"_key] = radians;
    op["radians"_key] = old;
    run(tc, std::make_unique<call_method_command>(ref, "set_rotation"_key, std::move(np), "set_rotation"_key, std::move(op), kPose));
  }
}

key_t layer_key_for(tool_context& tc, scene_handle& sc, const json& a) {
  const std::string name = a.value("layer", std::string{});
  if (name.empty()) {
    std::optional<key_t> first;
    sc.sc->for_each_layer_ordered([&](key_t k, layer& l) {
      if (!first && !dynamic_cast<sketch_layer*>(&l))
        first = k; // the default target is the first game layer, never a sketch
    });
    if (!first)
      throw tool_error("not_found", "scene has no layers");
    return *first;
  }
  auto k = find_layer_key(*sc.sc, name);
  if (k)
    sc.sc->for_each_layer_ordered([&](key_t lk, layer& l) {
      if (lk == *k)
        require_not_sketch(l);
    });
  if (!k) {
    std::vector<std::string> names;
    sc.sc->for_each_layer_ordered([&](key_t lk, layer& l) { names.push_back(layer_display_name(l, lk)); });
    throw tool_error("not_found", "no layer '" + name + "'", "layers: " + json(names).dump());
  }
  return *k;
}

void add_components(tool_context& tc, const object_ref& ref, const json& comps) {
  if (!comps.is_array())
    throw tool_error("invalid_argument", "'components' must be an array of {class, fields}");
  for (const auto& c : comps) {
    if (!c.is_object() || !c.contains("class"))
      throw tool_error("invalid_argument", "each component needs a 'class'");
    key_t klass = require_class(c["class"].get<std::string>(), key_t{"Component"});
    if (!require_object(tc, ref).find_component(klass))
      run(tc, std::make_unique<add_component_command>(ref, klass));
    if (c.contains("fields"))
      apply_fields(tc, ref, klass, c["fields"]);
  }
}

// ── Scene and object creation ────────────────────────────────────────────────

json create_scene(tool_context& tc, const json& a) {
  const std::string name = require_string(a, "name");
  if (find_scene(tc, name).sc)
    throw tool_error("invalid_argument", "scene '" + name + "' already exists");
  std::vector<std::string> layers;
  if (a.contains("layers")) {
    if (!a["layers"].is_array())
      throw tool_error("invalid_argument", "'layers' must be an array of names");
    for (const auto& l : a["layers"])
      layers.push_back(l.get<std::string>());
  }
  run(tc, std::make_unique<create_scene_command>(name, layers));
  if (a.value("activate", true))
    tc.em.set_active_scene(make_key(name));
  if (a.contains("info"))
    apply_scene_info(tc, name, a["info"]);
  json names = json::array();
  auto h = find_scene(tc, name);
  if (h.sc)
    h.sc->for_each_layer_ordered([&](key_t k, layer&) { names.push_back(key_name(k)); });
  json out = {{"scene", name}, {"layers", names}};
  if (!a.contains("info"))
    out["missing_info"] = "describe what this scene is for with set_info {target: {scene}}";
  return out;
}

json create_object(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  const std::string name = require_string(a, "name");
  key_t klass = a.contains("class") ? require_class(a["class"].get<std::string>(), key_t{"Object"}) : key_t{"Object"};
  std::optional<object_ref> parent;
  key_t layer_key;
  if (a.contains("parent")) {
    parent = parse_object_ref(tc, a["parent"], sc);
    layer_key = locate_object(tc.ctx, *parent)->layer_key;
  } else {
    layer_key = layer_key_for(tc, sc, a);
  }
  auto* cmd = run(tc, std::make_unique<create_object_command>(sc.key, layer_key, parent, new_key(), name, klass));
  object_ref ref{sc.key, cmd->created_id()};
  if (!resolve_object(tc.ctx, ref))
    throw tool_error("internal", "the object was not created");
  if (a.contains("components"))
    add_components(tc, ref, a["components"]);
  if (a.contains("fields"))
    apply_fields(tc, ref, std::nullopt, a["fields"]);
  if (a.contains("transform"))
    apply_transform(tc, ref, a["transform"]);
  if (a.contains("info"))
    apply_object_info(tc, ref, a["info"]);
  if (a.value("select", false))
    tc.em.select(ref);
  json out = object_brief(tc, ref, require_object(tc, ref));
  if (!a.contains("info"))
    out["missing_info"] = "describe what this object is for with set_info {target: {object: id}}";
  return out;
}

// ── Editing existing objects ─────────────────────────────────────────────────

json set_fields(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object") || !a.contains("fields"))
    throw tool_error("invalid_argument", "'object' and 'fields' are required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  std::optional<key_t> comp;
  if (a.contains("component"))
    comp = require_class(a["component"].get<std::string>(), key_t{"Component"});
  apply_fields(tc, ref, comp, a["fields"]);
  return {{"id", ref.object_id.id}};
}

json set_transform(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  if (a.value("space", std::string{"local"}) != "local")
    throw tool_error("not_supported", "only local-space transforms are supported");
  auto ref = parse_object_ref(tc, a["object"], sc);
  apply_transform(tc, ref, a);
  return {{"id", ref.object_id.id}};
}

json add_component(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  json one = json::array({json{{"class", require_string(a, "class")}}});
  if (a.contains("fields"))
    one[0]["fields"] = a["fields"];
  add_components(tc, ref, one);
  return {{"id", ref.object_id.id}};
}

json remove_component(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  key_t klass = require_class(require_string(a, "class"), key_t{"Component"});
  if (!require_object(tc, ref).find_component(klass))
    throw tool_error("not_found", "object has no " + key_name(klass));
  run(tc, std::make_unique<remove_component_command>(ref, klass));
  return {{"id", ref.object_id.id}};
}

json duplicate_object(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  const int copies = a.value("copies", 1);
  if (copies < 1 || copies > 1000)
    throw tool_error("out_of_range", "'copies' must be between 1 and 1000");
  auto loc = locate_object(tc.ctx, ref);
  if (!loc)
    throw tool_error("not_found", "object is not in the scene");
  std::pair<float, float> base{0.0f, 0.0f}, off{0.0f, 0.0f};
  const bool has_off = a.contains("offset");
  if (has_off) {
    if (!a["offset"].is_array() || a["offset"].size() != 2)
      throw tool_error("invalid_argument", "'offset' must be [dx, dy]");
    off = {a["offset"][0].get<float>(), a["offset"][1].get<float>()};
    if (auto* pose = require_object(tc, ref).find_component(kPose))
      if (const auto* p = pose->findField<std::vector<float>>("position"_key); p && p->size() >= 2)
        base = {(*p)[0], (*p)[1]};
  }
  const std::string pattern = a.value("name_pattern", std::string{});
  json ids = json::array();
  for (int i = 1; i <= copies; ++i) {
    auto* cmd = run(tc, std::make_unique<duplicate_object_command>(ref, *loc));
    object_ref copy{sc.key, cmd->created_id()};
    if (!resolve_object(tc.ctx, copy))
      throw tool_error("internal", "duplicate failed");
    if (has_off)
      apply_transform(tc, copy, json{{"position", json::array({base.first + off.first * i, base.second + off.second * i})}});
    if (!pattern.empty()) {
      std::string nm = pattern;
      auto pos = nm.find("{n}");
      if (pos != std::string::npos)
        nm.replace(pos, 3, std::to_string(i));
      apply_fields(tc, copy, std::nullopt, json{{"name", nm}});
    }
    ids.push_back(copy.object_id.id);
  }
  return {{"ids", ids}};
}

json reparent_object(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  auto loc = locate_object(tc.ctx, ref);
  if (!loc)
    throw tool_error("not_found", "object is not in the scene");
  if (is_locked_prefab_node(require_object(tc, ref)))
    throw tool_error("wrong_state", "the object belongs to a prefab instance and cannot be moved",
                     "unpack the instance (unpack_prefab) or edit the prefab");
  std::optional<object_ref> new_parent;
  key_t new_layer = loc->layer_key;
  if (a.contains("new_parent") && !a["new_parent"].is_null()) {
    new_parent = parse_object_ref(tc, a["new_parent"], sc);
    if (is_in_subtree(require_object(tc, ref), new_parent->object_id))
      throw tool_error("invalid_argument", "an object cannot become its own descendant's child");
    new_layer = locate_object(tc.ctx, *new_parent)->layer_key;
  } else if (a.contains("layer")) {
    new_layer = layer_key_for(tc, sc, a);
  }
  const bool same_parent = (!new_parent && !loc->parent_object && new_layer == loc->layer_key) ||
                           (new_parent && loc->parent_object && new_parent->object_id == loc->parent_object->object_id);
  if (!same_parent)
    run(tc, std::make_unique<reparent_object_command>(ref, loc->layer_key, loc->parent_object, loc->own_key, new_layer, new_parent, new_key()));
  return {{"id", ref.object_id.id}, {"moved", !same_parent}};
}

json delete_objects(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("objects") || !a["objects"].is_array())
    throw tool_error("invalid_argument", "'objects' must be an array of object addresses");
  std::vector<object_ref> refs;
  for (const auto& o : a["objects"])
    refs.push_back(parse_object_ref(tc, o, sc));
  for (const auto& r : refs)
    if (is_locked_prefab_node(require_object(tc, r)))
      throw tool_error("wrong_state", "object " + std::to_string(r.object_id.id) +
                           " belongs to a prefab instance and cannot be deleted",
                       "unpack the instance (unpack_prefab) or edit the prefab");
  // Decide up front which objects an ancestor in the list already covers:
  // once that ancestor is removed it can no longer be resolved.
  std::vector<bool> covered(refs.size(), false);
  for (size_t i = 0; i < refs.size(); ++i)
    for (size_t j = 0; j < refs.size(); ++j)
      if (i != j && !(refs[i] == refs[j]) && is_in_subtree(require_object(tc, refs[j]), refs[i].object_id))
        covered[i] = true;
  json removed = json::array();
  for (size_t i = 0; i < refs.size(); ++i) {
    if (covered[i])
      continue;
    const auto& r = refs[i];
    auto loc = locate_object(tc.ctx, r);
    if (!loc)
      continue;
    run(tc, std::make_unique<remove_object_command>(r, loc->layer_key, loc->parent_object, loc->own_key));
    removed.push_back(r.object_id.id);
  }
  return {{"removed", removed}};
}

json set_asset_fields(tool_context& tc, const json& a) {
  if (!tc.ctx.asset_manager)
    throw tool_error("not_supported", "no asset manager");
  const std::string path = require_string(a, "asset");
  key_t klass = require_class(require_string(a, "class"), key_t{"Asset"});
  if (!tc.ctx.asset_manager->find(path, klass))
    throw tool_error("not_found", "asset '" + path + "' is not loaded");
  if (!a.contains("fields") || !a["fields"].is_object())
    throw tool_error("invalid_argument", "'fields' must be an object");
  const auto reflected = reflect_class(klass, true);
  for (const auto& [name, value] : a["fields"].items()) {
    const reflected_field* rf = nullptr;
    for (const auto& f : reflected)
      if (key_name(f.key) == name)
        rf = &f;
    if (!rf)
      throw tool_error("unknown_field", "no field '" + name + "' on " + key_name(klass), suggest_fields(reflect_class(klass), name));
    dynamic w;
    json_to_field_wrapper(tc.ctx, rf->key, name, *rf->proto, value, w);
    run(tc, std::make_unique<set_asset_field_command>(klass, path, rf->key, std::move(w)));
  }
  return {{"asset", path}};
}

// ── Editor state (not undoable) ──────────────────────────────────────────────

json select_objects(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  const std::string mode = a.value("mode", std::string{"replace"});
  if (mode == "clear") {
    tc.em.clear_selection();
    return {{"selection", json::array()}};
  }
  if (!a.contains("objects") || !a["objects"].is_array())
    throw tool_error("invalid_argument", "'objects' must be an array of object addresses");
  std::vector<object_ref> refs = mode == "add" ? tc.em.selected_objects() : std::vector<object_ref>{};
  for (const auto& o : a["objects"]) {
    auto r = parse_object_ref(tc, o, sc);
    if (std::find(refs.begin(), refs.end(), r) == refs.end())
      refs.push_back(r);
  }
  tc.em.set_selection(refs);
  json out = json::array();
  for (const auto& r : refs)
    out.push_back(r.object_id.id);
  return {{"selection", out}};
}

json set_active_scene(tool_context& tc, const json& a) {
  auto sc = find_scene(tc, require_string(a, "scene"));
  if (!sc.sc)
    throw tool_error("not_found", "scene is not loaded", "loaded scenes: " + json(scene_names(tc)).dump());
  tc.em.set_active_scene(sc.key);
  return {{"active_scene", key_name(sc.key)}};
}

const std::vector<std::string> kPanels = {"layers", "hierarchy", "scene", "scene2", "scene3", "scene4", "game",
    "inspector", "tiles", "sketch", "history", "assets", "world", "animation", "navigation", "log", "performance"};

json show_panel(tool_context& tc, const json& a) {
  const std::string panel = require_string(a, "panel");
  if (std::find(kPanels.begin(), kPanels.end(), panel) == kPanels.end())
    throw tool_error("invalid_argument", "unknown panel '" + panel + "'", "panels: " + json(kPanels).dump());
  if (!tc.em.ui_attached())
    throw tool_error("not_supported", "this session has no editor window");
  tc.em.request_panel(panel);
  return {{"panel", panel}};
}

json set_scene_view(tool_context& tc, const json& a) {
  if (!tc.em.ui_attached())
    throw tool_error("not_supported", "this session has no editor window");
  const auto sc = resolve_scene(tc, json::object()); // the Scene view shows the active scene
  view_request request;
  if (a.contains("frame")) {
    if (!a["frame"].is_array() || a["frame"].empty())
      throw tool_error("invalid_argument", "'frame' must be a non-empty array of object ids");
    for (const auto& id : a["frame"]) {
      const object_ref ref = parse_object_ref(tc, id, sc);
      require_object(tc, ref);
      if (ref.scene_name.id != sc.key.id)
        throw tool_error("wrong_state", "the object is not in the shown scene", "set_active_scene first");
      request.frame.push_back(ref);
    }
  }
  if (a.contains("center")) {
    const json& c = a["center"];
    if (!c.is_array() || c.size() != 2 || !c[0].is_number() || !c[1].is_number())
      throw tool_error("invalid_argument", "'center' must be [x, y]");
    request.center = vec2{c[0].get<float>(), c[1].get<float>()};
  }
  if (a.contains("zoom")) {
    const float zoom = a["zoom"].is_number() ? a["zoom"].get<float>() : 0.0f;
    if (!(zoom >= 0.05f && zoom <= 20.0f))
      throw tool_error("out_of_range", "'zoom' must be between 0.05 and 20");
    request.zoom = zoom;
  }
  if (a.contains("direction")) {
    const std::string name = a["direction"].is_string() ? a["direction"].get<std::string>() : std::string{};
    for (int i = 0; i < 4; ++i)
      if (name == view_heading_name(static_cast<view_heading>(i)))
        request.direction = static_cast<view_heading>(i);
    if (!request.direction)
      throw tool_error("invalid_argument", "'direction' must be North, East, South or West");
  }
  const bool moves = request.center || request.zoom;
  if ((!request.frame.empty() && moves) || (request.frame.empty() && !moves && !request.direction))
    throw tool_error("invalid_argument", "give either 'frame' or 'center'/'zoom', and/or 'direction'");
  tc.em.request_view(std::move(request));
  return {{"applied", true}};
}

/// The Layer fields create_layer and set_layer may change. `locked` is the user's protection;
/// name, order and info have their own arguments or tools.
const std::vector<std::string> kLayerFields = {
    "visible", "sort_mode", "sort_axis", "camera_distance", "screen_space", "perspective", "backdrop",
    "after_post_processing", "haze"};

/// The layer @p a names in "layer", refused for a sketch or a locked one.
std::pair<key_t, layer*> require_editable_layer(const scene_handle& sc, const json& a) {
  const std::string name = require_string(a, "layer");
  const auto key = find_layer_key(*sc.sc, name);
  if (!key)
    throw tool_error("not_found", "no layer '" + name + "'", "get_scene_hierarchy lists the layers");
  layer* lyr = nullptr;
  sc.sc->for_each_layer_ordered([&](key_t k, layer& l) {
    if (k.id == key->id)
      lyr = &l;
  });
  require_not_sketch(*lyr);
  if (lyr->locked())
    throw tool_error("protected", "layer '" + name + "' is locked by the user", "ask the user to unlock it");
  return {*key, lyr};
}

/// Applies the "fields" and "index" of @p a, if present, to the layer @p key.
void apply_layer_arguments(tool_context& tc, const scene_handle& sc, key_t key, const json& a) {
  if (a.contains("fields")) {
    if (!a["fields"].is_object())
      throw tool_error("invalid_argument", "'fields' must be an object");
    const auto reflected = reflect_class(key_t{"Layer"}, true);
    for (const auto& [field_name, value] : a["fields"].items()) {
      const reflected_field* rf = nullptr;
      for (const auto& f : reflected)
        if (key_name(f.key) == field_name)
          rf = &f;
      if (!rf || std::find(kLayerFields.begin(), kLayerFields.end(), field_name) == kLayerFields.end())
        throw tool_error("unknown_field", "the layer tools cannot set '" + field_name + "'",
            "fields: " + json(kLayerFields).dump());
      dynamic wrapper;
      json_to_field_wrapper(tc.ctx, rf->key, field_name, *rf->proto, value, wrapper);
      run(tc, std::make_unique<set_layer_field_command>(sc.key, key, rf->key, std::move(wrapper)));
    }
  }
  if (a.contains("index")) {
    if (!a["index"].is_number_unsigned())
      throw tool_error("invalid_argument", "'index' must be 0 or more");
    std::vector<size_t> ordinary; // positions of the ordinary layers among all, back to front
    size_t position = 0;
    sc.sc->for_each_layer_ordered([&](key_t, layer& l) {
      if (!dynamic_cast<sketch_layer*>(&l))
        ordinary.push_back(position);
      ++position;
    });
    const size_t index = a["index"].get<size_t>();
    if (index >= ordinary.size())
      throw tool_error("out_of_range", "the scene has " + std::to_string(ordinary.size()) + " layers");
    run(tc, std::make_unique<reorder_layer_command>(sc.key, key, ordinary[index]));
  }
}

json set_layer(tool_context& tc, const json& a) {
  const auto sc = resolve_scene(tc, a);
  const key_t key = require_editable_layer(sc, a).first;
  apply_layer_arguments(tc, sc, key, a);
  std::string result_name = require_string(a, "layer");
  if (a.contains("name")) {
    auto cmd = std::make_unique<rename_layer_command>(sc.key, key, require_string(a, "name"));
    auto* raw = run(tc, std::move(cmd));
    if (!raw->applied())
      throw tool_error("invalid_argument", "the new name is empty or already used by another layer");
    result_name = a["name"].get<std::string>();
  }
  return {{"layer", result_name}};
}

json create_layer(tool_context& tc, const json& a) {
  const auto sc = resolve_scene(tc, a);
  const std::string name = require_string(a, "name");
  if (layer_name_taken(*sc.sc, name))
    throw tool_error("invalid_argument", "the name is empty or already used by another layer");
  auto* cmd = run(tc, std::make_unique<create_layer_command>(sc.key, name));
  const key_t key = cmd->layer_key();
  apply_layer_arguments(tc, sc, key, a);
  if (a.contains("info"))
    apply_layer_info(tc, key_name(sc.key), cmd->used_name(), a["info"]);
  json names = json::array(); // sketches not counted, as for "index"
  sc.sc->for_each_layer_ordered([&](key_t k, layer& l) {
    if (!dynamic_cast<sketch_layer*>(&l))
      names.push_back(layer_display_name(l, k));
  });
  return {{"layer", cmd->used_name()}, {"layers", names}};
}

json delete_layer(tool_context& tc, const json& a) {
  const auto sc = resolve_scene(tc, a);
  const auto [key, lyr] = require_editable_layer(sc, a);
  size_t ordinary = 0;
  sc.sc->for_each_layer_ordered([&](key_t, layer& l) { ordinary += dynamic_cast<sketch_layer*>(&l) ? 0 : 1; });
  if (ordinary == 1)
    throw tool_error("wrong_state", "a scene needs a layer, and this is its last one");
  size_t objects = 0;
  lyr->for_each_descendant([&](object& obj) {
    require_agent_editable(obj);
    ++objects;
  });
  if (objects > 0 && !a.value("with_objects", false))
    throw tool_error("wrong_state", "the layer has " + std::to_string(objects) + " objects",
        "move them with reparent_object, or pass with_objects: true to delete them too");
  if (const auto selected = tc.em.selected_layer(); selected && selected->first == sc.key && selected->second == key)
    tc.em.clear_selection();
  run(tc, std::make_unique<remove_layer_command>(sc.key, key));
  return {{"deleted", require_string(a, "layer")}, {"objects", objects}};
}

json set_scene(tool_context& tc, const json& a) {
  const auto sc = resolve_scene(tc, a);
  if (!a.contains("fields") || !a["fields"].is_object())
    throw tool_error("invalid_argument", "'fields' must be an object");
  const auto reflected = reflect_class(key_t{"Scene"});
  json names = json::array();
  for (const auto& f : reflected)
    names.push_back(key_name(f.key));
  for (const auto& [field_name, value] : a["fields"].items()) {
    const auto rf = std::find_if(reflected.begin(), reflected.end(),
        [&](const reflected_field& f) { return key_name(f.key) == field_name; });
    if (rf == reflected.end())
      throw tool_error("unknown_field", "a scene has no field '" + field_name + "'", "fields: " + names.dump());
    dynamic wrapper;
    json_to_field_wrapper(tc.ctx, rf->key, field_name, *rf->proto, value, wrapper);
    run(tc, std::make_unique<set_scene_field_command>(sc.key, rf->key, std::move(wrapper)));
  }
  return {{"scene", key_name(sc.key)}};
}

json set_play_state(tool_context& tc, const json& a) {
  const std::string s = require_string(a, "state");
  if (s == "play")
    tc.em.play(tc.ctx);
  else if (s == "pause")
    tc.em.pause(tc.ctx);
  else if (s == "step")
    tc.em.step(tc.ctx);
  else if (s == "stop")
    tc.em.stop(tc.ctx);
  else
    throw tool_error("invalid_argument", "state must be play, pause, step or stop");
  const auto st = tc.em.current_play_state(tc.ctx);
  return {{"play_state", st == editor_manager::play_state::playing ? "playing" : st == editor_manager::play_state::paused ? "paused" : "editing"}};
}

json undo_redo(tool_context& tc, const json& a, bool undo) {
  const int count = std::clamp(a.value("count", 1), 1, 20);
  {
    // The user's sketch is never the agent's to revert or replay (spec 32).
    const size_t depth = tc.em.undo_depth();
    const size_t to = undo ? (depth > static_cast<size_t>(count) ? depth - count : 0) : depth + count;
    if (tc.em.history_crosses_sketch(depth, to))
      throw tool_error("protected", "that step edits a sketch, which only the user can change",
                       "ask the user to undo or redo their own sketch edits");
  }
  json labels = json::array();
  for (int i = 0; i < count; ++i) {
    std::string label = undo ? tc.em.undo_description() : tc.em.redo_description();
    if (!(undo ? tc.em.undo(tc.ctx) : tc.em.redo(tc.ctx)))
      break;
    labels.push_back(label);
  }
  return {{undo ? "undone" : "redone", labels},
          {"revision", tc.em.revision()},
          {"undo_label", tc.em.undo_description()},
          {"redo_label", tc.em.redo_description()}};
}

json save_scene(tool_context& tc, const json& a) {
  if (tc.em.in_play_session())
    throw tool_error("busy", "play mode is on: the scene holds play-time state", "set_play_state \"stop\" first");
  auto sc = resolve_scene(tc, a);
  const std::string name = key_name(sc.key);
  const std::string path = a.value("path", "scenes/" + name + ".scene");
  try {
    std::filesystem::create_directories(
        (tc.ctx.resource_dir / path).lexically_normal().parent_path());
    if (tc.ctx.animation_session)
      tc.ctx.animation_session->suspend(tc.ctx); // save the real values
    tc.ctx.scene_manager->save(sc.key, path);
    if (tc.ctx.asset_manager)
      tc.ctx.asset_manager->write_back_copy(path); // the scene source in assets/
  } catch (const std::exception& e) {
    throw tool_error("invalid_argument", std::string("cannot save scene: ") + e.what());
  }
  // A stable point the user (and agent) can roll back to (spec/29_undo_history).
  tc.em.mark_saved(sc.key, path);
  thumbnails_of(tc.ctx).request_preview(path); // its picture in worlds
  json point = json::object();
  for (const auto& p : tc.em.history(0).save_points)
    if (p.path == path && p.position == tc.em.undo_depth())
      point = save_point_json(p);
  return {{"scene", name}, {"path", path}, {"save_point", point}};
}

json jump_to_history(tool_context& tc, const json& a) {
  const uint64_t serial =
      a.contains("serial") && a["serial"].is_number_unsigned() ? a["serial"].get<uint64_t>() : tc.em.history_serial();
  if (tc.em.in_group())
    throw tool_error("busy", "a command group is open");
  if (serial != tc.em.history_serial())
    throw tool_error("conflict", "the history changed since serial " + std::to_string(serial),
                     "current serial is " + std::to_string(tc.em.history_serial()) + "; call get_undo_history again");
  const history_snapshot h = tc.em.history(0);
  size_t target = 0;
  if (a.contains("save_point")) {
    const json& sp = a["save_point"];
    const std::string path = sp.is_object() ? sp.value("path", std::string{}) : sp.is_string() ? sp.get<std::string>() : "";
    const save_point* newest = nullptr;
    for (const auto& p : h.save_points)
      if (p.path == path && (!newest || p.time >= newest->time))
        newest = &p;
    if (!newest)
      throw tool_error("not_found", "no save point for '" + path + "'", "see save_points in get_undo_history");
    target = newest->position;
  } else if (a.contains("position") && a["position"].is_number_integer() && a["position"].get<int64_t>() >= 0) {
    target = a["position"].get<size_t>();
  } else {
    throw tool_error("invalid_argument", "give 'position' (0 = initial state) or 'save_point'");
  }
  if (target > h.total)
    throw tool_error("invalid_argument", "position " + std::to_string(target) + " is past the history (" +
                                             std::to_string(h.total) + " entries)");
  if (tc.em.history_crosses_sketch(h.position, target))
    throw tool_error("protected", "jumping there would undo or redo a sketch edit, which only the user can change",
                     "pick a position that does not cross a sketch step");
  if (target != h.position)
    tc.em.jump_to(tc.ctx, target, serial);
  return {{"position", tc.em.undo_depth()},
          {"serial", tc.em.history_serial()},
          {"revision", tc.em.revision()},
          {"undo_label", tc.em.undo_description()},
          {"redo_label", tc.em.redo_description()},
          {"saved", [&] {
             for (const auto& p : tc.em.history(0).save_points)
               if (p.position == tc.em.undo_depth())
                 return true;
             return false;
           }()}};
}

json collapse_history(tool_context& tc, const json& a) {
  const uint64_t serial =
      a.contains("serial") && a["serial"].is_number_unsigned() ? a["serial"].get<uint64_t>() : tc.em.history_serial();
  if (tc.em.in_group())
    throw tool_error("busy", "a command group is open");
  if (serial != tc.em.history_serial())
    throw tool_error("conflict", "the history changed since serial " + std::to_string(serial),
                     "current serial is " + std::to_string(tc.em.history_serial()) + "; call get_undo_history again");
  if (!a.contains("before_index") || !a["before_index"].is_number_integer() || a["before_index"].get<int64_t>() < 1)
    throw tool_error("invalid_argument", "'before_index' must be an entry index of at least 1");
  const size_t index = a["before_index"].get<size_t>();
  if (index > tc.em.undo_depth())
    throw tool_error("invalid_argument", "only applied entries can be collapsed below",
                     "before_index must be at most the current position (" + std::to_string(tc.em.undo_depth()) + ")");
  const size_t discarded = tc.em.collapse_before(index, serial);
  return {{"discarded", discarded}, {"position", tc.em.undo_depth()}, {"serial", tc.em.history_serial()}};
}

json load_scene(tool_context& tc, const json& a) {
  const std::string path = require_string(a, "path");
  const std::string name = a.value("name", std::string{});
  if (name.empty())
    throw tool_error("invalid_argument", "'name' is required");
  try {
    tc.ctx.scene_manager->load(path, make_key(name));
  } catch (const std::exception& e) {
    throw tool_error("invalid_argument", std::string("cannot load scene: ") + e.what());
  }
  tc.em.clear_history();
  tc.em.mark_saved(make_key(name), path, /*opened=*/true);
  tc.em.set_active_scene(make_key(name));
  return {{"scene", name}, {"note", "undo history was cleared"}};
}

json unload_scene(tool_context& tc, const json& a) {
  auto sc = find_scene(tc, require_string(a, "scene"));
  if (!sc.sc)
    throw tool_error("not_found", "scene is not loaded");
  tc.ctx.scene_manager->unload(sc.key);
  tc.em.clear_history();
  tc.em.clear_selection();
  return {{"unloaded", key_name(sc.key)}, {"note", "undo history was cleared"}};
}

} // namespace

// ── batch (declared in tools_batch.cpp) ──────────────────────────────────────
void register_batch_tool(tool_registry& reg);

void register_write_tools(tool_registry& reg) {
  auto add = [&](std::string name, std::string desc, json props, std::vector<std::string> required, tool_kind kind,
                 std::string label, tool_fn fn, bool destructive = false) {
    if (kind == tool_kind::edit) {
      props["label"] = {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}};
      props["expected_revision"] = {{"type", "integer"}, {"description", "Fail with stale_state if the scene changed since this revision."}};
    }
    tool_def d;
    d.name = std::move(name);
    d.description = std::move(desc);
    d.input_schema = obj_schema(std::move(props), std::move(required));
    d.kind = kind;
    d.destructive = destructive;
    d.default_label = std::move(label);
    d.fn = std::move(fn);
    reg.add(std::move(d));
  };
  const auto E = tool_kind::edit;
  const auto S = tool_kind::editor;

  add("show_panel",
      "Show an editor panel and bring its tab to the front, e.g. \"game\" before get_screenshot of the Game view. "
      "It changes what the user sees.",
      {{"panel", {{"type", "string"}, {"enum", kPanels}}}}, {"panel"}, S, "", show_panel);
  add("set_scene_view",
      "Move the Scene view's camera, to see something with get_screenshot (target \"scene\"): either \"frame\" "
      "objects (centre and fit them) or \"center\" and/or \"zoom\" (pixels per world unit), and/or \"direction\" "
      "to look north, east, south or west. It changes what the user sees.",
      {{"frame", {{"type", "array"}, {"items", kObjectAddr}}}, {"center", kVec2}, {"zoom", {{"type", "number"}}},
       {"direction", {{"type", "string"}, {"enum", json::array({"North", "East", "South", "West"})}}}},
      {}, S, "", set_scene_view);
  add("set_layer",
      "Rename, reorder or change a layer. \"index\" is the draw position among the layers, sketches not counted (0 = back). \"fields\": "
      "visible, sort_mode, sort_axis, camera_distance (parallax), screen_space, perspective, backdrop, "
      "after_post_processing, haze ([r, g, b, strength]: the color a far layer fades into). Locked layers are refused. Describe a layer with set_info.",
      {{"scene", kSceneProp}, {"layer", {{"type", "string"}}}, {"name", {{"type", "string"}}},
       {"index", {{"type", "integer"}, {"minimum", 0}}}, {"fields", kFieldsProp}},
      {"layer"}, E, "Set layer", set_layer);
  add("create_layer",
      "Add a layer to a scene, in front of the others or at \"index\". \"index\" and \"fields\" are those of set_layer.",
      {{"scene", kSceneProp}, {"name", {{"type", "string"}}}, {"index", {{"type", "integer"}, {"minimum", 0}}},
       {"fields", kFieldsProp},
       {"info", {{"type", "object"}, {"description", "{description, tags, notes}: what the layer is for."}}}},
      {"name"}, E, "Create layer", create_layer);
  add("delete_layer",
      "Delete a layer. One with objects is refused unless \"with_objects\" is true, which deletes them too. Locked "
      "layers and a scene's last layer are refused.",
      {{"scene", kSceneProp}, {"layer", {{"type", "string"}}}, {"with_objects", {{"type", "boolean"}}}},
      {"layer"}, E, "Delete layer", delete_layer, true);
  add("set_scene",
      "Set a scene's own fields, as the Inspector's scene section does: cell_size (the grid tilemaps lie on), "
      "physics_plane, navigation settings... describe_class \"Scene\" lists them. Describe a scene with set_info.",
      {{"scene", kSceneProp}, {"fields", kFieldsProp}}, {"fields"}, E, "Set scene fields", set_scene);
  add("create_scene", "Create an empty scene with named layers (back to front) and make it active. Undoable.",
      {{"name", {{"type", "string"}}},
       {"layers", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Default [\"Layer\"]."}}},
       {"activate", {{"type", "boolean"}}},
       {"info", {{"type", "object"}, {"description", "{description, tags, notes}: what the scene is for. Always give it."}}}},
      {"name"}, E, "Create scene", create_scene);
  add("create_object",
      "Create an object (optionally nested under a parent) with components, fields and a transform in one call. "
      "Returns its id. Undoable as one step.",
      {{"scene", kSceneProp},
       {"layer", {{"type", "string"}, {"description", "Layer name; defaults to the first layer."}}},
       {"parent", kObjectAddr},
       {"name", {{"type", "string"}}},
       {"class", {{"type", "string"}, {"description", "Object subclass; default Object."}}},
       {"components",
        {{"type", "array"},
         {"description", "[{class, fields}] components to attach and configure."},
         {"items", {{"type", "object"}}}}},
       {"fields", kFieldsProp},
       {"info", {{"type", "object"}, {"description", "{description, tags, role, notes}: what the object is for, for later conversations. Always give it."}}},
       {"transform",
        {{"type", "object"},
         {"description", "{position: [x,y] or [x,y,z], rotation_degrees: n, scale: [x,y]} (local space; z is the height in world units)."},
         {"properties", {{"position", kPosition}, {"scale", kVec2}, {"rotation_degrees", {{"type", "number"}}}}}}},
       {"select", {{"type", "boolean"}}}},
      {"name"}, E, "Create object", create_object);
  add("set_fields", "Set fields on an object, or on one of its components. Values are validated against the class.",
      {{"scene", kSceneProp}, {"object", kObjectAddr}, {"component", {{"type", "string"}}}, {"fields", kFieldsProp}},
      {"object", "fields"}, E, "Set fields", set_fields);
  add("set_transform", "Move, rotate and/or scale an object (local space). Rotation is in degrees.",
      {{"scene", kSceneProp},
       {"object", kObjectAddr},
       {"position", kPosition},
       {"scale", kVec2},
       {"rotation_degrees", {{"type", "number"}}},
       {"space", {{"type", "string"}, {"enum", json::array({"local"})}}}},
      {"object"}, E, "Set transform", set_transform);
  add("add_component", "Attach a component (optionally with initial fields) to an object.",
      {{"scene", kSceneProp}, {"object", kObjectAddr}, {"class", {{"type", "string"}}}, {"fields", kFieldsProp}},
      {"object", "class"}, E, "Add component", add_component);
  add("remove_component", "Detach a component from an object.",
      {{"scene", kSceneProp}, {"object", kObjectAddr}, {"class", {{"type", "string"}}}},
      {"object", "class"}, E, "Remove component", remove_component, true);
  add("duplicate_object",
      "Duplicate an object (with its subtree) `copies` times as siblings. `offset` [dx,dy] places copy i at the "
      "source position + i*offset; `name_pattern` may contain {n}. One undo step.",
      {{"scene", kSceneProp},
       {"object", kObjectAddr},
       {"copies", {{"type", "integer"}}},
       {"offset", kVec2},
       {"name_pattern", {{"type", "string"}}}},
      {"object"}, E, "Duplicate object", duplicate_object);
  add("reparent_object", "Move an object under another object (new_parent) or to the top level of a layer.",
      {{"scene", kSceneProp}, {"object", kObjectAddr}, {"new_parent", kObjectAddr}, {"layer", {{"type", "string"}}}},
      {"object"}, E, "Reparent object", reparent_object);
  add("delete_objects", "Delete objects and their subtrees.",
      {{"scene", kSceneProp}, {"objects", {{"type", "array"}, {"items", kObjectAddr}}}},
      {"objects"}, E, "Delete objects", delete_objects, true);
  add("set_asset_fields", "Set fields of a loaded asset, e.g. a post effect's parameters.",
      {{"asset", {{"type", "string"}, {"description", "Asset path."}}},
       {"class", {{"type", "string"}, {"description", "Asset class, e.g. PostEffectAsset."}}},
       {"fields", kFieldsProp}},
      {"asset", "class", "fields"}, E, "Set asset fields", set_asset_fields);

  add("select_objects", "Select objects in the editor (the user sees the selection). Not recorded in undo history.",
      {{"scene", kSceneProp},
       {"objects", {{"type", "array"}, {"items", kObjectAddr}}},
       {"mode", {{"type", "string"}, {"enum", json::array({"replace", "add", "clear"})}}}},
      {}, S, "", select_objects);
  add("set_active_scene", "Choose the scene the editor shows and tools default to.",
      {{"scene", {{"type", "string"}}}}, {"scene"}, S, "", set_active_scene);
  add("set_play_state", "Start (play), pause, step or stop the simulation. Stopping restores the edit-time scene.",
      {{"state", {{"type", "string"}, {"enum", json::array({"play", "pause", "step", "stop"})}}}},
      {"state"}, S, "", set_play_state);
  add("undo", "Undo the last action(s) on the shared undo stack; this may undo the user's own edits.",
      {{"count", {{"type", "integer"}}}}, {}, S, "", [](tool_context& tc, const json& a) { return undo_redo(tc, a, true); });
  add("redo", "Redo previously undone action(s).",
      {{"count", {{"type", "integer"}}}}, {}, S, "", [](tool_context& tc, const json& a) { return undo_redo(tc, a, false); });
  add("jump_to_history",
      "Move the scene to a state in the undo history, like clicking a row of the editor's History panel: "
      "'position' is an undo depth (0 = initial state, see get_undo_history), or 'save_point' {path} goes back to "
      "the newest state saved to that file. Undoes or redoes as many steps as needed; not itself undoable.",
      {{"position", {{"type", "integer"}}},
       {"save_point", {{"type", "object"}, {"properties", {{"path", {{"type", "string"}}}}}}},
       {"serial", {{"type", "integer"}, {"description", "history serial from get_undo_history; fails with conflict if stale."}}}},
      {}, S, "", jump_to_history);
  add("collapse_history",
      "Permanently discard every history entry older than entry 'before_index' (which stays undoable); the "
      "scene does not change. Cannot be undone.",
      {{"before_index", {{"type", "integer"}}},
       {"serial", {{"type", "integer"}, {"description", "history serial from get_undo_history; fails with conflict if stale."}}}},
      {"before_index"}, S, "", collapse_history, /*destructive=*/true);
  add("save_scene", "Save a scene to a file in the resource directory (default scenes/<name>.scene). Not undoable; "
      "records a save point in the undo history.",
      {{"scene", kSceneProp}, {"path", {{"type", "string"}}}}, {}, S, "", save_scene);
  add("load_scene", "Load a scene file under a name and make it active. Not undoable; clears the undo history.",
      {{"path", {{"type", "string"}}}, {"name", {{"type", "string"}}}}, {"path", "name"}, S, "", load_scene, true);
  add("unload_scene", "Unload a scene. Not undoable; clears the undo history.",
      {{"scene", {{"type", "string"}}}}, {"scene"}, S, "", unload_scene, true);

  register_batch_tool(reg);
  register_prefab_tools(reg);
  register_script_tools(reg);
  register_project_tools(reg);
  register_tilemap_tools(reg);
}

} // namespace bdg::genie::mcp
