// MIT License © 2026 Binary Dice Games
/// @file baked_prefab.cpp
#include "src/baked/baked_prefab.hpp"
#include "src/baked/baked_scene.hpp"
#include "src/baked/baked_tree.hpp"

#include <charconv>
#include <limits>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kPrefabFormat{{'G', 'P', 'F', 'B'}, kPrefabBakedVersion, "prefab"};
constexpr format kSceneFormat{{'G', 'S', 'C', 'N'}, kSceneBakedVersion, "scene"};

/// Kinds of a field value record; the inverse of each is in value_json().
enum value_kind : int32_t {
  Bool,
  Int,
  Float,
  String,
  IntArray,
  FloatArray,
  Key,
  Bison,
  List,
  Obj,
  Ints,
  KindCount
};

/// Deepest nesting a document may have (objects and nested values).
constexpr int kMaxDepth = 256;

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

value_kind kind_of(const json& v, const std::string& where, int depth = 0) {
  if (depth > kMaxDepth)
    invalid(where, "nesting too deep");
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
    if (auto it = v.find("$ints"); it != v.end() && it->is_string()) {
      try {
        int_runs_from_text(it->get_ref<const std::string&>());
      } catch (const std::exception& e) {
        invalid(where, e.what());
      }
      return Ints;
    }
    if (auto it = v.find("$ints"); it != v.end() && it->is_array()) {
      for (const json& e : *it)
        if (!is_int32(e))
          invalid(where, "\"$ints\" element is not a 32-bit integer");
      return Ints;
    }
    if (auto it = v.find("$list"); it != v.end() && it->is_array()) {
      for (const json& e : *it)
        kind_of(e, where, depth + 1);
      return List;
    }
    if (auto it = v.find("$obj"); it != v.end() && (it->is_null() || it->is_object())) {
      if (it->is_object()) {
        if (auto c = it->find("class"); c != it->end() && !c->is_string())
          invalid(where, "\"class\" must be a string");
        if (auto f = it->find("fields"); f != it->end()) {
          if (!f->is_object())
            invalid(where, "\"fields\" must be an object");
          for (const auto& [name, value] : f->items())
            kind_of(value, where + "." + name, depth + 1);
        }
      }
      return Obj;
    }
  }
  invalid(where, "unsupported value (expected bool, number, string, number array, $key, $ints, $list, $obj or $bison)");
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
  validate_string(node, "id", where);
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

dynamic_ptr fields_list(const json& fields);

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
  case List: {
    const std::vector<json> items(v["$list"].begin(), v["$list"].end());
    n[key_t{"v"}] = make_list(items, [](const json& item) {
      auto e = baked::node();
      set_value(*e, item);
      return e;
    });
    break;
  }
  case Obj: {
    const json& obj = v["$obj"];
    if (obj.is_null())
      break; // no "v": an empty pointer
    auto o = baked::node();
    if (auto c = obj.find("class"); c != obj.end())
      (*o)[key_t{"class"}] = c->get<std::string>();
    (*o)[key_t{"fields"}] = fields_list(obj.value("fields", json::object()));
    n[key_t{"v"}] = o;
    break;
  }
  case Ints: {
    if (v["$ints"].is_string()) {
      n[key_t{"v"}] = int_runs_from_text(v["$ints"].get_ref<const std::string&>());
      break;
    }
    std::vector<int32_t> out;
    for (const json& e : v["$ints"])
      out.push_back(e.get<int32_t>());
    n[key_t{"v"}] = std::move(out);
    break;
  }
  case KindCount:
    break;
  }
}

dynamic_ptr fields_list(const json& fields) {
  std::vector<std::pair<std::string, json>> items;
  for (const auto& [name, value] : fields.items())
    items.emplace_back(name, value);
  return make_list(items, [](const auto& item) {
    auto n = baked::node();
    (*n)[key_t{"name"}] = item.first;
    set_value(*n, item.second);
    return n;
  });
}

dynamic_ptr fields_node(const json& node) {
  return fields_list(node.value("fields", json::object()));
}

