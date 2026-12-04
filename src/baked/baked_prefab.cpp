// MIT License © 2026 Binary Dice Games
/// @file baked_prefab.cpp
#include "src/baked/baked_prefab.hpp"
#include "src/baked/baked_tree.hpp"

#include <limits>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kPrefabFormat{{'G', 'P', 'F', 'B'}, kPrefabBakedVersion, "prefab"};

/// Kinds of a field value record; the inverse of each is in value_json().
enum value_kind : int32_t { Bool, Int, Float, String, IntArray, FloatArray, Key, Bison, KindCount };

[[noreturn]] void invalid(const std::string& where, const std::string& what) {
  throw std::runtime_error("prefab: " + where + ": " + what);
}

bool is_int32(const json& v) {
  if (v.is_number_unsigned())
    return v.get<uint64_t>() <= static_cast<uint64_t>(std::numeric_limits<int32_t>::max());
  if (v.is_number_integer()) {
    const int64_t i = v.get<int64_t>();
    return i >= std::numeric_limits<int32_t>::min() && i <= std::numeric_limits<int32_t>::max();
  }
  return false;
}

value_kind kind_of(const json& v, const std::string& where) {
  if (v.is_boolean())
    return Bool;
  if (v.is_number_integer()) {
    if (!is_int32(v))
      invalid(where, "integer out of 32-bit range");
    return Int;
  }
  if (v.is_number_float())
    return Float;
  if (v.is_string())
    return String;
  if (v.is_array()) {
    bool all_int = !v.empty();
    for (const json& e : v) {
      if (!e.is_number())
        invalid(where, "array element is not a number");
      if (!is_int32(e))
        all_int = false;
    }
    return all_int ? IntArray : FloatArray;
  }
  if (v.is_object() && v.size() == 1) {
    if (auto it = v.find("$key"); it != v.end() && it->is_string())
      return Key;
    if (auto it = v.find("$bison"); it != v.end() && it->is_string())
      return Bison;
  }
  invalid(where, "unsupported value (expected bool, number, string, number array, $key or $bison)");
}

void validate_fields(const json& node, const std::string& where) {
  auto it = node.find("fields");
  if (it == node.end())
    return;
  if (!it->is_object())
    invalid(where, "\"fields\" must be an object");
  for (const auto& [name, value] : it->items())
    kind_of(value, where + " field \"" + name + "\"");
}

void validate_string(const json& node, const char* key, const std::string& where) {
  if (auto it = node.find(key); it != node.end() && !it->is_string())
    invalid(where, std::string{"\""} + key + "\" must be a string");
}

void validate_node(const json& node, const std::string& where) {
  if (!node.is_object())
    invalid(where, "a node must be an object");
  validate_string(node, "class", where);
  validate_string(node, "key", where);
  if (auto n = node.find("node"); n != node.end())
    kind_of(*n, where + " \"node\"");
  validate_fields(node, where);
  if (auto cs = node.find("components"); cs != node.end()) {
    if (!cs->is_array())
      invalid(where, "\"components\" must be an array");
    for (size_t i = 0; i < cs->size(); ++i) {
      const json& c = (*cs)[i];
      const std::string cw = where + " component " + std::to_string(i);
      if (!c.is_object())
        invalid(cw, "a component must be an object");
      validate_string(c, "class", cw);
      validate_string(c, "key", cw);
      validate_fields(c, cw);
    }
  }
  if (auto ch = node.find("children"); ch != node.end()) {
    if (!ch->is_array())
      invalid(where, "\"children\" must be an array");
    for (size_t i = 0; i < ch->size(); ++i)
      validate_node((*ch)[i], where + " child " + std::to_string(i));
  }
}

// ── Encode ───────────────────────────────────────────────────────────────────

void set_value(dynamic& n, const json& v) {
  const value_kind kind = kind_of(v, "value");
  n[key_t{"kind"}] = static_cast<int32_t>(kind);
  switch (kind) {
  case Bool:
    n[key_t{"v"}] = v.get<bool>();
    break;
  case Int:
    n[key_t{"v"}] = v.get<int32_t>();
    break;
  case Float:
    n[key_t{"v"}] = v.get<float>();
    break;
  case String:
    n[key_t{"v"}] = v.get<std::string>();
    break;
  case IntArray: {
    std::vector<int32_t> out;
    for (const json& e : v)
      out.push_back(e.get<int32_t>());
    n[key_t{"v"}] = std::move(out);
    break;
  }
  case FloatArray: {
    std::vector<float> out;
    for (const json& e : v)
      out.push_back(e.get<float>());
    n[key_t{"v"}] = std::move(out);
    break;
  }
  case Key:
    n[key_t{"v"}] = v["$key"].get<std::string>();
    break;
  case Bison:
    n[key_t{"v"}] = v["$bison"].get<std::string>();
    break;
  case KindCount:
    break;
  }
}

