// MIT License © 2026 Binary Dice Games
/// @file tileset_asset.cpp
#include "src/assets/tileset_asset.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/server/genie_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;
using ojson = nlohmann::ordered_json;

// ── Enum <-> string ──────────────────────────────────────────────────────────

namespace {

const char* orientation_name(tile_orientation o) {
  switch (o) {
  case tile_orientation::Orthogonal:
    return "Orthogonal";
  case tile_orientation::Isometric:
    return "Isometric";
  case tile_orientation::Hexagonal:
    return "Hexagonal";
  }
  return "Orthogonal";
}

std::optional<tile_orientation> parse_orientation(const std::string& s) {
  if (s == "Orthogonal")
    return tile_orientation::Orthogonal;
  if (s == "Isometric")
    return tile_orientation::Isometric;
  if (s == "Hexagonal")
    return tile_orientation::Hexagonal;
  return std::nullopt;
}

const char* property_type_name(tile_property_type t) {
  switch (t) {
  case tile_property_type::Bool:
    return "bool";
  case tile_property_type::Int:
    return "int";
  case tile_property_type::Float:
    return "float";
  case tile_property_type::String:
    return "string";
  case tile_property_type::Key:
    return "key";
  case tile_property_type::FloatList:
    return "float_list";
  }
  return "bool";
}

std::optional<tile_property_type> parse_property_type(const std::string& s) {
  for (auto t : {tile_property_type::Bool, tile_property_type::Int, tile_property_type::Float,
           tile_property_type::String, tile_property_type::Key, tile_property_type::FloatList})
    if (s == property_type_name(t))
      return t;
  return std::nullopt;
}

/// @brief Whether @p v holds the alternative @p t stores.
bool value_matches(tile_property_type t, const tile_property_value& v) {
  switch (t) {
  case tile_property_type::Bool:
    return std::holds_alternative<bool>(v);
  case tile_property_type::Int:
    return std::holds_alternative<int32_t>(v);
  case tile_property_type::Float:
    return std::holds_alternative<float>(v);
  case tile_property_type::String:
  case tile_property_type::Key:
    return std::holds_alternative<std::string>(v);
  case tile_property_type::FloatList:
    return std::holds_alternative<std::vector<float>>(v);
  }
  return false;
}

/// @brief Converts @p v to type @p t where that is lossless enough (int to
///        float, float to int when integral); `std::nullopt` otherwise.
std::optional<tile_property_value> coerce(tile_property_type t, const tile_property_value& v) {
  if (value_matches(t, v))
    return v;
  if (t == tile_property_type::Float && std::holds_alternative<int32_t>(v))
    return tile_property_value{static_cast<float>(std::get<int32_t>(v))};
  if (t == tile_property_type::Int && std::holds_alternative<float>(v)) {
    float f = std::get<float>(v);
    if (std::floor(f) == f)
      return tile_property_value{static_cast<int32_t>(f)};
  }
  return std::nullopt;
}

// ── JSON readers (files, and method parameters via `params_json()`) ─────────

using json = nlohmann::json;

const json* member(const json& j, const char* name) {
  if (!j.is_object())
    return nullptr;
  auto it = j.find(name);
  return it == j.end() || it->is_null() ? nullptr : &*it;
}

std::optional<float> read_float(const json* j) {
  if (j && j->is_number())
    return j->get<float>();
  return std::nullopt;
}

std::optional<int32_t> read_int(const json* j) {
  if (j && j->is_number_integer())
    return j->get<int32_t>();
  if (j && j->is_number_float() && std::floor(j->get<double>()) == j->get<double>())
    return static_cast<int32_t>(j->get<double>());
  return std::nullopt;
}

std::optional<std::string> read_string(const json* j) {
  if (j && j->is_string())
    return j->get<std::string>();
  return std::nullopt;
}

std::optional<std::vector<float>> read_floats(const json* j) {
  if (!j || !j->is_array())
    return std::nullopt;
  std::vector<float> out;
  for (const auto& e : *j) {
    if (!e.is_number())
      return std::nullopt;
    out.push_back(e.get<float>());
  }
  return out;
}

std::optional<std::vector<int32_t>> read_ints(const json* j) {
  if (!j || !j->is_array())
    return std::nullopt;
  std::vector<int32_t> out;
  for (const auto& e : *j) {
    auto v = read_int(&e);
    if (!v)
      return std::nullopt;
    out.push_back(*v);
  }
  return out;
}

std::optional<tile_property_value> read_value(const json& j) {
  if (j.is_boolean())
    return j.get<bool>();
  if (j.is_number_integer())
    return j.get<int32_t>();
  if (j.is_number_float())
    return j.get<float>();
  if (j.is_string())
    return j.get<std::string>();
  if (auto v = read_floats(&j))
    return *v;
  return std::nullopt;
}

bool read_properties(const json* j, tile_property_map& out, std::string& error) {
  if (!j)
    return true;
  if (!j->is_object()) {
    error = "\"properties\" must be an object";
    return false;
  }
  for (auto it = j->begin(); it != j->end(); ++it) {
    auto v = read_value(it.value());
    if (!v) {
      error = "property \"" + it.key() + "\" has an unsupported value";
      return false;
    }
    out[it.key()] = *v;
  }
  return true;
}

bool read_pair_i(const json* j, std::array<int32_t, 2>& out) {
  if (!j)
    return true;
  auto v = read_ints(j);
  if (!v || v->size() != 2)
    return false;
  out = {(*v)[0], (*v)[1]};
  return true;
}

bool read_group(const json& d, tile_group& g, std::string& error) {
  if (auto id = read_int(member(d, "id")))
    g.id = *id;
  if (auto name = read_string(member(d, "name")))
    g.name = *name;
  if (auto kind = read_string(member(d, "kind"))) {
    if (*kind == "Terrain")
      g.kind = tile_group_kind::Terrain;
    else if (*kind == "Stamp" || *kind == "Unique")
      g.kind = tile_group_kind::Stamp;
    else {
      error = "group \"" + g.name + "\" has unknown kind \"" + *kind + "\"";
      return false;
    }
  }
  if (const json* c = member(d, "color")) {
    auto color = read_floats(c);
    if (!color || color->size() != 4) {
      error = "group \"" + g.name + "\" color must have 4 components";
      return false;
    }
    std::copy(color->begin(), color->end(), g.color.begin());
  }
  if (!read_pair_i(member(d, "size"), g.size) || !read_pair_i(member(d, "anchor"), g.anchor)) {
    error = "group \"" + g.name + "\" size/anchor must be two integers";
    return false;
  }
  if (!member(d, "anchor") && member(d, "size"))
    g.anchor = {0, g.size[1] - 1};
  if (const json* variants = member(d, "variants")) {
    if (!variants->is_array()) {
      error = "group \"" + g.name + "\" variants must be an array";
      return false;
    }
    g.variants.clear();
    for (const auto& v : *variants) {
      auto layout = read_ints(&v);
      if (!layout) {
        error = "group \"" + g.name + "\" has a malformed variant";
        return false;
      }
      g.variants.push_back(*layout);
    }
  }
  if (const json* w = member(d, "variant_weights")) {
    auto weights = read_floats(w);
    if (!weights) {
      error = "group \"" + g.name + "\" variant_weights must be numbers";
      return false;
    }
    g.variant_weights = *weights;
  }
  if (const json* props = member(d, "properties")) {
    g.properties.clear();
    if (!read_properties(props, g.properties, error))
      return false;
  }
  return true;
}

bool read_tile(const json& d, tile_def& t, std::string& error) {
  if (auto id = read_int(member(d, "id")))
    t.id = *id;
  if (auto image = read_string(member(d, "image")))
    t.image = *image;
  if (auto anim = read_string(member(d, "animation")))
    t.animation = *anim;
  if (auto rate = read_float(member(d, "frame_rate")))
    t.frame_rate = *rate;
  if (auto group = read_int(member(d, "group")))
    t.group = *group;
  if (const json* corners = member(d, "corners")) {
    auto c = read_ints(corners);
    if (!c) {
      error = "tile " + std::to_string(t.id) + " has malformed corners";
      return false;
    }
    t.corners = *c;
  }
  if (!read_pair_i(member(d, "stamp_cell"), t.stamp_cell)) {
    error = "tile " + std::to_string(t.id) + " stamp_cell must be two integers";
    return false;
  }
  if (auto w = read_float(member(d, "weight")))
    t.weight = *w;
  if (const json* props = member(d, "properties")) {
    t.properties.clear();
    if (!read_properties(props, t.properties, error))
      return false;
  }
  return true;
}

bool read_schema_entry(const json& d, tile_property_def& p, std::string& error) {
  p.name = read_string(member(d, "name")).value_or("");
  if (p.name.empty()) {
    error = "a property has no name";
    return false;
  }
  auto type = parse_property_type(read_string(member(d, "type")).value_or("string"));
  if (!type) {
    error = "property \"" + p.name + "\" has an unknown type";
    return false;
  }
  p.type = *type;
  std::optional<tile_property_value> dflt;
  if (const json* f = member(d, "default"))
    dflt = read_value(*f);
  if (!dflt) {
    switch (p.type) {
    case tile_property_type::Bool:
      dflt = false;
      break;
    case tile_property_type::Int:
      dflt = int32_t{0};
      break;
    case tile_property_type::Float:
      dflt = 0.0f;
      break;
    case tile_property_type::String:
    case tile_property_type::Key:
      dflt = std::string{};
      break;
    case tile_property_type::FloatList:
      dflt = std::vector<float>{};
      break;
    }
  }
  auto coerced = coerce(p.type, *dflt);
  if (!coerced) {
    error = "property \"" + p.name + "\" default does not match its type";
    return false;
  }
  p.default_value = *coerced;
  return true;
}

/// @brief JSON for a bison field value (scalars, keys as their names when
///        registered, numeric vectors, and index-keyed arrays of those).
json field_json(const field& f) {
  if (f.is<bool>())
    return f.as<bool>();
  if (f.is<int32_t>())
    return f.as<int32_t>();
  if (f.is<float>())
    return f.as<float>();
  if (f.is<std::string>())
    return f.as<std::string>();
  if (f.is<key_t>())
    return lookup_registered_key_name(f.as<key_t>().id).value_or("");
  if (f.is<std::vector<int32_t>>())
    return f.as<std::vector<int32_t>>();
  if (f.is<std::vector<float>>())
    return f.as<std::vector<float>>();
  if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>()) {
    const dynamic& d = *f.as<dynamic_ptr>();
    json arr = json::array();
    for (size_t i = 0; i < d.size(); ++i)
      arr.push_back(field_json(d[i]));
    return arr;
  }
  return nullptr;
}