void set_identity(dynamic& n, const json& node, const char* default_class) {
  n[key_t{"class"}] = node.value("class", std::string{default_class});
  if (auto k = node.find("key"); k != node.end())
    n[key_t{"key"}] = k->get<std::string>();
  if (auto id = node.find("id"); id != node.end())
    n[key_t{"id"}] = id->get<std::string>();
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

json fields_json(const dynamic& n, int depth);

json value_json(const dynamic& n, int depth = 0) {
  if (depth > kMaxDepth)
    malformed("tree: nesting too deep");
  const int32_t kind = get<int32_t>(n, "kind");
  switch (kind) {
  case Bool:
    return get<bool>(n, "v");
  case Int:
    return get<int32_t>(n, "v");
  case Float:
    return short_double(get<float>(n, "v"));
  case String:
    return get<std::string>(n, "v");
  case IntArray:
    return get<std::vector<int32_t>>(n, "v");
  case FloatArray: {
    json arr = json::array();
    for (float f : get<std::vector<float>>(n, "v"))
      arr.push_back(short_double(f));
    return arr;
  }
  case Key:
    return json{{"$key", get<std::string>(n, "v")}};
  case Bison:
    return json{{"$bison", get<std::string>(n, "v")}};
  case List: {
    json arr = json::array();
    read_list(n, "v", [&](const dynamic& e) { arr.push_back(value_json(e, depth + 1)); });
    return json{{"$list", std::move(arr)}};
  }
  case Obj: {
    if (!n.findField(key_t{"v"}))
      return json{{"$obj", nullptr}};
    const dynamic& o = child(n, "v");
    json obj = json::object();
    if (o.findField(key_t{"class"}))
      obj["class"] = get<std::string>(o, "class");
    obj["fields"] = fields_json(o, depth + 1);
    return json{{"$obj", std::move(obj)}};
  }
  case Ints:
    return ints_value(get<std::vector<int32_t>>(n, "v"));
  default:
    malformed("value kind");
  }
}

json fields_json(const dynamic& n, int depth) {
  json out = json::object();
  read_list(n, "fields", [&](const dynamic& f) { out[get<std::string>(f, "name")] = value_json(f, depth); });
  return out;
}

void read_identity(json& out, const dynamic& n) {
  out["class"] = get<std::string>(n, "class");
  if (n.findField(key_t{"key"}))
    out["key"] = get<std::string>(n, "key");
  if (n.findField(key_t{"id"}))
    out["id"] = get<std::string>(n, "id");
}

json decode_node(const dynamic& n, int depth) {
  if (depth > 256)
    malformed("tree: nesting too deep");
  json out = json::object();
  read_identity(out, n);
  if (n.findField(key_t{"node"}))
    out["node"] = value_json(child(n, "node"));
  out["fields"] = fields_json(n, 0);
  json comps = json::array();
  read_list(n, "components", [&](const dynamic& c) {
    json cj = json::object();
    read_identity(cj, c);
    cj["fields"] = fields_json(c, 0);
    comps.push_back(std::move(cj));
  });
  out["components"] = std::move(comps);
  json children = json::array();
  read_list(n, "children", [&](const dynamic& c) { children.push_back(decode_node(c, depth + 1)); });
  out["children"] = std::move(children);
  return out;
}

/// A scene document as one node tree: the layers are the root's children and
/// their objects theirs, so scenes share the prefab's node records.
json scene_tree(const json& doc) {
  if (!doc.is_object() || !doc.contains("genie_scene"))
    throw std::runtime_error("scene: not a scene document (missing \"genie_scene\")");
  if (!doc["genie_scene"].is_number_integer() || doc["genie_scene"].get<int64_t>() < 1 ||
      doc["genie_scene"].get<int64_t>() > kSceneDocumentVersion)
    throw std::runtime_error("scene: unsupported format version");
  json root = json::object();
  root["class"] = "Scene";
  root["fields"] = doc.value("fields", json::object());
  json layers = doc.value("layers", json::array());
  if (!layers.is_array())
    throw std::runtime_error("scene: \"layers\" must be an array");
  for (json& layer : layers) {
    if (!layer.is_object())
      throw std::runtime_error("scene: a layer must be an object");
    json objects = json::array();
    if (auto it = layer.find("objects"); it != layer.end()) {
      objects = std::move(*it);
      layer.erase("objects");
    }
    layer["children"] = std::move(objects);
  }
  root["children"] = std::move(layers);
  validate_node(root, "scene");
  return root;
}

} // namespace

std::string int_runs_text(const std::vector<int32_t>& values) {
  std::string out;
  for (size_t i = 0; i < values.size();) {
    size_t end = i + 1;
    while (end < values.size() && values[end] == values[i])
      ++end;
    if (!out.empty())
      out += ' ';
    out += std::to_string(values[i]);
    if (end - i > 1)
      out += '*' + std::to_string(end - i);
    i = end;
  }
  return out;
}

json ints_value(const std::vector<int32_t>& values) {
  constexpr size_t kMostListed = 16;
  if (values.size() > kMostListed)
    return json{{"$ints", int_runs_text(values)}};
  return json{{"$ints", values}};
}

std::vector<int32_t> int_runs_from_text(const std::string& text) {
  constexpr size_t kMostNumbers = size_t{1} << 24;
  const auto bad = [&] { return std::runtime_error("\"$ints\" text is not numbers and runs (\"0 7*3\")"); };
  std::vector<int32_t> out;
  const char* at = text.data();
  const char* const end = at + text.size();
  while (at != end) {
    int32_t value = 0;
    auto read = std::from_chars(at, end, value);
    if (read.ec != std::errc{})
      throw bad();
    at = read.ptr;
    uint32_t count = 1;
    if (at != end && *at == '*') {
      read = std::from_chars(at + 1, end, count);
      if (read.ec != std::errc{} || count == 0)
        throw bad();
      at = read.ptr;
    }
    if (count > kMostNumbers - out.size())
      throw std::runtime_error("\"$ints\" text has too many numbers");
    out.insert(out.end(), count, value);
    if (at == end)
      break;
    if (*at != ' ' || ++at == end)
      throw bad();
  }
  return out;
}

double short_double(float f) {
  char buf[32];
  const auto end = std::to_chars(buf, buf + sizeof buf, f).ptr;
  double out = f;
  std::from_chars(buf, end, out);
  return out;
}

void validate_scene_document(const json& doc) {
  scene_tree(doc);
}

json scene_document_from_text(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("scene: malformed JSON: ") + e.what());
  }
  validate_scene_document(doc);
  return doc;
}

std::vector<uint8_t> encode_scene(const json& doc) {
  const json tree = scene_tree(doc);
  auto root = node();
  (*root)[key_t{"genie_scene"}] = doc["genie_scene"].get<int32_t>();
  (*root)[key_t{"root"}] = encode_node(tree);
  return write(kSceneFormat, *root);
}

json decode_scene(const uint8_t* bytes, size_t size) {
  return decode(kSceneFormat, bytes, size, [](const dynamic& root) {
    json tree = decode_node(child(root, "root"), 0);
    for (json& layer : tree["children"]) {
      layer["objects"] = std::move(layer["children"]);
      layer.erase("children");
      layer.erase("components");
    }
    json doc = json::object();
    doc["genie_scene"] = get<int32_t>(root, "genie_scene");
    doc["fields"] = std::move(tree["fields"]);
    doc["layers"] = std::move(tree["children"]);
    return doc;
  });
}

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
