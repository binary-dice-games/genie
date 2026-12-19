// MIT License © 2026 Binary Dice Games
/// @file tools_prefab.cpp
/// @brief MCP tools for prefabs (spec/24_prefabs/DESIGN.md section 5.3):
///        instantiate, create, apply, revert, unpack. Each is one undo step.
#include "src/editor/editor_manager.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/server/genie_context.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

json obj_schema(json props, std::vector<std::string> required) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

const json kObjectAddr = {
    {"description", "Object id (integer) or {\"scene\": name, \"id\": n}."},
    {"oneOf",
     json::array({json{{"type", "integer"}}, json{{"type", "object"}}})}};

/// @brief The outermost instance holding @p ref's object.
std::pair<object_ref, std::string> instance_of(
    tool_context& tc,
    const object_ref& ref) {
  auto loc = locate_prefab_node(require_object(tc, ref));
  if (!loc)
    throw tool_error(
        "invalid_argument", "the object is not part of a prefab instance");
  return {
      object_ref{ref.scene_name, loc->outermost->id()},
      find_prefab_instance(*loc->outermost)->prefab_path()};
}

/// @brief The apply/revert filter: under the given object, optionally one
///        component and field.
override_filter
filter_of(tool_context& tc, const object_ref& ref, const json& a) {
  override_filter f;
  auto loc = locate_prefab_node(require_object(tc, ref));
  if (loc && !loc->path.empty())
    f.path = loc->path;
  if (a.contains("component"))
    f.component = require_class(require_string(a, "component"));
  if (a.contains("field"))
    f.field = make_key(require_string(a, "field"));
  return f;
}

json instantiate_prefab(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  const std::string path = require_string(a, "prefab");
  std::optional<object_ref> parent;
  std::optional<key_t> layer;
  if (a.contains("parent") && !a["parent"].is_null()) {
    parent = parse_object_ref(tc, a["parent"], sc);
    require_object(tc, *parent);
  } else if (a.contains("layer")) {
    layer = find_layer_key(*sc.sc, require_string(a, "layer"));
    if (!layer)
      throw tool_error("not_found", "no such layer");
    sc.sc->for_each_layer_ordered([&](key_t k, genie::layer& l) {
      if (k == *layer)
        require_not_sketch(l);
    });
  }
  std::optional<std::array<float, 3>> pos;
  if (a.contains("position")) {
    const json& v = a["position"];
    if (!v.is_array() || v.size() < 2 || v.size() > 3)
      throw tool_error("invalid_argument", "'position' must be [x, y] or [x, y, z]");
    pos = std::array<float, 3>{v[0].get<float>(), v[1].get<float>(), v.size() == 3 ? v[2].get<float>() : 0.0f};
  }
  auto cmd = std::make_unique<instantiate_prefab_command>(
      path, sc.key, layer, parent, a.value("name", std::string{}), pos);
  auto* raw = cmd.get();
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  if (!raw->error().empty())
    throw tool_error("invalid_argument", raw->error());
  object_ref created{sc.key, raw->created_id()};
  if (a.value("select", false))
    tc.em.select(created);
  return {{"id", created.object_id.id}, {"path", object_path(tc, created)}};
}

json create_prefab(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  auto ref = parse_object_ref(tc, a.at("object"), sc);
  require_object(tc, ref);
  const std::string path = require_string(a, "prefab");
  if (path.size() < 7 || path.substr(path.size() - 7) != ".prefab")
    throw tool_error(
        "invalid_argument", "'prefab' must be a path ending in .prefab");
  auto cmd = std::make_unique<create_prefab_command>(
      ref, path, a.value("overwrite", false));
  auto* raw = cmd.get();
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  if (!raw->error().empty())
    throw tool_error("invalid_argument", raw->error());
  return {{"prefab", path}, {"id", ref.object_id.id}};
}

json apply_or_revert(tool_context& tc, const json& a, bool apply) {
  auto sc = resolve_scene(tc, a);
  auto ref = parse_object_ref(tc, a.at("object"), sc);
  auto [inst, prefab] = instance_of(tc, ref);
  auto filter = filter_of(tc, ref, a);
  size_t count = 0;
  std::string error;
  if (apply) {
    auto cmd =
        std::make_unique<apply_prefab_command>(inst, prefab, ref, filter);
    auto* raw = cmd.get();
    if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
    count = raw->count();
    error = raw->error();
  } else {
    auto cmd = std::make_unique<revert_prefab_command>(inst, ref, filter);
    auto* raw = cmd.get();
    if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
    count = raw->count();
    error = raw->error();
  }
  if (!error.empty())
    throw tool_error("invalid_argument", error);
  return {
      {"prefab", prefab},
      {"instance", inst.object_id.id},
      {apply ? "applied" : "reverted", count}};
}