/// @brief The named members @p names of method parameters @p p as JSON,
///        for the JSON readers above (bison keys are hashes, so only known
///        names can be recovered).
json params_json(const dynamic& p, std::initializer_list<const char*> names) {
  json out = json::object();
  for (const char* name : names)
    if (const field* f = p.findField(key_t{name}))
      out[name] = field_json(*f);
  return out;
}

const std::initializer_list<const char*> kGroupKeys{
    "id", "name", "kind", "color", "size", "anchor", "variants", "variant_weights"};
const std::initializer_list<const char*> kTileKeys{
    "id", "image", "animation", "frame_rate", "group", "corners", "stamp_cell", "weight"};

/// @brief Adds missing built-ins (front) and coerces every property value
///        to its schema type.
bool normalize(tileset_definition& def, std::string& error) {
  std::vector<tile_property_def> schema;
  for (const auto& builtin : builtin_tile_properties()) {
    auto it = std::find_if(def.schema.begin(), def.schema.end(), [&](const auto& p) { return p.name == builtin.name; });
    if (it == def.schema.end()) {
      schema.push_back(builtin);
    } else if (it->type != builtin.type) {
      error = "built-in property \"" + builtin.name + "\" must have type " + property_type_name(builtin.type);
      return false;
    } else {
      schema.push_back(*it);
    }
  }
  for (const auto& p : def.schema) {
    bool builtin = std::any_of(builtin_tile_properties().begin(), builtin_tile_properties().end(),
        [&](const auto& b) { return b.name == p.name; });
    if (!builtin)
      schema.push_back(p);
  }
  def.schema = std::move(schema);
  auto fix = [&](tile_property_map& props) {
    for (auto& [name, value] : props) {
      auto it = std::find_if(def.schema.begin(), def.schema.end(), [&](const auto& p) { return p.name == name; });
      if (it == def.schema.end())
        continue;  // validate() reports it
      if (auto c = coerce(it->type, value))
        value = *c;
    }
  };
  for (auto& g : def.groups) {
    fix(g.properties);
    if (g.kind == tile_group_kind::Terrain) {
      g.size = {1, 1};
      g.anchor = {0, 0};
    }
  }
  // A terrain group's tile without explicit corners is a full tile of it.
  const size_t vertex_count = def.grid.orientation == tile_orientation::Hexagonal ? 6 : 4;
  for (auto& t : def.tiles) {
    fix(t.properties);
    if (t.corners.empty() && t.group) {
      auto g = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& x) { return x.id == t.group; });
      if (g != def.groups.end() && g->kind == tile_group_kind::Terrain)
        t.corners.assign(vertex_count, t.group);
    }
  }
  return true;
}

// ── JSON writing ─────────────────────────────────────────────────────────────

ojson value_json(const tile_property_value& v) {
  return std::visit([](const auto& x) { return ojson(x); }, v);
}

ojson properties_json(const tile_property_map& props) {
  ojson out = ojson::object();
  for (const auto& [name, value] : props)
    out[name] = value_json(value);
  return out;
}

} // namespace

// ── Free functions ───────────────────────────────────────────────────────────

tile_collision parse_tile_collision(const std::string& value) {
  if (value == "Full")
    return tile_collision::Full;
  if (value == "RampLeft")
    return tile_collision::RampLeft;
  if (value == "RampRight")
    return tile_collision::RampRight;
  return tile_collision::None;
}

const std::vector<tile_property_def>& builtin_tile_properties() {
  static const std::vector<tile_property_def> kBuiltins{
      {"collision", tile_property_type::Key, std::string{"None"}},
      {"ramp_heights", tile_property_type::FloatList, std::vector<float>{0.0f, 1.0f}},
      {"nav_cost", tile_property_type::Float, 1.0f},
  };
  return kBuiltins;
}

