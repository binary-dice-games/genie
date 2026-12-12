// MIT License © 2026 Binary Dice Games
/**
 * @file tools_strings.cpp
 * @brief The localization MCP tools: `list_strings`, `get_string`,
 *        `set_string` and `preview_language` (spec/44_game_ui/DESIGN.md
 *        section 10). Strings are edited in the project's `.lang` sources and
 *        rebaked, one undo step per edit.
 */
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/string_sources.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/server/genie_context.hpp"

#include <i18n/translations.hpp>

#include <set>
#include <string>

namespace bdg::genie::mcp {

namespace {

std::filesystem::path assets_dir_of(tool_context& tc) {
  if (!tc.ctx.asset_manager || tc.ctx.asset_manager->source_dir().empty())
    throw tool_error("not_supported", "this session has no asset source directory");
  return tc.ctx.asset_manager->source_dir();
}

/// The bare key of "$$KEY" or "KEY".
std::string bare_key(const json& a) {
  std::string key = a.at("key").get<std::string>();
  if (key.rfind("$$", 0) == 0)
    key.erase(0, 2);
  if (key.empty())
    throw tool_error("invalid_argument", "\"key\" is empty");
  return key;
}

std::set<std::string> languages_of(const std::vector<string_source>& sources) {
  std::set<std::string> out;
  for (const auto& s : sources)
    out.insert(s.language);
  return out;
}

std::string default_language(tool_context& tc) {
  return tc.ctx.localization_manager ? tc.ctx.localization_manager->default_language() : std::string{"en"};
}

json list_strings(tool_context& tc, const json& a) {
  const auto sources = find_string_sources(assets_dir_of(tc));
  const std::string def = default_language(tc);
  const std::string language = a.value("language", def);
  const std::string prefix = a.value("prefix", std::string{});
  const auto base = read_language_strings(sources, def);
  const auto lang = read_language_strings(sources, language);
  json entries = json::array();
  std::set<std::string> keys;
  for (const auto& [k, v] : base.values)
    keys.insert(k);
  for (const auto& [k, v] : lang.values)
    keys.insert(k);
  for (const auto& key : keys) {
    if (key.rfind(prefix, 0) != 0)
      continue;
    json e = {{"key", key}};
    if (auto it = lang.values.find(key); it != lang.values.end())
      e["value"] = it->second;
    else
      e["missing"] = true;
    if (language != def)
      if (auto it = base.values.find(key); it != base.values.end())
        e["default"] = it->second;
    entries.push_back(std::move(e));
  }
  json sources_json = json::array();
  for (const auto& s : sources)
    sources_json.push_back({{"language", s.language}, {"file", s.file.lexically_relative(assets_dir_of(tc)).generic_string()}});
  return {{"language", language}, {"default_language", def}, {"languages", languages_of(sources)},
      {"strings", entries}, {"sources", sources_json}};
}

json get_string(tool_context& tc, const json& a) {
  const std::string key = bare_key(a);
  const auto sources = find_string_sources(assets_dir_of(tc));
  json values = json::object();
  for (const auto& language : languages_of(sources)) {
    const auto strings = read_language_strings(sources, language);
    if (auto it = strings.values.find(key); it != strings.values.end())
      values[language] = it->second;
  }
  json result = {{"key", key}, {"values", values}};
  if (tc.ctx.localization_manager)
    result["displayed"] = tc.ctx.localization_manager->translate("$$" + key);
  return result;
}

json set_string(tool_context& tc, const json& a) {
  const std::string key = bare_key(a);
  for (char c : key)
    if (c == '=' || c == '\n' || c == '#' || c == ';' || c == ' ')
      throw tool_error("invalid_argument", "a key cannot contain spaces, '=', '#', ';' or newlines");
  const std::string language = a.value("language", default_language(tc));
  std::optional<std::string> value;
  if (a.contains("value") && !a["value"].is_null())
    value = a["value"].get<std::string>();
  std::unique_ptr<editor_command> cmd;
  try {
    cmd = make_set_string_command(assets_dir_of(tc), language, key, value);
  } catch (const std::runtime_error& e) {
    throw tool_error("not_found", e.what(), "Add the language's .lang file to the strings .meta sources first.");
  }
  if (!tc.em.execute(tc.ctx, std::move(cmd)))
    throw tool_error("internal", "the string edit was refused");
  json result = {{"key", key}, {"language", language}};
  if (value)
    result["value"] = *value;
  else
    result["removed"] = true;
  return result;
}

json preview_language(tool_context& tc, const json& a) {
  auto* lm = tc.ctx.localization_manager.get();
  if (!lm)
    throw tool_error("not_supported", "this session has no localization manager");
  const std::string code = a.at("language").get<std::string>();
  if (!wish::is_valid_language_code(code))
    throw tool_error("invalid_argument", "invalid language code \"" + code + "\"");
  lm->set_language(code);
  return {{"language", lm->language()}, {"requested", code}};
}

json str_prop(const char* description) {
  return {{"type", "string"}, {"description", description}};
}

} // namespace

void register_string_tools(tool_registry& reg) {
  tool_def def;
  def.name = "list_strings";
  def.description =
      "Localized strings of the project's .lang sources (spec/44 section 7): every key with its value in a "
      "language (default: the project default), the default-language text and which keys are missing.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"language", str_prop("Language code (default: the project default)")},
                         {"prefix", str_prop("Only keys starting with this, e.g. MENU_")}}}};
  def.kind = tool_kind::query;
  def.fn = list_strings;
  reg.add(def);

  def = {};
  def.name = "get_string";
  def.description = "One string key's value in every shipped language, and its text in the current language.";
  def.input_schema = {{"type", "object"}, {"properties", {{"key", str_prop("KEY or $$KEY")}}}, {"required", {"key"}}};
  def.kind = tool_kind::query;
  def.fn = get_string;
  reg.add(def);

  def = {};
  def.name = "set_string";
  def.description =
      "Set (or with value null remove) a string in a language's .lang source, rebake the strings and update "
      "every displayed text. One undo step.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"key", str_prop("KEY or $$KEY")}, {"language", str_prop("Language code (default: project default)")},
                         {"value", {{"type", {"string", "null"}}, {"description", "The text; \\n for a new line"}}}}},
      {"required", {"key", "value"}}};
  def.kind = tool_kind::edit;
  def.default_label = "Set string";
  def.fn = set_string;
  reg.add(def);

  def = {};
  def.name = "preview_language";
  def.description = "Switch the session's language (e.g. \"es\", or \"qps\" for pseudo-localization) so every "
                    "text re-resolves; screenshots then show it.";
  def.input_schema = {{"type", "object"}, {"properties", {{"language", str_prop("Language code")}}},
      {"required", {"language"}}};
  def.kind = tool_kind::editor;
  def.fn = preview_language;
  reg.add(def);
}

} // namespace bdg::genie::mcp
