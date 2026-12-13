// MIT License © 2026 Binary Dice Games
/**
 * @file tools_project.cpp
 * @brief `set_project_info`: writes the project-wide info and guide that
 *        get_project_context returns (spec/31_agent_metadata/DESIGN.md 4.3).
 */
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/file_commands.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/server/genie_context.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <string>

namespace bdg::genie::mcp {

namespace {

namespace fs = std::filesystem;
using ordered_json = nlohmann::ordered_json; // keeps the manifest's key order

/// The most of the guide get_project_context returns: a longer one must not
/// be replaced by someone who only saw its start.
constexpr std::size_t kMaxGuideBytes = 16 * 1024;

json set_project_info(tool_context& tc, const json& a) {
  const fs::path assets = tc.ctx.asset_manager ? tc.ctx.asset_manager->source_dir() : fs::path{};
  const fs::path manifest = assets.parent_path() / "genie.project";
  const auto before = assets.empty() ? std::nullopt : read_text_file(manifest);
  if (!before)
    throw tool_error("not_supported", "this session has no genie.project");
  ordered_json doc = ordered_json::parse(*before, nullptr, false);
  if (!doc.is_object())
    throw tool_error("invalid_argument", "genie.project is not valid JSON; fix it first");
  if (!a.contains("description") && !a.contains("tags") && !a.contains("notes") && !a.contains("guide"))
    throw tool_error("invalid_argument", "give at least one of description, tags, notes, guide");

  ordered_json info = doc.contains("info") && doc["info"].is_object() ? doc["info"] : ordered_json::object();
  for (const char* name : {"description", "notes"})
    if (a.contains(name)) {
      if (!a[name].is_string())
        throw tool_error("invalid_argument", std::string("'") + name + "' must be a string");
      info[name] = a[name].get<std::string>();
    }
  if (a.contains("tags")) {
    ordered_json tags = ordered_json::array();
    if (!a["tags"].is_array())
      throw tool_error("invalid_argument", "'tags' must be an array of strings");
    for (const auto& t : a["tags"])
      tags.push_back(t.get<std::string>());
    info["tags"] = tags;
  }
  if (!info.empty())
    doc["info"] = info;

  std::vector<file_change> changes;
  if (a.contains("guide")) {
    const std::string text = require_string(a, "guide");
    if (text.size() > kMaxGuideBytes)
      throw tool_error("out_of_range", "the guide is limited to 16 KiB");
    const std::string named = doc.contains("guide") && doc["guide"].is_string() ? doc["guide"].get<std::string>() : "";
    const fs::path rel = fs::path(named.empty() ? "GUIDE.md" : named).lexically_normal();
    if (rel.is_absolute() || rel.has_root_name() || *rel.begin() == "..")
      throw tool_error("protected", "the manifest's guide is outside the project");
    const fs::path file = manifest.parent_path() / rel;
    const auto old = read_text_file(file);
    if (old && (named.empty() || old->size() > kMaxGuideBytes))
      throw tool_error("protected", named.empty() ? "GUIDE.md exists but genie.project does not name it as the guide"
                                                  : "the guide is longer than you can read; ask the user to edit it");
    changes.push_back({file, old, text});
    doc["guide"] = rel.generic_string();
  }
  changes.push_back({manifest, before, doc.dump(2) + "\n"});

  auto cmd = std::make_unique<write_files_command>(std::move(changes), "Set project info");
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("internal", "the project edit was refused");
  return {{"info", json::parse(info.dump())}};
}

} // namespace

void register_project_tools(tool_registry& reg) {
  const json str = {{"type", "string"}};
  tool_def def;
  def.name = "set_project_info";
  def.description =
      "Record what the whole game is and how it is built, for later conversations: get_project_context returns it. "
      "Given fields replace the old ones, so read them first. \"guide\" is a Markdown document (16 KiB) for design "
      "decisions and conventions. Undoable.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"description", str}, {"tags", {{"type", "array"}, {"items", str}}}, {"notes", str}, {"guide", str}}}};
  def.kind = tool_kind::edit;
  def.destructive = true;
  def.default_label = "Set project info";
  def.fn = set_project_info;
  reg.add(def);
}

} // namespace bdg::genie::mcp