bool parse_tileset(const std::string& text, tileset_definition& out, std::string& error) {
  json root = json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (root.is_discarded() || !root.is_object()) {
    error = "invalid JSON";
    return false;
  }
  tileset_definition def;
  int32_t format = read_int(member(root, "format")).value_or(1);
  if (format > 1) {
    error = "unsupported tileset format " + std::to_string(format);
    return false;
  }
  def.atlas = read_string(member(root, "atlas")).value_or("");
  if (const json* grid = member(root, "grid")) {
    if (auto o = read_string(member(*grid, "orientation"))) {
      auto parsed = parse_orientation(*o);
      if (!parsed) {
        error = "unknown grid orientation \"" + *o + "\"";
        return false;
      }
      def.grid.orientation = *parsed;
    }
    if (const json* ts = member(*grid, "tile_size")) {
      auto v = read_floats(ts);
      if (!v || v->size() != 2) {
        error = "grid tile_size must have 2 components";
        return false;
      }
      def.grid.tile_size = {(*v)[0], (*v)[1]};
    }
    def.grid.hex_side = read_float(member(*grid, "hex_side")).value_or(0.0f);
    def.grid.axis = read_string(member(*grid, "stagger_axis")).value_or("Y") == "X" ? stagger_axis::X : stagger_axis::Y;
  }
  auto each = [&](const char* name, auto&& fn) {
    const json* list = member(root, name);
    if (!list)
      return true;
    if (!list->is_array()) {
      error = std::string{"\""} + name + "\" must be an array";
      return false;
    }
    for (const auto& entry : *list)
      if (!entry.is_object() || !fn(entry)) {
        if (error.empty())
          error = std::string{"malformed entry in \""} + name + "\"";
        return false;
      }
    return true;
  };
  bool ok = each("properties", [&](const json& e) {
    tile_property_def p;
    if (!read_schema_entry(e, p, error))
      return false;
    def.schema.push_back(std::move(p));
    return true;
  });
  ok = ok && each("groups", [&](const json& e) {
    tile_group g;
    if (!read_group(e, g, error))
      return false;
    def.groups.push_back(std::move(g));
    return true;
  });
  ok = ok && each("tiles", [&](const json& e) {
    tile_def t;
    if (!read_tile(e, t, error))
      return false;
    def.tiles.push_back(std::move(t));
    return true;
  });
  if (!ok)
    return false;
  int32_t max_tile = 0, max_group = 0;
  for (const auto& t : def.tiles)
    max_tile = std::max(max_tile, t.id);
  for (const auto& g : def.groups)
    max_group = std::max(max_group, g.id);
  def.next_tile_id = std::max(read_int(member(root, "next_tile_id")).value_or(1), max_tile + 1);
  def.next_group_id = std::max(read_int(member(root, "next_group_id")).value_or(1), max_group + 1);
  if (!normalize(def, error) || !validate_tileset(def, error))
    return false;
  out = std::move(def);
  return true;
}

std::string serialize_tileset(const tileset_definition& def) {
  ojson root;
  root["format"] = 1;
  root["atlas"] = def.atlas;
  ojson grid;
  grid["orientation"] = orientation_name(def.grid.orientation);
  grid["tile_size"] = {def.grid.tile_size.x, def.grid.tile_size.y};
  if (def.grid.orientation == tile_orientation::Hexagonal) {
    grid["hex_side"] = def.grid.hex_side;
    grid["stagger_axis"] = def.grid.axis == stagger_axis::X ? "X" : "Y";
  }
  root["grid"] = grid;
  ojson schema = ojson::array();
  for (const auto& p : def.schema) {
    bool builtin = std::any_of(builtin_tile_properties().begin(), builtin_tile_properties().end(),
        [&](const auto& b) { return b == p; });
    if (builtin)
      continue;  // implied
    schema.push_back({{"name", p.name}, {"type", property_type_name(p.type)}, {"default", value_json(p.default_value)}});
  }
  root["properties"] = schema;
  ojson groups = ojson::array();
  for (const auto& g : def.groups) {
    ojson j;
    j["id"] = g.id;
    j["name"] = g.name;
    j["kind"] = g.kind == tile_group_kind::Terrain ? "Terrain" : "Stamp";
    j["color"] = g.color;
    if (g.kind == tile_group_kind::Stamp) {
      j["size"] = g.size;
      j["anchor"] = g.anchor;
      j["variants"] = g.variants;
      if (!g.variant_weights.empty())
        j["variant_weights"] = g.variant_weights;
    }
    if (!g.properties.empty())
      j["properties"] = properties_json(g.properties);
    groups.push_back(std::move(j));
  }
  root["groups"] = groups;
  ojson tiles = ojson::array();
  for (const auto& t : def.tiles) {
    ojson j;
    j["id"] = t.id;
    j["image"] = t.image;
    if (!t.animation.empty()) {
      j["animation"] = t.animation;
      j["frame_rate"] = t.frame_rate;
    }
    if (t.group)
      j["group"] = t.group;
    if (!t.corners.empty())
      j["corners"] = t.corners;
    const tile_group* g = nullptr;
    for (const auto& candidate : def.groups)
      if (candidate.id == t.group)
        g = &candidate;
    if (g && g->kind == tile_group_kind::Stamp)
      j["stamp_cell"] = t.stamp_cell;
    if (t.weight != 1.0f)
      j["weight"] = t.weight;
    if (!t.properties.empty())
      j["properties"] = properties_json(t.properties);
    tiles.push_back(std::move(j));
  }
  root["tiles"] = tiles;
  root["next_tile_id"] = def.next_tile_id;
  root["next_group_id"] = def.next_group_id;
  return root.dump(2) + "\n";
}

