// MIT License © 2026 Binary Dice Games
/// @file world_definition.cpp
#include "src/baked/world_definition.hpp"
#include "src/baked/baked_tree.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;
using ordered_json = nlohmann::ordered_json;

namespace {

constexpr baked::format kWorldFormat{{'G', 'W', 'L', 'D'}, kWorldFormatVersion, "world"};

float number(const ordered_json& j, const std::string& where) {
  if (!j.is_number())
    throw std::runtime_error(where + " must be a number");
  const float v = j.get<float>();
  if (!std::isfinite(v))
    throw std::runtime_error(where + " is out of range");
  return v;
}

std::string text(const ordered_json& j, const char* key, const std::string& where) {
  const auto it = j.find(key);
  if (it == j.end())
    return {};
  if (!it->is_string())
    throw std::runtime_error(where + ": \"" + key + "\" must be a string");
  return it->get<std::string>();
}

/// @brief The pair @p key of @p j; (0, 0) when absent.
vec2 pair(const ordered_json& j, const char* key, const std::string& where) {
  const auto it = j.find(key);
  if (it == j.end())
    return {};
  const std::string at = where + ": \"" + key + "\"";
  if (!it->is_array() || it->size() != 2)
    throw std::runtime_error(at + " must be two numbers");
  return {number((*it)[0], at), number((*it)[1], at)};
}

/// @brief What both the source parser and the baked reader reject.
void validate(const world_definition& world) {
  if (!(world.grid >= 0.0f))
    throw std::runtime_error("\"grid\" must not be negative");
  for (size_t i = 0; i < world.scenes.size(); ++i) {
    const world_scene& s = world.scenes[i];
    const std::string where = "scenes[" + std::to_string(i) + "] (" + s.label() + ")";
    if (!(s.size.x >= kMinWorldSceneSize) || !(s.size.y >= kMinWorldSceneSize))
      throw std::runtime_error(where + ": \"size\" must be at least 1 x 1");
    // Conversions are looked up by scene, so a scene has one place.
    if (!s.scene.empty() && *world.find(s.scene) != i)
      throw std::runtime_error(where + ": the scene is already in the world");
  }
}

} // namespace

std::string world_scene::label() const {
  if (!name.empty())
    return name;
  if (scene.empty())
    return "(no scene)";
  const auto slash = scene.find_last_of('/');
  const std::string file = slash == std::string::npos ? scene : scene.substr(slash + 1);
  return file.substr(0, file.rfind('.'));
}

std::optional<size_t> world_definition::find(const std::string& scene) const {
  if (scene.empty())
    return std::nullopt;
  for (size_t i = 0; i < scenes.size(); ++i)
    if (scenes[i].scene == scene)
      return i;
  return std::nullopt;
}

std::optional<size_t> world_definition::at(vec2 map) const {
  for (size_t i = scenes.size(); i-- > 0;) {
    const rect r = scenes[i].world_bounds();
    if (map.x >= r.min.x && map.x < r.max.x && map.y >= r.min.y && map.y < r.max.y)
      return i;
  }
  return std::nullopt;
}

vec2 world_definition::map_point(const vec3& p) const {
  return plane == world_plane::side ? vec2{p.x, -p.z} : vec2{p.x, p.y};
}

vec3 world_definition::with_map_point(const vec3& p, vec2 map) const {
  return plane == world_plane::side ? vec3{map.x, p.y, -map.y} : vec3{map.x, map.y, p.z};
}

std::optional<vec3> world_definition::scene_to_world(const std::string& scene, const vec3& local) const {
  const auto i = find(scene);
  if (!i)
    return std::nullopt;
  return with_map_point(local, scenes[*i].to_world(map_point(local)));
}

std::optional<vec3> world_definition::world_to_scene(const std::string& scene, const vec3& world) const {
  const auto i = find(scene);
  if (!i)
    return std::nullopt;
  return with_map_point(world, scenes[*i].to_local(map_point(world)));
}

