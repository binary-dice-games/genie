// MIT License © 2026 Binary Dice Games
/// @file prefab_instance_component.cpp
/// @brief Registers PrefabInstanceComponent and implements its record lists.
#include "src/scene/prefab_instance_component.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bison::key_t list_key(override_kind kind) {
  switch (kind) {
    case override_kind::field:
      return "overrides"_key;
    case override_kind::added_component:
      return "added_components"_key;
    case override_kind::removed_component:
      return "removed_components"_key;
  }
  return "overrides"_key;
}

} // namespace

bool override_record::operator==(const override_record& o) const {
  if (path.size() != o.path.size() || component.id != o.component.id ||
      field.id != o.field.id)
    return false;
  for (size_t i = 0; i < path.size(); ++i)
    if (path[i].id != o.path[i].id)
      return false;
  return true;
}

std::string format_override_record(const override_record& r, bool with_field) {
  std::string path;
  for (const auto& p : r.path)
    path += (path.empty() ? "" : "/") + codec_key_name(p);
  if (path.empty())
    path = ".";
  std::string out = path + " " +
      (r.component.id == 0U ? std::string("-") : codec_key_name(r.component));
  if (with_field)
    out += " " + codec_key_name(r.field);
  return out;
}

std::optional<override_record> parse_override_record(
    const std::string& line,
    bool with_field) {
  std::istringstream in(line);
  std::string path, comp, fld;
  if (!(in >> path >> comp))
    return std::nullopt;
  if (with_field && !(in >> fld))
    return std::nullopt;
  override_record r;
  if (path != ".") {
    size_t start = 0;
    while (start <= path.size()) {
      size_t slash = path.find('/', start);
      std::string part = path.substr(
          start,
          slash == std::string::npos ? std::string::npos : slash - start);
      if (part.empty())
        return std::nullopt;
      r.path.push_back(codec_parse_key(part));
      if (slash == std::string::npos)
        break;
      start = slash + 1;
    }
  }
  if (comp != "-")
    r.component = codec_parse_key(comp);
  if (with_field)
    r.field = codec_parse_key(fld);
  return r;
}

std::string prefab_instance_component::prefab_path() const {
  return get_as<std::string>("prefab"_key, std::string{});
}

std::vector<override_record> prefab_instance_component::records(
    override_kind kind) const {
  std::vector<override_record> out;
  const bool with_field = kind == override_kind::field;
  std::istringstream in(get_as<std::string>(list_key(kind), std::string{}));
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty())
      continue;
    if (auto r = parse_override_record(line, with_field))
      out.push_back(std::move(*r));
  }
  return out;
}

void prefab_instance_component::set_records(
    override_kind kind,
    const std::vector<override_record>& records) {
  const bool with_field = kind == override_kind::field;
  std::vector<std::string> lines;
  for (const auto& r : records)
    lines.push_back(format_override_record(r, with_field));
  // Sorted, so the list (and the .prefab file holding it) is deterministic.
  std::sort(lines.begin(), lines.end());
  lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
  std::string text;
  for (const auto& l : lines)
    text += l + "\n";
  (*this)[list_key(kind)] = text;
}

bool prefab_instance_component::has_record(
    override_kind kind,
    const override_record& r) const {
  auto all = records(kind);
  return std::find(all.begin(), all.end(), r) != all.end();
}

bool prefab_instance_component::add_record(
    override_kind kind,
    const override_record& r) {
  auto all = records(kind);
  if (std::find(all.begin(), all.end(), r) != all.end())
    return false;
  all.push_back(r);
  set_records(kind, all);
  return true;
}

bool prefab_instance_component::remove_record(
    override_kind kind,
    const override_record& r) {
  auto all = records(kind);
  auto it = std::find(all.begin(), all.end(), r);
  if (it == all.end())
    return false;
  all.erase(it);
  set_records(kind, all);
  return true;
}

std::unordered_set<hash_t> prefab_instance_component::synced_nodes() const {
  std::unordered_set<hash_t> out;
  std::istringstream in(get_as<std::string>("synced_nodes"_key, std::string{}));
  std::string tok;
  while (in >> tok)
    out.insert(codec_parse_key(tok).id);
  return out;
}

void prefab_instance_component::set_synced_nodes(
    const std::unordered_set<hash_t>& ids) {
  std::vector<hash_t> sorted(ids.begin(), ids.end());
  std::sort(sorted.begin(), sorted.end());
  std::string text;
  for (hash_t id : sorted)
    text += (text.empty() ? "" : " ") + codec_key_name(bison::key_t{id});
  (*this)["synced_nodes"_key] = text;
}

prefab_instance_component* find_prefab_instance(const object& obj) {
  return dynamic_cast<prefab_instance_component*>(
      obj.find_component("PrefabInstanceComponent"_key));
}

void register_prefab_instance_component() {
  auto proto = dynamic_ptr{"PrefabInstanceComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("prefab"));
  proto->addField(
      "prefab"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Prefab"),
          attr<Description>(
              "Sandbox path of the .prefab asset this object is an instance of."),
          attr<Category>("Prefab"),
          attr<ScriptReadOnly>()});
  proto->addField(
      "synced_revision"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Synced Revision"),
          attr<Description>(
              "Expanded prefab revision this instance was last updated from."),
          attr<Category>("Prefab"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "synced_nodes"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Synced Nodes"),
          attr<Description>(
              "Prefab node ids this instance owned at its last sync, space-separated."),
          attr<Category>("Prefab"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "overrides"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Overrides"),
          attr<Description>(
              "Overridden fields, one \"<path> <component> <field>\" per line."),
          attr<Category>("Prefab"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "added_components"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Added Components"),
          attr<Description>(
              "Components this instance added, one \"<path> <component>\" per line."),
          attr<Category>("Prefab"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "removed_components"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Removed Components"),
          attr<Description>(
              "Prefab components this instance removed, one \"<path> <component>\" per line."),
          attr<Category>("Prefab"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Prefab Instance"));
  // Managed by prefab_manager, never added by hand: kept out of the
  // Inspector's Add Component picker.
  (*proto)[dynamic::CLASS].addAttribute(attr<Hidden>());
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Prefab"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<EditorIcon>(genie_icon("prefab"), 1));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Links this object to a .prefab asset and records which values this instance "
      "overrides (spec/24_prefabs). Managed by prefab_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<prefab_instance_component>(
          "genie"_key, "PrefabInstanceComponent"_key));
}

} // namespace bdg::genie