bool validate_tileset(const tileset_definition& def, std::string& error) {
  if (def.atlas.empty()) {
    error = "tileset has no \"atlas\"";
    return false;
  }
  if (!(def.grid.tile_size.x > 0) || !(def.grid.tile_size.y > 0)) {
    error = "grid tile_size must be positive";
    return false;
  }
  if (def.grid.hex_side < 0) {
    error = "grid hex_side must not be negative";
    return false;
  }
  const size_t vertex_count = def.grid.orientation == tile_orientation::Hexagonal ? 6 : 4;
  std::unordered_map<int32_t, const tile_group*> groups;
  for (const auto& g : def.groups) {
    if (g.id <= 0 || !groups.emplace(g.id, &g).second) {
      error = "duplicate or non-positive group id " + std::to_string(g.id);
      return false;
    }
    if (g.id >= def.next_group_id) {
      error = "next_group_id must exceed every group id";
      return false;
    }
  }
  std::unordered_map<int32_t, const tile_def*> tiles;
  for (const auto& t : def.tiles) {
    if (t.id <= 0 || !tiles.emplace(t.id, &t).second) {
      error = "duplicate or non-positive tile id " + std::to_string(t.id);
      return false;
    }
    if (t.id >= def.next_tile_id) {
      error = "next_tile_id must exceed every tile id";
      return false;
    }
  }
  auto check_props = [&](const tile_property_map& props, const std::string& owner) {
    for (const auto& [name, value] : props) {
      auto it = std::find_if(def.schema.begin(), def.schema.end(), [&](const auto& p) { return p.name == name; });
      if (it == def.schema.end()) {
        error = owner + " has unknown property \"" + name + "\"";
        return false;
      }
      if (!value_matches(it->type, value)) {
        error = owner + " property \"" + name + "\" must be " + property_type_name(it->type);
        return false;
      }
    }
    return true;
  };
  for (const auto& t : def.tiles) {
    const std::string owner = "tile " + std::to_string(t.id);
    const tile_group* g = nullptr;
    if (t.group) {
      auto it = groups.find(t.group);
      if (it == groups.end()) {
        error = owner + " references unknown group " + std::to_string(t.group);
        return false;
      }
      g = it->second;
    }
    if (!t.corners.empty()) {
      if (t.corners.size() != vertex_count) {
        error = owner + " has " + std::to_string(t.corners.size()) + " corners; the grid needs " +
            std::to_string(vertex_count);
        return false;
      }
      for (int32_t c : t.corners) {
        auto it = groups.find(c);
        if (it == groups.end() || it->second->kind != tile_group_kind::Terrain) {
          error = owner + " corner names " + std::to_string(c) + ", which is not a terrain group";
          return false;
        }
      }
    }
    if (g && g->kind == tile_group_kind::Terrain) {
      for (int32_t c : t.corners)
        if (c != g->id) {
          error = owner + " is a full tile of group " + std::to_string(g->id) + " but its corners differ";
          return false;
        }
    }
    if (g && g->kind == tile_group_kind::Stamp) {
      if (!t.corners.empty()) {
        error = owner + " is a stamp piece and cannot have corners";
        return false;
      }
      if (t.stamp_cell[0] < 0 || t.stamp_cell[1] < 0 || t.stamp_cell[0] >= g->size[0] ||
          t.stamp_cell[1] >= g->size[1]) {
        error = owner + " stamp_cell is outside its stamp";
        return false;
      }
    }
    if (!(t.weight >= 0)) {
      error = owner + " weight must not be negative";
      return false;
    }
    if (!check_props(t.properties, owner))
      return false;
  }
  for (const auto& g : def.groups) {
    const std::string owner = "group \"" + g.name + "\"";
    if (!check_props(g.properties, owner))
      return false;
    if (g.kind != tile_group_kind::Stamp)
      continue;
    if (g.size[0] <= 0 || g.size[1] <= 0) {
      error = owner + " size must be positive";
      return false;
    }
    if (g.anchor[0] < 0 || g.anchor[1] < 0 || g.anchor[0] >= g.size[0] || g.anchor[1] >= g.size[1]) {
      error = owner + " anchor is outside the stamp";
      return false;
    }
    if (!g.variant_weights.empty() && g.variant_weights.size() != g.variants.size()) {
      error = owner + " variant_weights must match its variants";
      return false;
    }
    for (const auto& layout : g.variants) {
      if (layout.size() != static_cast<size_t>(g.size[0]) * static_cast<size_t>(g.size[1])) {
        error = owner + " has a variant of the wrong size";
        return false;
      }
      for (size_t i = 0; i < layout.size(); ++i) {
        if (layout[i] == 0)
          continue;
        auto it = tiles.find(layout[i]);
        int32_t col = static_cast<int32_t>(i) % g.size[0];
        int32_t row = static_cast<int32_t>(i) / g.size[0];
        if (it == tiles.end() || it->second->group != g.id || it->second->stamp_cell[0] != col ||
            it->second->stamp_cell[1] != row) {
          error = owner + " variant cell " + std::to_string(col) + "," + std::to_string(row) +
              " must be a piece of this stamp at that cell";
          return false;
        }
      }
    }
  }
  return true;
}

// ── tileset_asset ────────────────────────────────────────────────────────────

dynamic_ptr tileset_asset::clone_ptr() const {
  auto result = std::make_shared<tileset_asset>(dynamic{});
  clone_into(*result);
  result->def_ = def_;
  result->revision_ = revision_;
  result->rebuild_index();
  return dynamic_ptr{std::static_pointer_cast<dynamic>(result)};
}

bool tileset_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::ifstream file(resolved_path, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file && text.empty())
    return false;
  tileset_definition def;
  std::string error;
  if (!parse_tileset(text, def, error))
    return false;
  def_ = std::move(def);
  ++revision_;
  rebuild_index();
  sync_fields();
  return true;
}

void tileset_asset::set_definition(tileset_definition def) {
  apply(std::move(def));
}

void tileset_asset::apply(tileset_definition def) {
  std::string error;
  if (!normalize(def, error) || !validate_tileset(def, error))
    throw std::runtime_error("genie::tileset_asset: " + error);
  def_ = std::move(def);
  ++revision_;
  rebuild_index();
  sync_fields();
}

tile_grid tileset_asset::grid() const {
  return tile_grid{def_.grid.orientation, def_.grid.tile_size, def_.grid.hex_side, def_.grid.axis};
}

const tile_def* tileset_asset::tile(int32_t id) const {
  auto it = tile_index_.find(id);
  return it == tile_index_.end() ? nullptr : &def_.tiles[it->second];
}

const tile_group* tileset_asset::group(int32_t id) const {
  auto it = group_index_.find(id);
  return it == group_index_.end() ? nullptr : &def_.groups[it->second];
}

int32_t tileset_asset::group_index(int32_t id) const {
  auto it = group_index_.find(id);
  return it == group_index_.end() ? -1 : static_cast<int32_t>(it->second);
}

const std::vector<tile_candidate>& tileset_asset::candidates(const std::vector<int32_t>& corners) const {
  static const std::vector<tile_candidate> kNone;
  auto it = candidates_.find(corners);
  return it == candidates_.end() ? kNone : it->second;
}

bool tileset_asset::has_transition(int32_t a, int32_t b) const {
  return a == b || transitions_.count({a, b}) != 0;
}

std::vector<int32_t> tileset_asset::transition_path(int32_t a, int32_t b) const {
  if (a == b)
    return {a};
  std::unordered_map<int32_t, int32_t> parent{{a, a}};
  std::deque<int32_t> queue{a};
  while (!queue.empty()) {
    int32_t cur = queue.front();
    queue.pop_front();
    // transitions_ is ordered by first element: walk cur's neighbours.
    for (auto it = transitions_.lower_bound({cur, INT32_MIN}); it != transitions_.end() && it->first == cur; ++it) {
      if (parent.count(it->second))
        continue;
      parent[it->second] = cur;
      if (it->second == b) {
        std::vector<int32_t> path{b};
        for (int32_t n = b; n != a; n = parent[n])
          path.push_back(parent[n]);
        std::reverse(path.begin(), path.end());
        return path;
      }
      queue.push_back(it->second);
    }
  }
  return {};
}

const tile_property_def* tileset_asset::property_def(const std::string& name) const {
  for (const auto& p : def_.schema)
    if (p.name == name)
      return &p;
  return nullptr;
}