dynamic_ptr fields_node(const json& node) {
  std::vector<std::pair<std::string, json>> items;
  if (auto it = node.find("fields"); it != node.end())
    for (const auto& [name, value] : it->items())
      items.emplace_back(name, value);
  return make_list(items, [](const auto& item) {
    auto n = baked::node();
    (*n)[key_t{"name"}] = item.first;
    set_value(*n, item.second);
    return n;
  });
}

void set_identity(dynamic& n, const json& node, const char* default_class) {
  n[key_t{"class"}] = node.value("class", std::string{default_class});
  if (auto k = node.find("key"); k != node.end())
    n[key_t{"key"}] = k->get<std::string>();
}

dynamic_ptr encode_node(const json& node) {
  auto n = baked::node();
  set_identity(*n, node, "Object");
  if (auto id = node.find("node"); id != node.end()) {
    auto v = baked::node();
    set_value(*v, *id);
    (*n)[key_t{"node"}] = v;
  }
  (*n)[key_t{"fields"}] = fields_node(node);
  std::vector<json> comps, children;
  if (auto cs = node.find("components"); cs != node.end())
    comps.assign(cs->begin(), cs->end());
  if (auto ch = node.find("children"); ch != node.end())
    children.assign(ch->begin(), ch->end());
  (*n)[key_t{"components"}] = make_list(comps, [](const json& c) {
    auto cn = baked::node();
    set_identity(*cn, c, "");
    (*cn)[key_t{"fields"}] = fields_node(c);
    return cn;
  });
  (*n)[key_t{"children"}] = make_list(children, [](const json& c) { return encode_node(c); });
  return n;
}

// ── Decode ───────────────────────────────────────────────────────────────────

json value_json(const dynamic& n) {
  const int32_t kind = get<int32_t>(n, "kind");
  switch (kind) {
  case Bool:
    return get<bool>(n, "v");
  case Int:
    return get<int32_t>(n, "v");
  case Float:
    return get<float>(n, "v");
  case String:
    return get<std::string>(n, "v");
  case IntArray:
    return get<std::vector<int32_t>>(n, "v");
  case FloatArray:
    return get<std::vector<float>>(n, "v");
  case Key:
    return json{{"$key", get<std::string>(n, "v")}};
  case Bison:
    return json{{"$bison", get<std::string>(n, "v")}};
  default:
    malformed("value kind");
  }
}

json fields_json(const dynamic& n) {
  json out = json::object();
  read_list(n, "fields", [&](const dynamic& f) { out[get<std::string>(f, "name")] = value_json(f); });
  return out;
}

void read_identity(json& out, const dynamic& n) {
  out["class"] = get<std::string>(n, "class");
  if (n.findField(key_t{"key"}))
    out["key"] = get<std::string>(n, "key");
}

json decode_node(const dynamic& n, int depth) {
  if (depth > 256)
    malformed("tree: nesting too deep");
  json out = json::object();
  read_identity(out, n);
  if (n.findField(key_t{"node"}))
    out["node"] = value_json(child(n, "node"));
  out["fields"] = fields_json(n);
  json comps = json::array();
  read_list(n, "components", [&](const dynamic& c) {
    json cj = json::object();
    read_identity(cj, c);
    cj["fields"] = fields_json(c);
    comps.push_back(std::move(cj));
  });
  out["components"] = std::move(comps);
  json children = json::array();
  read_list(n, "children", [&](const dynamic& c) { children.push_back(decode_node(c, depth + 1)); });
  out["children"] = std::move(children);
  return out;
}

} // namespace

void validate_prefab_document(const json& doc) {
  if (!doc.is_object() || !doc.contains("genie_prefab") || !doc.contains("root"))
    throw std::runtime_error("prefab: not a prefab document (missing \"genie_prefab\" or \"root\")");
  if (!doc["genie_prefab"].is_number_integer() || doc["genie_prefab"].get<int64_t>() < 1 ||
      doc["genie_prefab"].get<int64_t>() > kPrefabDocumentVersion)
    throw std::runtime_error("prefab: unsupported format version");
  validate_node(doc["root"], "root");
}

json prefab_document_from_text(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("prefab: malformed JSON: ") + e.what());
  }
  validate_prefab_document(doc);
  return doc;
}

std::vector<uint8_t> encode_prefab(const json& doc) {
  validate_prefab_document(doc);
  auto root = node();
  (*root)[key_t{"genie_prefab"}] = doc["genie_prefab"].get<int32_t>();
  (*root)[key_t{"root"}] = encode_node(doc["root"]);
  return write(kPrefabFormat, *root);
}

json decode_prefab(const uint8_t* bytes, size_t size) {
  return decode(kPrefabFormat, bytes, size, [](const dynamic& root) {
    json doc = json::object();
    doc["genie_prefab"] = get<int32_t>(root, "genie_prefab");
    doc["root"] = decode_node(child(root, "root"), 0);
    return doc;
  });
}

} // namespace bdg::genie::baked
