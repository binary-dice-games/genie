// MIT License © 2026 Binary Dice Games
/// @file tool_registry.cpp
/// @brief Implementation of tool_registry.
#include "src/editor/animation_session.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/mcp/tool_helpers.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/server/genie_context.hpp"

#include <optional>
#include <string>

namespace bdg::genie::mcp {

void tool_registry::add(tool_def def) {
  auto name = def.name;
  tools_[name] = std::move(def);
}

const tool_def* tool_registry::find(const std::string& name) const {
  auto it = tools_.find(name);
  return it == tools_.end() ? nullptr : &it->second;
}

json tool_registry::list() const {
  json out = json::array();
  for (const auto& [name, t] : tools_) {
    json annotations = {{"readOnlyHint", t.kind == tool_kind::query}};
    if (t.kind != tool_kind::query)
      annotations["destructiveHint"] = t.destructive;
    out.push_back({{"name", name},
                   {"description", t.description},
                   {"inputSchema", t.input_schema},
                   {"annotations", annotations}});
  }
  return out;
}

json tool_registry::invoke(tool_context& tc, const std::string& name, const json& args, bool nested) const {
  const tool_def* def = find(name);
  if (!def)
    throw tool_error("not_found", "unknown tool '" + name + "'");
  if (!args.is_object() && !args.is_null())
    throw tool_error("invalid_argument", "arguments must be an object");
  const json empty = json::object();
  const json& a = args.is_null() ? empty : args;
  // An object the user marked ReadOnly for agents is off limits (spec 31).
  if (def->kind == tool_kind::edit)
    check_agent_access(tc, a);

  if (def->kind != tool_kind::edit || nested) {
    if (def->kind == tool_kind::edit && nested && !tc.em.in_group())
      throw tool_error("internal", "nested edit outside a group");
    return def->fn(tc, a);
  }

  // Play mode only exists with an editor UI attached (its shell calls
  // enter_edit_mode()); a headless session simulates continuously.
  // An agent's edit would silently become keys (spec/37_animation_system).
  if (tc.ctx.animation_session && tc.ctx.animation_session->recording())
    throw tool_error("wrong_state", "the editor is recording an animation", "stop recording first");
  if (!tc.allow_play_edits && tc.em.ui_attached() &&
      tc.em.current_play_state(tc.ctx) != editor_manager::play_state::editing)
    throw tool_error(
        "wrong_state", "the editor is in play mode; edits would be discarded on stop", "call set_play_state with stop first");
  if (a.contains("expected_revision") && a["expected_revision"].is_number_unsigned() &&
      a["expected_revision"].get<uint64_t>() != tc.em.revision())
    throw tool_error(
        "stale_state",
        "the scene changed since revision " + std::to_string(a["expected_revision"].get<uint64_t>()),
        "current revision is " + std::to_string(tc.em.revision()) + "; re-read the state and retry");

  std::string label = a.value("label", def->default_label.empty() ? def->name : def->default_label);
  // Without an explicit label, a call that made one change is labelled by
  // that change (spec/29_undo_history section 7).
  std::optional<std::string> single_child_prefix;
  if (!a.contains("label"))
    single_child_prefix = "AI: ";
  if (!tc.em.begin_group("AI: " + label, single_child_prefix))
    throw tool_error("internal", "another command group is open");
  json result;
  try {
    result = def->fn(tc, a);
  } catch (...) {
    tc.em.abort_group(tc.ctx);
    throw;
  }
  tc.em.end_group();
  if (!result.is_object())
    result = {{"result", result}};
  result["revision"] = tc.em.revision();
  result["undo_label"] = tc.em.undo_description();
  return result;
}

} // namespace bdg::genie::mcp