std::optional<tile_property_value> tileset_asset::property(int32_t tile_id, const std::string& name) const {
  const tile_property_def* pd = property_def(name);
  if (!pd)
    return std::nullopt;
  const tile_def* t = tile(tile_id);
  if (!t)
    return pd->default_value;
  if (auto it = t->properties.find(name); it != t->properties.end())
    return it->second;
  int32_t owner = t->group;
  if (!owner && !t->corners.empty()) {
    // Majority corner group; ties go to the later group in palette order.
    std::map<int32_t, int> counts;
    for (int32_t c : t->corners)
      ++counts[c];
    int best_count = -1;
    int32_t best_index = -1;
    for (const auto& [gid, count] : counts) {
      int32_t index = group_index(gid);
      if (count > best_count || (count == best_count && index > best_index)) {
        best_count = count;
        best_index = index;
        owner = gid;
      }
    }
  }
  if (const tile_group* g = group(owner))
    if (auto it = g->properties.find(name); it != g->properties.end())
      return it->second;
  return pd->default_value;
}

tile_collision tileset_asset::collision(int32_t tile_id) const {
  auto v = property(tile_id, "collision");
  return v && std::holds_alternative<std::string>(*v) ? parse_tile_collision(std::get<std::string>(*v))
                                                       : tile_collision::None;
}

std::array<float, 2> tileset_asset::ramp_heights(int32_t tile_id) const {
  auto v = property(tile_id, "ramp_heights");
  if (v && std::holds_alternative<std::vector<float>>(*v)) {
    const auto& h = std::get<std::vector<float>>(*v);
    if (h.size() == 2 && std::isfinite(h[0]) && std::isfinite(h[1]))
      return {std::clamp(h[0], 0.0f, 1.0f), std::clamp(h[1], 0.0f, 1.0f)};
  }
  return {0.0f, 1.0f};
}

std::array<float, 4> tileset_asset::overhang(const atlas_asset* atlas) const {
  std::array<float, 4> out{0, 0, 0, 0};
  if (!atlas || atlas->page_size() <= 0)
    return out;
  const float page = static_cast<float>(atlas->page_size());
  const bool ortho = def_.grid.orientation == tile_orientation::Orthogonal;
  for (const auto& t : def_.tiles) {
    auto entry = atlas->find_image(t.image);
    if (!entry)
      continue;
    float w = (entry->uv.max.x - entry->uv.min.x) * page;
    float h = (entry->uv.max.y - entry->uv.min.y) * page;
    float extra_w = std::max(0.0f, w - def_.grid.tile_size.x);
    out[1] = std::max(out[1], std::max(0.0f, h - def_.grid.tile_size.y));  // up
    if (ortho) {
      out[2] = std::max(out[2], extra_w);  // right (anchored bottom-left)
    } else {
      out[0] = std::max(out[0], extra_w * 0.5f);
      out[2] = std::max(out[2], extra_w * 0.5f);
    }
  }
  return out;
}

// ── Editing ──────────────────────────────────────────────────────────────────

int32_t tileset_asset::add_group(const std::string& name, tile_group_kind kind) {
  tileset_definition def = def_;
  tile_group g;
  g.id = def.next_group_id++;
  g.name = name;
  g.kind = kind;
  def.groups.push_back(g);
  apply(std::move(def));
  return g.id;
}

void tileset_asset::remove_group(int32_t id) {
  if (!group(id))
    throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
  tileset_definition def = def_;
  for (const auto& t : def.tiles)
    for (int32_t c : t.corners)
      if (c == id && t.group != id)
        throw std::runtime_error(
            "genie::tileset_asset: group " + std::to_string(id) + " is used by transition tile " + std::to_string(t.id));
  for (auto& t : def.tiles) {
    if (t.group == id) {
      t.group = 0;
      t.corners.clear();
      t.stamp_cell = {0, 0};
    }
  }
  def.groups.erase(std::remove_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; }),
      def.groups.end());
  apply(std::move(def));
}

void tileset_asset::set_group(int32_t id, tile_group value) {
  tileset_definition def = def_;
  auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; });
  if (it == def.groups.end())
    throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
  value.id = id;
  *it = std::move(value);
  apply(std::move(def));
}

int32_t tileset_asset::add_tile(tile_def value) {
  tileset_definition def = def_;
  value.id = def.next_tile_id++;
  if (value.corners.empty())
    if (const tile_group* g = group(value.group); g && g->kind == tile_group_kind::Terrain)
      value.corners.assign(grid().vertex_count(), g->id);
  int32_t id = value.id;
  def.tiles.push_back(std::move(value));
  apply(std::move(def));
  return id;
}

void tileset_asset::remove_tile(int32_t id) {
  if (!tile(id))
    throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
  tileset_definition def = def_;
  def.tiles.erase(std::remove_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; }),
      def.tiles.end());
  for (auto& g : def.groups)
    for (auto& layout : g.variants)
      std::replace(layout.begin(), layout.end(), id, 0);
  apply(std::move(def));
}

void tileset_asset::set_tile(int32_t id, tile_def value) {
  tileset_definition def = def_;
  auto it = std::find_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; });
  if (it == def.tiles.end())
    throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
  value.id = id;
  *it = std::move(value);
  apply(std::move(def));
}

int32_t tileset_asset::add_stamp_from_slices(
    const atlas_asset& atlas, const std::string& source, const std::string& name, int32_t into_group) {
  auto pieces = atlas.slices_of(source);
  if (pieces.empty())
    throw std::runtime_error("genie::tileset_asset: the atlas has no slices of \"" + source + "\"");
  const int32_t cols = pieces.front().second.cols;
  const int32_t rows = pieces.front().second.rows;
  tileset_definition def = def_;
  tile_group* g = nullptr;
  if (into_group) {
    auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& x) { return x.id == into_group; });
    if (it == def.groups.end() || it->kind != tile_group_kind::Stamp)
      throw std::runtime_error("genie::tileset_asset: no stamp group " + std::to_string(into_group));
    if (it->size[0] != cols || it->size[1] != rows)
      throw std::runtime_error("genie::tileset_asset: \"" + source + "\" does not match the stamp's size");
    g = &*it;
  } else {
    tile_group fresh;
    fresh.id = def.next_group_id++;
    fresh.name = name.empty() ? source : name;
    fresh.kind = tile_group_kind::Stamp;
    fresh.size = {cols, rows};
    fresh.anchor = {0, rows - 1};
    def.groups.push_back(std::move(fresh));
    g = &def.groups.back();
  }
  std::vector<int32_t> layout(static_cast<size_t>(cols) * static_cast<size_t>(rows), 0);
  for (const auto& [image, slice] : pieces) {
    tile_def t;
    t.id = def.next_tile_id++;
    t.image = image;
    if (auto entry = atlas.find_image(image); entry && !entry->anim.empty())
      t.animation = entry->anim;
    t.group = g->id;
    t.stamp_cell = {slice.col, slice.row};
    layout[static_cast<size_t>(slice.row) * static_cast<size_t>(cols) + static_cast<size_t>(slice.col)] = t.id;
    def.tiles.push_back(std::move(t));
  }
  if (!g->variant_weights.empty())
    g->variant_weights.push_back(1.0f);
  g->variants.push_back(std::move(layout));
  int32_t id = g->id;
  apply(std::move(def));
  return id;
}