json unpack_prefab(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  auto ref = parse_object_ref(tc, a.at("object"), sc);
  auto loc = locate_prefab_node(require_object(tc, ref));
  if (!loc || !loc->path.empty())
    throw tool_error(
        "invalid_argument",
        "'object' must be an outermost prefab instance root");
  auto cmd = std::make_unique<unpack_prefab_command>(
      ref, a.value("completely", false));
  auto* raw = cmd.get();
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  if (!raw->error().empty())
    throw tool_error("invalid_argument", raw->error());
  return {{"id", ref.object_id.id}, {"unpacked", true}};
}

} // namespace

json prefab_info(object& obj) {
  auto loc = locate_prefab_node(obj);
  if (!loc)
    return nullptr;
  auto* pic = find_prefab_instance(*loc->outermost);
  json path = json::array();
  for (const auto& k : loc->path)
    path.push_back(codec_key_name(k));
  json out = {
      {"prefab", pic->prefab_path()},
      {"instance_root", loc->outermost->id().id},
      {"node_path", path},
      {"locked", !loc->path.empty()}};
  if (loc->path.empty()) {
    auto lines = [](const std::vector<override_record>& recs, bool with_field) {
      json arr = json::array();
      for (const auto& r : recs)
        arr.push_back(format_override_record(r, with_field));
      return arr;
    };
    out["overrides"] = lines(pic->records(override_kind::field), true);
    out["added_components"] =
        lines(pic->records(override_kind::added_component), false);
    out["removed_components"] =
        lines(pic->records(override_kind::removed_component), false);
  }
  return out;
}

void register_prefab_tools(tool_registry& reg) {
  auto add = [&](std::string name,
                 std::string desc,
                 json props,
                 std::vector<std::string> required,
                 std::string label,
                 tool_fn fn,
                 bool destructive = false) {
    props["label"] = {
        {"type", "string"},
        {"description", "Text shown as the undo entry (\"AI: <label>\")."}};
    props["expected_revision"] = {
        {"type", "integer"},
        {"description",
         "Fail with stale_state if the scene changed since this revision."}};
    tool_def d;
    d.name = std::move(name);
    d.description = std::move(desc);
    d.input_schema = obj_schema(std::move(props), std::move(required));
    d.kind = tool_kind::edit;
    d.destructive = destructive;
    d.default_label = std::move(label);
    d.fn = std::move(fn);
    reg.add(std::move(d));
  };
  const json scene_prop = {
      {"type", "string"},
      {"description", "Scene name; defaults to the active scene."}};
  add("instantiate_prefab",
      "Create a linked instance of a .prefab asset (see list_assets). Later changes to the prefab reach it, except "
      "the values it overrides. Undoable.",
      {{"scene", scene_prop},
       {"prefab",
        {{"type", "string"},
         {"description", "Sandbox path of the .prefab file."}}},
       {"layer", {{"type", "string"}}},
       {"parent", kObjectAddr},
       {"name", {{"type", "string"}}},
       {"position", {{"type", "array"}, {"items", {{"type", "number"}}}}},
       {"select", {{"type", "boolean"}}}},
      {"prefab"},
      "Instantiate prefab",
      instantiate_prefab);
  add("create_prefab",
      "Save an object and its subtree as a new .prefab and link the object to it. Undoable (the file is restored).",
      {{"scene", scene_prop},
       {"object", kObjectAddr},
       {"prefab",
        {{"type", "string"},
         {"description",
          "Sandbox path ending in .prefab, e.g. prefabs/enemy.prefab."}}},
       {"overwrite", {{"type", "boolean"}}}},
      {"object", "prefab"},
      "Create prefab",
      create_prefab);
  add("apply_prefab_overrides",
      "Write an instance's overrides (at or under 'object'; optionally one 'component'/'field') into its prefab "
      "file, updating every instance. Undoable (the file is restored).",
      {{"scene", scene_prop},
       {"object", kObjectAddr},
       {"component", {{"type", "string"}}},
       {"field", {{"type", "string"}}}},
      {"object"},
      "Apply prefab overrides",
      [](tool_context& tc, const json& a) {
        return apply_or_revert(tc, a, true);
      });
  add(
      "revert_prefab_overrides",
      "Drop an instance's overrides (at or under 'object'; optionally one 'component'/'field') and restore the "
      "prefab's values. Without component/field, objects added to the instance there are removed too. Undoable.",
      {{"scene", scene_prop},
       {"object", kObjectAddr},
       {"component", {{"type", "string"}}},
       {"field", {{"type", "string"}}}},
      {"object"},
      "Revert prefab overrides",
      [](tool_context& tc, const json& a) {
        return apply_or_revert(tc, a, false);
      },
      true);
  add("unpack_prefab",
      "Break an instance's link to its prefab, keeping its objects and values. Undoable.",
      {{"scene", scene_prop},
       {"object", kObjectAddr},
       {"completely", {{"type", "boolean"}}}},
      {"object"},
      "Unpack prefab",
      unpack_prefab);
}

} // namespace bdg::genie::mcp
