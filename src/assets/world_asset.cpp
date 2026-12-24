// MIT License © 2026 Binary Dice Games
/// @file world_asset.cpp
#include "src/assets/world_asset.hpp"

#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scripting/script_attributes.hpp"

#include <nlohmann/json.hpp>

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr size_t kMaxWorldBytes = 16u << 20;

template <typename T>
dynamic value_reply(T value) {
  dynamic result;
  result["value"_key] = std::move(value);
  return result;
}

vec3 point_param(const dynamic& p) {
  return {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f), p.get_as<float>("z"_key, 0.0f)};
}

/// @brief The entry of the scene named by the "scene" parameter, or throw.
const world_scene& scene_param(const world_definition& world, const dynamic& p) {
  const std::string path = p.get_as<std::string>("scene"_key, std::string{});
  const auto i = world.find(path);
  if (!i)
    throw std::runtime_error("scene \"" + path + "\" is not in the world");
  return world.scenes[*i];
}

dynamic rect_reply(const rect& r) {
  return value_reply(std::vector<float>{r.min.x, r.min.y, r.max.x, r.max.y});
}

} // namespace

bool world_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto reader = vfs::open(resolved_path);
  if (!reader || reader->size() > kMaxWorldBytes)
    return false;
  std::vector<uint8_t> bytes(static_cast<size_t>(reader->size()));
  if (reader->read(bytes.data(), bytes.size()) != bytes.size())
    return false;
  try {
    publish(decode_world(bytes.data(), bytes.size()));
  } catch (const std::runtime_error& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  return true;
}

std::shared_ptr<const world_definition> world_asset::data() const {
  std::lock_guard lock(data_mutex_);
  return data_;
}

void world_asset::set_data(world_definition data) {
  auto lock = write_lock();
  publish(std::move(data));
}

void world_asset::publish(world_definition data) {
  {
    std::lock_guard lock(data_mutex_);
    data_ = std::make_shared<const world_definition>(std::move(data));
  }
  as<int32_t>("revision"_key) = get_as<int32_t>("revision"_key, 0) + 1;
}

int32_t world_asset::revision() const {
  auto lock = read_lock();
  return get_as<int32_t>("revision"_key, 0);
}

void register_world_asset() {
  auto proto = dynamic_ptr{"WorldAsset"_rkey, {}};
  proto->addField("path"_rkey,
      field{std::string{""}, attr<DisplayName>("Path"),
          attr<Description>("Resource-relative path of the baked .world file."), attr<Category>("Content"),
          attr<ScriptReadOnly>()});
  proto->addField("revision"_rkey,
      field{int32_t{0}, attr<DisplayName>("Revision"), attr<Description>("Bumped on every content change."),
          attr<Category>("Content"), attr<ScriptReadOnly>()});

  using args = std::vector<std::string>;
  auto add = [&](key_t key, const char* name, args script_args, const char* help, auto fn) {
    proto->addMethod(key,
        method{[fn](dynamic& self, const dynamic& p) -> dynamic {
                 return fn(*static_cast<world_asset&>(self).data(), p);
               },
            attr<DisplayName>(name), attr<Description>(help), attr<Scriptable>(),
            attr<ScriptArgs>(std::move(script_args))});
  };
  add("scene_to_world"_rkey, "scene_to_world", {"scene:str", "x:float", "y:float", "z:float"},
      "World position of a point in a scene's own coordinates. Params: \"scene\" (path), \"x\", \"y\", \"z\". "
      "Returns (x, y, z).",
      [](const world_definition& world, const dynamic& p) {
        const vec3 local = point_param(p);
        const vec3 w = world.with_map_point(local, scene_param(world, p).to_world(world.map_point(local)));
        return value_reply(std::vector<float>{w.x, w.y, w.z});
      });
  add("world_to_scene"_rkey, "world_to_scene", {"scene:str", "x:float", "y:float", "z:float"},
      "Position in a scene's own coordinates of a world point. Params: \"scene\" (path), \"x\", \"y\", \"z\". "
      "Returns (x, y, z).",
      [](const world_definition& world, const dynamic& p) {
        const vec3 w = point_param(p);
        const vec3 local = world.with_map_point(w, scene_param(world, p).to_local(world.map_point(w)));
        return value_reply(std::vector<float>{local.x, local.y, local.z});
      });
  add("scene_at"_rkey, "scene_at", {"x:float", "y:float", "z:float"},
      "Path of the scene whose bounds contain a world point, or \"\". Params: \"x\", \"y\", \"z\".",
      [](const world_definition& world, const dynamic& p) {
        const auto i = world.at(world.map_point(point_param(p)));
        return value_reply(i ? world.scenes[*i].scene : std::string{});
      });
  add("scene_bounds"_rkey, "scene_bounds", {"scene:str"},
      "A scene's bounds in its own map coordinates: (left, top, right, bottom). Params: \"scene\" (path).",
      [](const world_definition& world, const dynamic& p) { return rect_reply(scene_param(world, p).local_bounds()); });
  add("world_bounds"_rkey, "world_bounds", {"scene:str"},
      "A scene's bounds on the world's map: (left, top, right, bottom). Params: \"scene\" (path).",
      [](const world_definition& world, const dynamic& p) { return rect_reply(scene_param(world, p).world_bounds()); });
  add("scenes_json"_rkey, "scenes_json", {}, "The paths of the world's scenes, as a JSON array.",
      [](const world_definition& world, const dynamic&) {
        nlohmann::json list = nlohmann::json::array();
        for (const world_scene& s : world.scenes)
          if (!s.scene.empty())
            list.push_back(s.scene);
        return value_reply(list.dump());
      });

  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<world_asset>("genie"_key, "WorldAsset"_key));
}

} // namespace bdg::genie