void tileset_asset::add_stamp_variant(int32_t group_id, std::vector<int32_t> layout, float weight) {
  tileset_definition def = def_;
  auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == group_id; });
  if (it == def.groups.end() || it->kind != tile_group_kind::Stamp)
    throw std::runtime_error("genie::tileset_asset: no stamp group " + std::to_string(group_id));
  if (weight != 1.0f && it->variant_weights.empty())
    it->variant_weights.assign(it->variants.size(), 1.0f);
  if (!it->variant_weights.empty())
    it->variant_weights.push_back(weight);
  it->variants.push_back(std::move(layout));
  apply(std::move(def));
}

void tileset_asset::set_property_schema(std::vector<tile_property_def> schema) {
  for (const auto& builtin : builtin_tile_properties()) {
    auto it = std::find_if(schema.begin(), schema.end(), [&](const auto& p) { return p.name == builtin.name; });
    if (it == schema.end())
      throw std::runtime_error("genie::tileset_asset: built-in property \"" + builtin.name + "\" cannot be removed");
    if (it->type != builtin.type)
      throw std::runtime_error("genie::tileset_asset: built-in property \"" + builtin.name + "\" cannot be retyped");
  }
  for (size_t i = 0; i < schema.size(); ++i) {
    if (!value_matches(schema[i].type, schema[i].default_value))
      throw std::runtime_error("genie::tileset_asset: default of \"" + schema[i].name + "\" does not match its type");
    for (size_t j = 0; j < i; ++j)
      if (schema[j].name == schema[i].name)
        throw std::runtime_error("genie::tileset_asset: duplicate property \"" + schema[i].name + "\"");
  }
  tileset_definition def = def_;
  def.schema = std::move(schema);
  auto prune = [&](tile_property_map& props) {
    for (auto it = props.begin(); it != props.end();) {
      auto sit = std::find_if(def.schema.begin(), def.schema.end(), [&](const auto& p) { return p.name == it->first; });
      if (sit == def.schema.end() || !coerce(sit->type, it->second))
        it = props.erase(it);
      else
        ++it;
    }
  };
  for (auto& g : def.groups)
    prune(g.properties);
  for (auto& t : def.tiles)
    prune(t.properties);
  apply(std::move(def));
}

void tileset_asset::set_property(
    bool on_group, int32_t id, const std::string& name, std::optional<tile_property_value> value) {
  const tile_property_def* pd = property_def(name);
  if (!pd)
    throw std::runtime_error("genie::tileset_asset: unknown property \"" + name + "\"");
  if (value) {
    auto c = coerce(pd->type, *value);
    if (!c)
      throw std::runtime_error(
          "genie::tileset_asset: property \"" + name + "\" must be " + property_type_name(pd->type));
    value = c;
  }
  tileset_definition def = def_;
  tile_property_map* props = nullptr;
  if (on_group) {
    auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; });
    if (it == def.groups.end())
      throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
    props = &it->properties;
  } else {
    auto it = std::find_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; });
    if (it == def.tiles.end())
      throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
    props = &it->properties;
  }
  if (value)
    (*props)[name] = *value;
  else
    props->erase(name);
  apply(std::move(def));
}

int32_t tileset_asset::fill_transitions_from_pattern(
    const std::vector<std::string>& images, int32_t a, int32_t b, const std::string& pattern) {
  const tile_group* ga = group(a);
  const tile_group* gb = group(b);
  if (!ga || !gb || ga->kind != tile_group_kind::Terrain || gb->kind != tile_group_kind::Terrain || a == b)
    throw std::runtime_error("genie::tileset_asset: transitions need two different terrain groups");
  const int n = grid().vertex_count();
  std::set<std::string> available(images.begin(), images.end());
  auto replace_all = [](std::string s, const std::string& from, const std::string& to) {
    for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
      s.replace(pos, from.size(), to);
    return s;
  };
  tileset_definition def = def_;
  int32_t added = 0;
  for (int bits = 1; bits < (1 << n) - 1; ++bits) {
    std::string padded = (bits < 10 ? "0" : "") + std::to_string(bits);
    std::string image = replace_all(pattern, "{bits:02}", padded);
    image = replace_all(image, "{bits}", std::to_string(bits));
    image = replace_all(image, "{a}", ga->name);
    image = replace_all(image, "{b}", gb->name);
    if (!available.count(image))
      continue;
    tile_def t;
    t.image = image;
    for (int i = 0; i < n; ++i)
      t.corners.push_back((bits >> i) & 1 ? b : a);
    bool exists = std::any_of(def.tiles.begin(), def.tiles.end(),
        [&](const auto& x) { return x.image == t.image && x.corners == t.corners; });
    if (exists)
      continue;
    t.id = def.next_tile_id++;
    def.tiles.push_back(std::move(t));
    ++added;
  }
  if (added)
    apply(std::move(def));
  return added;
}

void tileset_asset::save_to(const std::filesystem::path& path) const {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out)
    throw std::runtime_error("genie::tileset_asset: cannot write " + path.string());
  out << serialize_tileset(def_);
  if (!out)
    throw std::runtime_error("genie::tileset_asset: failed writing " + path.string());
}

// ── Index and field mirror ───────────────────────────────────────────────────

void tileset_asset::rebuild_index() {
  tile_index_.clear();
  group_index_.clear();
  candidates_.clear();
  corner_tiles_.clear();
  transitions_.clear();
  for (size_t i = 0; i < def_.groups.size(); ++i)
    group_index_[def_.groups[i].id] = i;
  for (size_t i = 0; i < def_.tiles.size(); ++i) {
    const tile_def& t = def_.tiles[i];
    tile_index_[t.id] = i;
    if (t.corners.empty())
      continue;
    candidates_[t.corners].push_back({t.id, t.weight});
    corner_tiles_.push_back(t.id);
    for (int32_t x : t.corners)
      for (int32_t y : t.corners)
        if (x != y)
          transitions_.insert({x, y});
  }
  for (auto& [corners, list] : candidates_)
    std::sort(list.begin(), list.end(), [](const auto& x, const auto& y) { return x.id < y.id; });
}

namespace {

field value_field(const tile_property_value& v) {
  return std::visit([](const auto& x) { return field{x}; }, v);
}

dynamic_ptr properties_dynamic(const tile_property_map& props) {
  dynamic_ptr out{key_t{0U}, {}};
  for (const auto& [name, value] : props) {
    register_key_name(hash(name.c_str()), name);  // recoverable for print/MCP
    (*out)[key_t{name}] = value_field(value);
  }
  return out;
}

} // namespace