world_definition world_from_json(const std::string& source) {
  const auto j = ordered_json::parse(source, nullptr, /*allow_exceptions=*/false);
  if (!j.is_object())
    throw std::runtime_error("not a JSON object");
  world_definition out;
  const std::string plane = text(j, "plane", "world");
  if (plane == "Side")
    out.plane = world_plane::side;
  else if (!plane.empty() && plane != "Floor")
    throw std::runtime_error("\"plane\" must be \"Floor\" or \"Side\"");
  if (j.contains("grid"))
    out.grid = number(j["grid"], "\"grid\"");
  if (const auto scenes = j.find("scenes"); scenes != j.end()) {
    if (!scenes->is_array())
      throw std::runtime_error("\"scenes\" must be an array");
    for (const auto& entry : *scenes) {
      const std::string where = "scenes[" + std::to_string(out.scenes.size()) + "]";
      if (!entry.is_object())
        throw std::runtime_error(where + " must be an object");
      world_scene s;
      s.scene = text(entry, "scene", where);
      s.name = text(entry, "name", where);
      s.position = pair(entry, "position", where);
      s.size = pair(entry, "size", where);
      s.origin = pair(entry, "origin", where);
      out.scenes.push_back(std::move(s));
    }
  }
  validate(out);
  return out;
}

std::string world_to_json(const world_definition& world) {
  auto pair_of = [](vec2 v) { return ordered_json::array({v.x, v.y}); };
  ordered_json j;
  j["plane"] = world.plane == world_plane::side ? "Side" : "Floor";
  j["grid"] = world.grid;
  j["scenes"] = ordered_json::array();
  for (const world_scene& s : world.scenes) {
    ordered_json e;
    e["scene"] = s.scene;
    if (!s.name.empty())
      e["name"] = s.name;
    e["position"] = pair_of(s.position);
    e["size"] = pair_of(s.size);
    e["origin"] = pair_of(s.origin);
    j["scenes"].push_back(std::move(e));
  }
  return j.dump(2) + "\n";
}

std::vector<uint8_t> encode_world(const world_definition& world) {
  auto root = baked::node();
  (*root)[key_t{"side"}] = world.plane == world_plane::side;
  (*root)[key_t{"grid"}] = world.grid;
  (*root)[key_t{"scenes"}] = baked::make_list(world.scenes, [](const world_scene& s) {
    auto n = baked::node();
    (*n)[key_t{"scene"}] = s.scene;
    (*n)[key_t{"name"}] = s.name;
    (*n)[key_t{"x"}] = s.position.x;
    (*n)[key_t{"y"}] = s.position.y;
    (*n)[key_t{"width"}] = s.size.x;
    (*n)[key_t{"height"}] = s.size.y;
    (*n)[key_t{"origin_x"}] = s.origin.x;
    (*n)[key_t{"origin_y"}] = s.origin.y;
    return n;
  });
  return baked::write(kWorldFormat, *root);
}

world_definition decode_world(const uint8_t* bytes, size_t size) {
  return baked::decode(kWorldFormat, bytes, size, [](const dynamic& root) {
    world_definition out;
    out.plane = baked::get<bool>(root, "side") ? world_plane::side : world_plane::floor;
    out.grid = baked::get<float>(root, "grid");
    baked::read_list(root, "scenes", [&](const dynamic& n) {
      world_scene s;
      s.scene = baked::get<std::string>(n, "scene");
      s.name = baked::get<std::string>(n, "name");
      s.position = {baked::get<float>(n, "x"), baked::get<float>(n, "y")};
      s.size = {baked::get<float>(n, "width"), baked::get<float>(n, "height")};
      s.origin = {baked::get<float>(n, "origin_x"), baked::get<float>(n, "origin_y")};
      out.scenes.push_back(std::move(s));
    });
    validate(out);
    return out;
  });
}

} // namespace bdg::genie
