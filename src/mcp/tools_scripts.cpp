// MIT License © 2026 Binary Dice Games
/**
 * @file tools_scripts.cpp
 * @brief The game script MCP tools: `read_script`, `write_script`,
 *        `attach_script` and `get_script_status` (spec/22_mcp_server/DESIGN.md
 *        section 5.3b).
 */
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/file_commands.hpp"
#include "src/logging/genie_log.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/scene/object.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/rebake.hpp"
#include "src/toolchains/script_toolchain.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

namespace fs = std::filesystem;

/// The "path" argument as a normalized resource path of a .py file.
std::string script_path(tool_context& tc, const json& a) {
  const std::string path = require_string(a, "path");
  const fs::path p = fs::path(path).lexically_normal();
  if (p.extension() != ".py" || p.is_absolute() || p.has_root_name() || *p.begin() == ".." || !tc.ctx.asset_manager ||
      tc.ctx.asset_manager->file_path(p.generic_string()).empty())
    throw tool_error("invalid_argument", "'path' must be a relative .py path such as scripts/door.py");
  return p.generic_string();
}

json read_script(tool_context& tc, const json& a) {
  const std::string path = script_path(tc, a);
  const source_tree& assets = tc.ctx.asset_manager->sources();
  std::optional<std::string> text;
  if (!assets.empty())
    text = read_text_file(assets.resolve(path));
  if (!text)
    text = read_text_file(tc.ctx.asset_manager->file_path(path));
  if (!text)
    throw tool_error("not_found", "no script '" + path + "'", "list_assets shows the scripts");
  json out = {{"path", path}, {"source", *text}};
  if (std::string error = toolchains::check_script_source(*text, path); !error.empty())
    out["compile_error"] = error;
  return out;
}

json write_script(tool_context& tc, const json& a) {
  const std::string path = script_path(tc, a);
  const std::string source = require_string(a, "source");
  const source_tree& assets = tc.ctx.asset_manager->sources();
  if (assets.empty())
    throw tool_error("not_supported", "this session has no asset source directory");
  if (std::string error = toolchains::check_script_source(source, path); !error.empty())
    throw tool_error("invalid_argument", "the script does not compile; nothing was written:\n" + error);

  const fs::path file = assets.resolve(path);
  fs::path meta = file;
  meta.replace_extension(".meta");
  const std::string meta_text = "{\"toolchain\": \"script\", \"sources\": [{\"role\": \"script\", \"path\": \"" +
      file.filename().string() + "\"}]}\n";
  std::vector<file_change> changes{{file, read_text_file(file), source}};
  if (auto existing = read_text_file(meta)) {
    const json doc = json::parse(*existing, nullptr, false);
    if (!doc.is_object() || doc.value("toolchain", std::string{}) != "script")
      throw tool_error("invalid_argument", meta.filename().string() + " already belongs to another asset");
  } else {
    changes.push_back({meta, std::nullopt, meta_text});
  }

  const bool created = !changes.front().before;
  auto applied = [file, meta, path](context& ctx) {
    if (!ctx.asset_manager)
      return;
    const fs::path baked = ctx.asset_manager->file_path(path);
    std::error_code ec;
    if (!fs::exists(file, ec)) { // undo of a new script
      fs::remove(baked, ec);
      return;
    }
    std::string error;
    if (!toolchains::rebake(ctx.asset_manager->sources(), ctx.resource_dir, meta,
            toolchains::register_script_toolchain, error))
      log_error("mcp", "script bake failed for " + path + ": " + error);
    ctx.asset_manager->reload(baked);
    if (ctx.script_manager && ctx.script_manager->runtime())
      ctx.script_manager->runtime()->reload(path);
  };
  auto cmd = std::make_unique<write_files_command>(
      std::move(changes), (created ? "Create script " : "Edit script ") + path, std::move(applied));
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("internal", "the script edit was refused");
  return {{"path", path}, {"created", created}};
}

