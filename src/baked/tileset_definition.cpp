// MIT License © 2026 Binary Dice Games
/// @file tileset_definition.cpp
/// @brief Tileset definition JSON parsing/writing, validation and the baked
///        binary form.
#include "src/baked/tileset_definition.hpp"
#include "src/baked/baked_tree.hpp"
#include "src/baked/tileset_json.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace bdg::genie {

using namespace bdg::bison;
using ojson = nlohmann::ordered_json;

// ── Enum <-> string ──────────────────────────────────────────────────────────

namespace tileset_json {

bool check_orientation(const json& grid, std::string& error) {
  auto it = grid.find("orientation");
  if (it == grid.end() || (it->is_string() && it->get<std::string>() == "Orthogonal"))
    return true;
  error = "grid orientation " + it->dump() +
      " is not supported: every tileset is orthogonal. For an isometric look, set the camera's View Pitch to "
      "Isometric (docs/perspective.md)";
  return false;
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

const char* group_kind_name(tile_group_kind kind) {
  return kind == tile_group_kind::Terrain ? "Terrain" : kind == tile_group_kind::Stamp ? "Stamp" : "Building";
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
    else if (*kind == "Building")
      g.kind = tile_group_kind::Building;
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
  if (const json* depth = member(d, "block_depth")) {
    const auto rows = read_int(depth);
    if (!rows) {
      error = "group \"" + g.name + "\" block_depth must be an integer";
      return false;
    }
    g.block_depth = *rows;
  }
  if (const json* box = member(d, "box")) {
    const auto edges = read_ints(box);
    if (!edges || edges->size() != 3) {
      error = "group \"" + g.name + "\" box must be three integers";
      return false;
    }
    std::copy(edges->begin(), edges->end(), g.box.begin());
  }
  if (const json* solid = member(d, "solid")) {
    g.solid.clear();
    for (const auto& row : solid->is_array() ? *solid : json::array({0})) {
      if (!row.is_string()) {
        error = "group \"" + g.name + "\" solid must be a list of strings";
        return false;
      }
      g.solid.push_back(row.get<std::string>());
    }
  }
  if (const json* shadow = member(d, "shadow")) {
    const std::string value = read_string(shadow).value_or("");
    if (value != "Box" && value != "None") {
      error = "group \"" + g.name + "\" shadow must be \"Box\" or \"None\"";
      return false;
    }
    g.box_shadow = value == "Box";
  }
  if (!member(d, "anchor") && member(d, "size"))
    g.anchor = {0, (g.block_depth ? g.block_depth : g.size[1]) - 1};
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
  if (auto image = read_string(member(d, "image_top")))
    t.image_top = *image;
  if (auto image = read_string(member(d, "image_side")))
    t.image_side = *image;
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

extern const std::initializer_list<const char*> kGroupKeys{
    "id", "name", "kind", "color", "size", "anchor", "variants", "variant_weights",
    "block_depth", "box", "solid", "shadow"};
extern const std::initializer_list<const char*> kTileKeys{
    "id", "image", "image_top", "image_side", "animation", "frame_rate", "group", "corners", "stamp_cell", "weight"};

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
    if (g.kind != tile_group_kind::Stamp) {
      g.size = {1, 1};
      g.anchor = {0, 0};
    }
  }
  // A terrain group's tile without explicit corners is a full tile of it.
  for (auto& t : def.tiles) {
    fix(t.properties);
    if (t.corners.empty() && t.group) {
      auto g = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& x) { return x.id == t.group; });
      if (g != def.groups.end() && g->kind == tile_group_kind::Terrain)
        t.corners.assign(kTileVertices, t.group);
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

} // namespace tileset_json

using namespace tileset_json;

// ── Free functions ───────────────────────────────────────────────────────────

tile_collision parse_tile_collision(const std::string& value) {
  if (value == "Full")
    return tile_collision::Full;
  if (value == "RampLeft")
    return tile_collision::RampLeft;
  if (value == "RampRight")
    return tile_collision::RampRight;
  if (value == "Sprite")
    return tile_collision::Sprite;
  return tile_collision::None;
}

tile_occluder parse_tile_occluder(const std::string& value) {
  if (value == "Full")
    return tile_occluder::Full;
  if (value == "Collision")
    return tile_occluder::Collision;
  return tile_occluder::None;
}

tile_ambient_occluder parse_tile_ambient_occluder(const std::string& value) {
  if (value == "None")
    return tile_ambient_occluder::None;
  if (value == "Full")
    return tile_ambient_occluder::Full;
  return tile_ambient_occluder::Auto;
}

const std::vector<tile_property_def>& builtin_tile_properties() {
  static const std::vector<tile_property_def> kBuiltins{
      {"collision", tile_property_type::Key, std::string{"None"}},
      {"ramp_heights", tile_property_type::FloatList, std::vector<float>{0.0f, 1.0f}},
      {"nav_cost", tile_property_type::Float, 1.0f},
      {"occluder", tile_property_type::Key, std::string{"None"}},
      {"one_way", tile_property_type::Bool, false},
      {"ambient_occluder", tile_property_type::Key, std::string{"Auto"}},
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
    if (!check_orientation(*grid, error))
      return false;
    if (const json* ts = member(*grid, "tile_size")) {
      auto v = read_floats(ts);
      if (!v || v->size() != 2) {
        error = "grid tile_size must have 2 components";
        return false;
      }
      def.grid.tile_size = {(*v)[0], (*v)[1]};
    }
    if (const json* width = member(*grid, "isometric_width")) {
      const auto v = read_int(width);
      if (!v) {
        error = "grid isometric_width must be an integer";
        return false;
      }
      def.grid.isometric_width = *v;
    }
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
  grid["tile_size"] = {def.grid.tile_size.x, def.grid.tile_size.y};
  if (def.grid.isometric_width)
    grid["isometric_width"] = def.grid.isometric_width;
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
    j["kind"] = group_kind_name(g.kind);
    j["color"] = g.color;
    if (g.kind == tile_group_kind::Stamp) {
      j["size"] = g.size;
      j["anchor"] = g.anchor;
      j["variants"] = g.variants;
      if (!g.variant_weights.empty())
        j["variant_weights"] = g.variant_weights;
      if (g.block_depth)
        j["block_depth"] = g.block_depth;
    }
    if (g.kind == tile_group_kind::Building) {
      j["box"] = g.box;
      if (!g.solid.empty())
        j["solid"] = g.solid;
      j["shadow"] = g.box_shadow ? "Box" : "None";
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
    if (!t.image_top.empty())
      j["image_top"] = t.image_top;
    if (!t.image_side.empty())
      j["image_side"] = t.image_side;
    if (!t.animation.empty())
      j["animation"] = t.animation;
    if (!t.animation.empty() || t.frame_rate != 8.0f) // a building's image may be an animation
      j["frame_rate"] = t.frame_rate;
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
  if (def.grid.isometric_width < 0 || def.grid.isometric_width % 4) {
    error = "grid isometric_width must be a multiple of 4";
    return false;
  }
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
      if (t.corners.size() != static_cast<size_t>(kTileVertices)) {
        error = owner + " has " + std::to_string(t.corners.size()) + " corners; the grid needs " +
            std::to_string(kTileVertices);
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
    if (g.kind == tile_group_kind::Terrain)
      continue;
    if (!g.variant_weights.empty() && g.variant_weights.size() != g.variants.size()) {
      error = owner + " variant_weights must match its variants";
      return false;
    }
    if (g.kind == tile_group_kind::Building) {
      if (std::any_of(g.box.begin(), g.box.end(), [](int32_t n) { return n < 1 || n > kMaxBuildingEdge; })) {
        error = owner + " box must be 1 to " + std::to_string(kMaxBuildingEdge) + " cells along each edge";
        return false;
      }
      const auto bad_row = [&](const std::string& row) {
        return row.size() != static_cast<size_t>(g.box[0]) || row.find_first_not_of("#.") != std::string::npos;
      };
      if (!g.solid.empty() &&
          (g.solid.size() != static_cast<size_t>(g.box[1]) || std::any_of(g.solid.begin(), g.solid.end(), bad_row))) {
        error = owner + " solid must have " + std::to_string(g.box[1]) + " rows of " + std::to_string(g.box[0]) +
            " characters, '#' or '.'";
        return false;
      }
      if (g.variants.empty()) {
        error = owner + " has no variant";
        return false;
      }
      for (const auto& layout : g.variants) {
        const auto it = layout.size() == 1 ? tiles.find(layout[0]) : tiles.end();
        if (it == tiles.end() || it->second->group != g.id) {
          error = owner + " variants must be one tile of the building each";
          return false;
        }
      }
      continue;
    }
    if (g.size[0] <= 0 || g.size[1] <= 0) {
      error = owner + " size must be positive";
      return false;
    }
    if (g.anchor[0] < 0 || g.anchor[1] < 0 || g.anchor[0] >= g.size[0] || g.anchor[1] >= g.size[1]) {
      error = owner + " anchor is outside the stamp";
      return false;
    }
    if (g.block_depth < 0 || (g.block_depth && (g.block_depth >= g.size[0] || g.block_depth >= g.size[1]))) {
      error = owner + " block_depth must be smaller than its columns and rows";
      return false;
    }
    if (g.block_depth && (g.anchor[0] >= g.size[0] - g.block_depth || g.anchor[1] >= g.block_depth)) {
      error = owner + " anchor must be a cell of the block's top";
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
        if (row < g.block_depth && col >= g.size[0] - g.block_depth) {
          error = owner + " has a piece at " + std::to_string(col) + "," + std::to_string(row) +
              ", which is on no face of the block";
          return false;
        }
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

// ── Baked form ───────────────────────────────────────────────────────────────

namespace baked {

namespace {

constexpr format kTilesetFormat{{'G', 'T', 'S', 'T'}, kTilesetFormatVersion, "tileset"};

field value_field(const tile_property_value& v) {
  return std::visit([](const auto& x) { return field{x}; }, v);
}

tile_property_value value_of(const dynamic& n) {
  const field& f = required(n, key_t{"value"}, "value");
  if (f.is<bool>())
    return f.as<bool>();
  if (f.is<int32_t>())
    return f.as<int32_t>();
  if (f.is<float>())
    return f.as<float>();
  if (f.is<std::string>())
    return f.as<std::string>();
  if (f.is<std::vector<float>>())
    return f.as<std::vector<float>>();
  malformed("property value");
}

dynamic_ptr properties_node(const tile_property_map& props) {
  std::vector<std::pair<std::string, tile_property_value>> items(props.begin(), props.end());
  return make_list(items, [](const auto& item) {
    auto n = node();
    (*n)[key_t{"name"}] = item.first;
    (*n)[key_t{"value"}] = value_field(item.second);
    return n;
  });
}

tile_property_map read_properties(const dynamic& d) {
  tile_property_map props;
  read_list(d, "properties", [&](const dynamic& n) { props[get<std::string>(n, "name")] = value_of(n); });
  return props;
}

std::array<int32_t, 2> pair_of(const dynamic& d, const char* name) {
  const auto v = get<std::vector<int32_t>>(d, name);
  if (v.size() != 2)
    malformed(std::string{"\""} + name + "\"");
  return {v[0], v[1]};
}

} // namespace

std::vector<uint8_t> encode_tileset(const tileset_definition& def) {
  auto root = node();
  (*root)[key_t{"atlas"}] = def.atlas;
  auto grid = node();
  (*grid)[key_t{"tile_size"}] = std::vector<float>{def.grid.tile_size.x, def.grid.tile_size.y};
  (*grid)[key_t{"isometric_width"}] = def.grid.isometric_width;
  (*root)[key_t{"grid"}] = grid;
  (*root)[key_t{"next_tile_id"}] = def.next_tile_id;
  (*root)[key_t{"next_group_id"}] = def.next_group_id;
  (*root)[key_t{"schema"}] = make_list(def.schema, [](const tile_property_def& p) {
    auto n = node();
    (*n)[key_t{"name"}] = p.name;
    (*n)[key_t{"type"}] = static_cast<int32_t>(p.type);
    (*n)[key_t{"value"}] = value_field(p.default_value);
    return n;
  });
  (*root)[key_t{"groups"}] = make_list(def.groups, [](const tile_group& g) {
    auto n = node();
    (*n)[key_t{"id"}] = g.id;
    (*n)[key_t{"name"}] = g.name;
    (*n)[key_t{"kind"}] = static_cast<int32_t>(g.kind);
    (*n)[key_t{"color"}] = std::vector<float>(g.color.begin(), g.color.end());
    (*n)[key_t{"properties"}] = properties_node(g.properties);
    (*n)[key_t{"size"}] = std::vector<int32_t>(g.size.begin(), g.size.end());
    (*n)[key_t{"anchor"}] = std::vector<int32_t>(g.anchor.begin(), g.anchor.end());
    (*n)[key_t{"variants"}] = make_list(g.variants, [](const std::vector<int32_t>& v) {
      auto item = node();
      (*item)[key_t{"layout"}] = v;
      return item;
    });
    (*n)[key_t{"variant_weights"}] = g.variant_weights;
    (*n)[key_t{"block_depth"}] = g.block_depth;
    (*n)[key_t{"box"}] = std::vector<int32_t>(g.box.begin(), g.box.end());
    (*n)[key_t{"solid"}] = make_string_list(g.solid);
    (*n)[key_t{"box_shadow"}] = g.box_shadow;
    return n;
  });
  (*root)[key_t{"tiles"}] = make_list(def.tiles, [](const tile_def& t) {
    auto n = node();
    (*n)[key_t{"id"}] = t.id;
    (*n)[key_t{"image"}] = t.image;
    (*n)[key_t{"image_top"}] = t.image_top;
    (*n)[key_t{"image_side"}] = t.image_side;
    (*n)[key_t{"animation"}] = t.animation;
    (*n)[key_t{"frame_rate"}] = t.frame_rate;
    (*n)[key_t{"group"}] = t.group;
    (*n)[key_t{"corners"}] = t.corners;
    (*n)[key_t{"stamp_cell"}] = std::vector<int32_t>(t.stamp_cell.begin(), t.stamp_cell.end());
    (*n)[key_t{"weight"}] = t.weight;
    (*n)[key_t{"properties"}] = properties_node(t.properties);
    return n;
  });
  return write(kTilesetFormat, *root);
}

tileset_definition decode_tileset(const uint8_t* bytes, size_t size) {
  tileset_definition def = decode(kTilesetFormat, bytes, size, [](const dynamic& root) {
    auto enum_of = [](const dynamic& d, const char* name, int32_t count) {
      const int32_t v = get<int32_t>(d, name);
      if (v < 0 || v >= count)
        malformed(std::string{"\""} + name + "\"");
      return v;
    };
    tileset_definition def;
    def.atlas = get<std::string>(root, "atlas");
    const dynamic& grid = child(root, "grid");
    const auto ts = get<std::vector<float>>(grid, "tile_size");
    if (ts.size() != 2)
      malformed("\"tile_size\"");
    def.grid.tile_size = {ts[0], ts[1]};
    def.grid.isometric_width = get<int32_t>(grid, "isometric_width");
    def.next_tile_id = get<int32_t>(root, "next_tile_id");
    def.next_group_id = get<int32_t>(root, "next_group_id");
    read_list(root, "schema", [&](const dynamic& n) {
      tile_property_def p;
      p.name = get<std::string>(n, "name");
      p.type = static_cast<tile_property_type>(enum_of(n, "type", 6));
      p.default_value = value_of(n);
      def.schema.push_back(std::move(p));
    });
    read_list(root, "groups", [&](const dynamic& n) {
      tile_group g;
      g.id = get<int32_t>(n, "id");
      g.name = get<std::string>(n, "name");
      g.kind = static_cast<tile_group_kind>(enum_of(n, "kind", 3));
      const auto color = get<std::vector<float>>(n, "color");
      if (color.size() != 4)
        malformed("\"color\"");
      std::copy(color.begin(), color.end(), g.color.begin());
      g.properties = read_properties(n);
      g.size = pair_of(n, "size");
      g.anchor = pair_of(n, "anchor");
      read_list(n, "variants", [&](const dynamic& v) { g.variants.push_back(get<std::vector<int32_t>>(v, "layout")); });
      g.variant_weights = get<std::vector<float>>(n, "variant_weights");
      g.block_depth = get<int32_t>(n, "block_depth");
      const auto box = get<std::vector<int32_t>>(n, "box");
      if (box.size() != 3)
        malformed("\"box\"");
      std::copy(box.begin(), box.end(), g.box.begin());
      g.solid = read_string_list(n, "solid");
      g.box_shadow = get<bool>(n, "box_shadow");
      def.groups.push_back(std::move(g));
    });
    read_list(root, "tiles", [&](const dynamic& n) {
      tile_def t;
      t.id = get<int32_t>(n, "id");
      t.image = get<std::string>(n, "image");
      t.image_top = get<std::string>(n, "image_top");
      t.image_side = get<std::string>(n, "image_side");
      t.animation = get<std::string>(n, "animation");
      t.frame_rate = get<float>(n, "frame_rate");
      t.group = get<int32_t>(n, "group");
      t.corners = get<std::vector<int32_t>>(n, "corners");
      t.stamp_cell = pair_of(n, "stamp_cell");
      t.weight = get<float>(n, "weight");
      t.properties = read_properties(n);
      def.tiles.push_back(std::move(t));
    });
    return def;
  });
  std::string error;
  if (!validate_tileset(def, error))
    throw baked_error("tileset: " + error + " (rebuild the assets)");
  return def;
}

} // namespace baked

} // namespace bdg::genie