void tileset_asset::sync_fields() {
  (*this)["atlas"_key] = def_.atlas;
  dynamic_ptr grid_d{key_t{0U}, {}};
  (*grid_d)["orientation"_key] = key_t{orientation_name(def_.grid.orientation)};
  (*grid_d)["tile_size"_key] = std::vector<float>{def_.grid.tile_size.x, def_.grid.tile_size.y};
  (*grid_d)["hex_side"_key] = def_.grid.hex_side;
  (*grid_d)["stagger_axis"_key] = key_t{def_.grid.axis == stagger_axis::X ? "X" : "Y"};
  (*this)["grid"_key] = grid_d;
  (*this)["next_tile_id"_key] = def_.next_tile_id;

  dynamic_ptr groups{key_t{0U}, {}};
  for (size_t i = 0; i < def_.groups.size(); ++i) {
    const tile_group& g = def_.groups[i];
    auto rec = dynamic::create_instance("genie"_key, "TileGroup"_key);
    (*rec)["id"_key] = g.id;
    (*rec)["name"_key] = g.name;
    (*rec)["kind"_key] = key_t{g.kind == tile_group_kind::Terrain ? "Terrain" : "Stamp"};
    (*rec)["color"_key] = std::vector<float>(g.color.begin(), g.color.end());
    (*rec)["size"_key] = std::vector<int32_t>{g.size[0], g.size[1]};
    (*rec)["anchor"_key] = std::vector<int32_t>{g.anchor[0], g.anchor[1]};
    dynamic_ptr variants{key_t{0U}, {}};
    for (size_t v = 0; v < g.variants.size(); ++v)
      (*variants)[v] = g.variants[v];
    (*rec)["variants"_key] = variants;
    (*rec)["variant_weights"_key] = g.variant_weights;
    (*rec)["properties"_key] = properties_dynamic(g.properties);
    (*groups)[i] = rec;
  }
  (*this)["groups"_key] = groups;

  dynamic_ptr tiles{key_t{0U}, {}};
  for (size_t i = 0; i < def_.tiles.size(); ++i) {
    const tile_def& t = def_.tiles[i];
    auto rec = dynamic::create_instance("genie"_key, "Tile"_key);
    (*rec)["id"_key] = t.id;
    (*rec)["image"_key] = t.image;
    (*rec)["animation"_key] = t.animation;
    (*rec)["frame_rate"_key] = t.frame_rate;
    (*rec)["group"_key] = t.group;
    (*rec)["corners"_key] = t.corners;
    (*rec)["stamp_cell"_key] = std::vector<int32_t>{t.stamp_cell[0], t.stamp_cell[1]};
    (*rec)["weight"_key] = t.weight;
    (*rec)["properties"_key] = properties_dynamic(t.properties);
    (*tiles)[i] = rec;
  }
  (*this)["tiles"_key] = tiles;

  dynamic_ptr schema{key_t{0U}, {}};
  for (size_t i = 0; i < def_.schema.size(); ++i) {
    const tile_property_def& p = def_.schema[i];
    auto rec = dynamic::create_instance("genie"_key, "TileProperty"_key);
    (*rec)["name"_key] = p.name;
    (*rec)["type"_key] = std::string{property_type_name(p.type)};
    (*rec)["default"_key] = value_field(p.default_value);
    (*schema)[i] = rec;
  }
  (*this)["properties"_key] = schema;
  (*this)["revision"_key] = revision_;
}

// ── Registration ─────────────────────────────────────────────────────────────