json attach_script(tool_context& tc, const json& a) {
  const auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  const object_ref ref = parse_object_ref(tc, a["object"], sc);
  const std::string path = script_path(tc, a);
  std::error_code ec;
  if (!fs::is_regular_file(tc.ctx.asset_manager->file_path(path), ec))
    throw tool_error("not_found", "no script '" + path + "'", "create it with write_script");

  const key_t klass{"ScriptComponent"};
  auto run = [&](std::unique_ptr<editor_command> cmd) {
    if (!tc.em.execute(tc.ctx, std::move(cmd)))
      throw tool_error("wrong_state", "the layer is locked; unlock it first");
  };
  if (!require_object(tc, ref).find_component(klass))
    run(std::make_unique<add_component_command>(ref, klass));
  auto* comp = dynamic_cast<script_component*>(require_object(tc, ref).find_component(klass));
  if (!comp)
    throw tool_error("internal", "object has no script component");

  const int32_t index = comp->slot_count();
  dynamic_ptr slots = comp->clone_slots();
  auto entry = std::make_shared<dynamic>();
  (*entry)["script"_key] = path;
  (*entry)["class_name"_key] = a.value("class_name", std::string{});
  (*entry)["enabled"_key] = true;
  (*entry)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  (*slots)[key_t{std::to_string(index)}] = dynamic_ptr{entry};
  dynamic fields;
  fields["slots"_key] = slots;
  run(std::make_unique<set_field_command>(ref, "slots"_key, std::move(fields), klass));
  return {{"id", ref.object_id.id}, {"slot", index}};
}

json get_script_status(tool_context& tc, const json&) {
  json slots = json::array();
  if (tc.ctx.script_manager && tc.ctx.script_manager->runtime())
    for (const auto& s : tc.ctx.script_manager->runtime()->status()) {
      json e = {{"scene", s.scene}, {"object", s.object_id}, {"object_name", s.object_name}, {"slot", s.slot},
          {"script", s.script}, {"class_name", s.class_name}, {"state", s.state}};
      if (!s.error.empty())
        e["error"] = s.error;
      slots.push_back(std::move(e));
    }
  return {{"slots", slots}};
}

json str_prop(const char* description) {
  return {{"type", "string"}, {"description", description}};
}

} // namespace

void register_script_tools(tool_registry& reg) {
  const json path = str_prop("Script resource path, e.g. scripts/door.py");
  tool_def def;
  def.name = "read_script";
  def.description = "The source of a game script (Python, docs/scripting.md), with compile_error if it does not compile.";
  def.input_schema = {{"type", "object"}, {"properties", {{"path", path}}}, {"required", {"path"}}};
  def.kind = tool_kind::query;
  def.fn = read_script;
  reg.add(def);

  def = {};
  def.name = "write_script";
  def.description =
      "Create or replace a game script in the project's assets (whole source). A source that does not compile is "
      "refused with the error and nothing is written. Undoable. Describe the script with set_info.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"path", path}, {"source", str_prop("The complete Python source")}}},
      {"required", {"path", "source"}}};
  def.kind = tool_kind::edit;
  def.destructive = true;
  def.default_label = "Write script";
  def.fn = write_script;
  reg.add(def);

  def = {};
  def.name = "attach_script";
  def.description = "Add a script slot to an object (adding its ScriptComponent if needed). Scripts run in play mode.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"scene", str_prop("Scene name; defaults to the active scene")},
                         {"object", {{"description", "Object id or {scene, id}"}}}, {"path", path},
                         {"class_name", str_prop("Behaviour class; empty: the module's only one")}}},
      {"required", {"object", "path"}}};
  def.kind = tool_kind::edit;
  def.default_label = "Attach script";
  def.fn = attach_script;
  reg.add(def);

  def = {};
  def.name = "get_script_status";
  def.description =
      "State and error (traceback) of every running script instance. Instances exist only in play mode: "
      "set_play_state play, call this, then stop. get_log also lists script errors and prints.";
  def.input_schema = {{"type", "object"}, {"properties", json::object()}};
  def.kind = tool_kind::query;
  def.fn = get_script_status;
  reg.add(def);
}

} // namespace bdg::genie::mcp
