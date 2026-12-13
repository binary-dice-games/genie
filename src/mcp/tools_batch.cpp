// MIT License © 2026 Binary Dice Games
/// @file tools_batch.cpp
/// @brief The `batch` tool: several edit operations as one atomic undo step
///        (spec/22_mcp_server/DESIGN.md section 5.2).
#include "src/mcp/tool_registry.hpp"

#include "src/editor/editor_manager.hpp"

#include <regex>

namespace bdg::genie::mcp {

namespace {

/// @brief Follow a dotted/indexed path such as `ids[2]` or `id` in @p v.
const json* follow(const json& v, const std::string& path) {
  const json* cur = &v;
  size_t i = 0;
  while (i < path.size()) {
    if (path[i] == '.') {
      ++i;
      continue;
    }
    if (path[i] == '[') {
      auto end = path.find(']', i);
      if (end == std::string::npos || !cur->is_array())
        return nullptr;
      size_t idx = std::stoul(path.substr(i + 1, end - i - 1));
      if (idx >= cur->size())
        return nullptr;
      cur = &(*cur)[idx];
      i = end + 1;
      continue;
    }
    size_t j = i;
    while (j < path.size() && path[j] != '.' && path[j] != '[')
      ++j;
    auto key = path.substr(i, j - i);
    if (!cur->is_object() || !cur->contains(key))
      return nullptr;
    cur = &(*cur)[key];
    i = j;
  }
  return cur;
}

/// @brief Replace every string `"$<n>.<path>"` in @p v with the value from
///        the n-th earlier result.
json resolve_refs(const json& v, const std::vector<json>& results) {
  static const std::regex ref_re(R"(^\$(\d+)\.(.+)$)");
  if (v.is_string()) {
    std::smatch m;
    const std::string s = v.get<std::string>();
    if (std::regex_match(s, m, ref_re)) {
      size_t n = std::stoul(m[1]);
      if (n >= results.size())
        throw tool_error("invalid_argument", "reference '" + s + "' points at an operation that has not run yet");
      const json* found = follow(results[n], m[2]);
      if (!found)
        throw tool_error("invalid_argument", "reference '" + s + "' does not exist in that operation's result");
      return *found;
    }
    return v;
  }
  if (v.is_array()) {
    json out = json::array();
    for (const auto& e : v)
      out.push_back(resolve_refs(e, results));
    return out;
  }
  if (v.is_object()) {
    json out = json::object();
    for (const auto& [k, e] : v.items())
      out[k] = resolve_refs(e, results);
    return out;
  }
  return v;
}

} // namespace

void register_batch_tool(tool_registry& reg) {
  tool_def d;
  d.name = "batch";
  d.description =
      "Run several edit tools as ONE atomic undo step: if any operation fails, all earlier ones are rolled back. "
      "operations: [{tool, arguments}]. Later operations may use values from earlier results with strings like "
      "\"$0.id\" or \"$3.ids[2]\" (operation index, then a path into its result).";
  d.input_schema = {
      {"type", "object"},
      {"properties",
       {{"operations",
         {{"type", "array"},
          {"items",
           {{"type", "object"},
            {"properties", {{"tool", {{"type", "string"}}}, {"arguments", {{"type", "object"}}}}},
            {"required", json::array({"tool"})}}}}},
        {"label", {{"type", "string"}, {"description", "Undo entry text, shown as \"AI: <label>\"."}}},
        {"expected_revision", {{"type", "integer"}}}}},
      {"required", json::array({"operations"})}};
  d.kind = tool_kind::edit;
  d.default_label = "Batch";
  d.destructive = true;
  tool_registry* registry = &reg;
  d.fn = [registry](tool_context& tc, const json& a) -> json {
    if (!a.contains("operations") || !a["operations"].is_array() || a["operations"].empty())
      throw tool_error("invalid_argument", "'operations' must be a non-empty array");
    std::vector<json> results;
    for (size_t i = 0; i < a["operations"].size(); ++i) {
      const json& op = a["operations"][i];
      try {
        if (!op.is_object() || !op.contains("tool") || !op["tool"].is_string())
          throw tool_error("invalid_argument", "each operation needs a 'tool' name");
        const std::string name = op["tool"].get<std::string>();
        const tool_def* def = registry->find(name);
        if (!def)
          throw tool_error("not_found", "unknown tool '" + name + "'");
        if (name == "batch" || def->kind == tool_kind::editor || def->waits)
          throw tool_error("invalid_argument", "tool '" + name + "' cannot run inside a batch");
        json args = op.contains("arguments") ? resolve_refs(op["arguments"], results) : json::object();
        results.push_back(registry->invoke(tc, name, args, true));
      } catch (const tool_error& e) {
        throw tool_error(
            e.code(),
            "operation " + std::to_string(i) + " failed: " + e.what() + " (nothing was changed)",
            e.hint());
      }
    }
    return {{"results", results}};
  };
  reg.add(std::move(d));
}

} // namespace bdg::genie::mcp