namespace {

tileset_asset& self_of(dynamic& self) {
  return static_cast<tileset_asset&>(self);
}

/// @brief The session's asset manager, from the dispatch context.
/// @throws std::runtime_error outside a session dispatch.
asset_manager& session_assets() {
  auto* ctx = dynamic_cast<context*>(wish::detail::current_context);
  if (!ctx || !ctx->asset_manager)
    throw std::runtime_error("genie::tileset_asset: no session asset manager");
  return *ctx->asset_manager;
}

std::shared_ptr<atlas_asset> session_atlas(const tileset_asset& ts) {
  auto atlas = std::dynamic_pointer_cast<atlas_asset>(session_assets().load_sync(ts.definition().atlas, "AtlasAsset"_key));
  if (!atlas || atlas->state() != "loaded"_key)
    throw std::runtime_error("genie::tileset_asset: atlas \"" + ts.definition().atlas + "\" is not loaded");
  return atlas;
}

json param(const dynamic& p, const char* name) {
  const field* f = p.findField(key_t{name});
  return f ? field_json(*f) : json{};
}

int32_t int_param(const dynamic& p, const char* name, int32_t dflt = 0) {
  json j = param(p, name);
  return read_int(&j).value_or(dflt);
}

std::string string_param(const dynamic& p, const char* name) {
  json j = param(p, name);
  return read_string(&j).value_or("");
}

tile_group_kind kind_param(const dynamic& p) {
  if (const field* f = p.findField("kind"_key)) {
    if (f->is<key_t>())
      return f->as<key_t>() == "Stamp"_key ? tile_group_kind::Stamp : tile_group_kind::Terrain;
    if (f->is<std::string>())
      return f->as<std::string>() == "Stamp" ? tile_group_kind::Stamp : tile_group_kind::Terrain;
  }
  return tile_group_kind::Terrain;
}

std::optional<tile_property_value> value_param(const dynamic& p) {
  json j = param(p, "value");
  if (j.is_null())
    return std::nullopt;
  return read_value(j);
}

void add_method(dynamic_ptr& proto, const char* name, method_fn fn, const char* description) {
  register_key_name(hash(name), name);
  proto->addMethod(key_t{name}, method{std::move(fn), attr<DisplayName>(name), attr<Description>(description)});
}

void register_records() {
  {
    auto proto = dynamic_ptr{"TileGroup"_rkey, {}};
    proto->addField("id"_rkey, field{int32_t{0}, attr<DisplayName>("Id")});
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("kind"_rkey, field{"Terrain"_key, attr<DisplayName>("Kind"),
                                       attr<Description>("\"Terrain\" or \"Stamp\"."),
                                       attr<Enum>(Enum::table{{"Terrain", 0}, {"Stamp", 1}})});
    proto->addField("color"_rkey, field{std::vector<float>{1, 1, 1, 1}, attr<DisplayName>("Color")});
    proto->addField("size"_rkey, field{std::vector<int32_t>{1, 1}, attr<DisplayName>("Size")});
    proto->addField("anchor"_rkey, field{std::vector<int32_t>{0, 0}, attr<DisplayName>("Anchor")});
    proto->addField("variants"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Variants")});
    proto->addField("variant_weights"_rkey, field{std::vector<float>{}, attr<DisplayName>("Variant Weights")});
    proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Group"));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("A terrain or stamp group of a tileset (read-only view; edit through the tileset)."));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "TileGroup"_key));
  }
  {
    auto proto = dynamic_ptr{"Tile"_rkey, {}};
    proto->addField("id"_rkey, field{int32_t{0}, attr<DisplayName>("Id")});
    proto->addField("image"_rkey, field{std::string{}, attr<DisplayName>("Image")});
    proto->addField("animation"_rkey, field{std::string{}, attr<DisplayName>("Animation")});
    proto->addField("frame_rate"_rkey, field{8.0f, attr<DisplayName>("Frame Rate")});
    proto->addField("group"_rkey, field{int32_t{0}, attr<DisplayName>("Group")});
    proto->addField("corners"_rkey, field{std::vector<int32_t>{}, attr<DisplayName>("Corners")});
    proto->addField("stamp_cell"_rkey, field{std::vector<int32_t>{0, 0}, attr<DisplayName>("Stamp Cell")});
    proto->addField("weight"_rkey, field{1.0f, attr<DisplayName>("Weight")});
    proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Description>("One tile of a tileset (read-only view)."));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "Tile"_key));
  }
  {
    auto proto = dynamic_ptr{"TileProperty"_rkey, {}};
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("type"_rkey, field{std::string{"bool"}, attr<DisplayName>("Type")});
    proto->addField("default"_rkey, field{false, attr<DisplayName>("Default")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Property"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Description>("One entry of a tileset's property schema."));
    dynamic::addClass(
        "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "TileProperty"_key));
  }
}

} // namespace

void register_tileset_asset() {
  register_records();
  auto proto = dynamic_ptr{"TilesetAsset"_rkey, {}};
  proto->addField("atlas"_rkey, field{std::string{}, attr<DisplayName>("Atlas"),
                                      attr<Description>("Sandbox-relative .atlas path every tile image comes from."),
                                      attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("grid"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Grid"),
                                     attr<Description>("{orientation, tile_size, hex_side, stagger_axis}."),
                                     attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("next_tile_id"_rkey, field{int32_t{1}, attr<DisplayName>("Next Tile Id"), attr<Category>("Content"),
                                             attr<ScriptReadOnly>()});
  proto->addField("groups"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Groups"),
                                       attr<Description>("TileGroup records, in palette order."),
                                       attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("tiles"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Tiles"), attr<Description>("Tile records."),
                                      attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties"),
                                           attr<Description>("TileProperty schema records."),
                                           attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("revision"_rkey, field{int32_t{0}, attr<DisplayName>("Revision"),
                                         attr<Description>("Bumped on every definition change."),
                                         attr<Category>("Content"), attr<ScriptReadOnly>()});

  add_method(proto, "add_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["id"_key] = self_of(self).add_group(string_param(p, "name"), kind_param(p));
        return r;
      },
      "Adds a group {name, kind: Terrain|Stamp}. Returns \"id\".");
  add_method(proto, "remove_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).remove_group(int_param(p, "id"));
        return {};
      },
      "Removes group {id}; its tiles become loose.");
  add_method(proto, "set_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        int32_t id = int_param(p, "id");
        const tile_group* g = ts.group(id);
        if (!g)
          throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
        tile_group value = *g;
        std::string error;
        if (const dynamic_ptr* fields = p.findField<dynamic_ptr>("fields"_key); fields && *fields &&
            !read_group(params_json(**fields, kGroupKeys), value, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        ts.set_group(id, std::move(value));
        return {};
      },
      "Merges {fields} (TileGroup keys) into group {id}.");
  add_method(proto, "add_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        tile_def t;
        std::string error;
        if (!read_tile(params_json(p, kTileKeys), t, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        dynamic r;
        r["id"_key] = self_of(self).add_tile(std::move(t));
        return r;
      },
      "Adds a tile {image, group, corners, ...} (Tile keys). Returns \"id\".");
  add_method(proto, "remove_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).remove_tile(int_param(p, "id"));
        return {};
      },
      "Removes tile {id} and clears it from stamp variants.");
  add_method(proto, "set_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        int32_t id = int_param(p, "id");
        const tile_def* t = ts.tile(id);
        if (!t)
          throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
        tile_def value = *t;
        std::string error;
        if (const dynamic_ptr* fields = p.findField<dynamic_ptr>("fields"_key); fields && *fields &&
            !read_tile(params_json(**fields, kTileKeys), value, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        ts.set_tile(id, std::move(value));
        return {};
      },
      "Merges {fields} (Tile keys) into tile {id}.");
  add_method(proto, "add_stamp_from_slices",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        auto atlas = session_atlas(ts);
        dynamic r;
        r["id"_key] = ts.add_stamp_from_slices(*atlas, string_param(p, "source"), string_param(p, "name"),
            int_param(p, "into_group"));
        return r;
      },
      "Builds a stamp from the atlas's slices of {source} (name, optional into_group). Returns \"id\".");
  add_method(proto, "add_stamp_variant",
      [](dynamic& self, const dynamic& p) -> dynamic {
        json layout_j = param(p, "layout");
        auto layout = read_ints(&layout_j);
        if (!layout)
          throw std::runtime_error("genie::tileset_asset: add_stamp_variant needs a \"layout\"");
        self_of(self).add_stamp_variant(
            int_param(p, "group"), *layout, [&] {
              json w = param(p, "weight");
              return read_float(&w).value_or(1.0f);
            }());
        return {};
      },
      "Adds a row-major tile-id {layout} to stamp {group} (optional weight).");
  add_method(proto, "set_property_schema",
      [](dynamic& self, const dynamic& p) -> dynamic {
        std::vector<tile_property_def> schema;
        if (const dynamic_ptr* list = p.findField<dynamic_ptr>("schema"_key); list && *list) {
          for (size_t i = 0; i < (*list)->size(); ++i) {
            const field& entry = (**list)[i];
            tile_property_def def;
            std::string error;
            if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>() ||
                !read_schema_entry(params_json(*entry.as<dynamic_ptr>(), {"name", "type", "default"}), def, error))
              throw std::runtime_error(
                  "genie::tileset_asset: " + (error.empty() ? std::string{"malformed schema"} : error));
            schema.push_back(std::move(def));
          }
        }
        self_of(self).set_property_schema(std::move(schema));
        return {};
      },
      "Replaces the property {schema} ([{name, type, default}]; built-ins must stay).");
  add_method(proto, "set_property",
      [](dynamic& self, const dynamic& p) -> dynamic {
        bool on_group = string_param(p, "target") == "group";
        self_of(self).set_property(on_group, int_param(p, "id"), string_param(p, "name"), value_param(p));
        return {};
      },
      "Sets property {name} to {value} (absent: clears it) on {target: tile|group} {id}.");
  add_method(proto, "fill_transitions_from_pattern",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        auto atlas = session_atlas(ts);
        dynamic r;
        r["added"_key] =
            ts.fill_transitions_from_pattern(atlas->image_names(), int_param(p, "a"), int_param(p, "b"),
                string_param(p, "pattern"));
        return r;
      },
      "Adds transition tiles between groups {a} and {b} from an image name {pattern}. Returns \"added\".");
  add_method(proto, "save",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& assets = session_assets();
        std::string path = string_param(p, "path");
        auto resolved = assets.file_path(path);
        if (resolved.empty())
          throw std::runtime_error("genie::tileset_asset: invalid or out-of-sandbox path: " + path);
        self_of(self).save_to(resolved);
        assets.write_back_copy(path);
        return {};
      },
      "Writes the tileset as .tileset JSON to sandbox {path}.");
  add_method(proto, "find_candidates",
      [](dynamic& self, const dynamic& p) -> dynamic {
        std::vector<int32_t> ids;
        json corners = param(p, "corners");
        for (const auto& c : self_of(self).candidates(read_ints(&corners).value_or(std::vector<int32_t>{})))
          ids.push_back(c.id);
        dynamic r;
        r["ids"_key] = ids;
        return r;
      },
      "Tile ids whose corners equal {corners}. Returns \"ids\".");
  add_method(proto, "tile_property",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        if (auto v = self_of(self).property(int_param(p, "id"), string_param(p, "name")))
          r["value"_key] = value_field(*v);
        return r;
      },
      "Resolved property {name} of tile {id}. Returns \"value\" (absent for unknown names).");

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tileset Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("tileset")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Assets"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Tiles of one atlas grouped into terrain groups (with transition tiles) and stamps, with typed "
      "properties (spec/30_tilemaps)."));
  dynamic::addClass("genie"_key, std::move(proto), "Asset"_key,
      dynamic::make_factory<tileset_asset>("genie"_key, "TilesetAsset"_key));
}

} // namespace bdg::genie
