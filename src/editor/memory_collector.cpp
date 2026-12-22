// MIT License © 2026 Binary Dice Games
/// @file memory_collector.cpp
#include "src/editor/memory_collector.hpp"

#include "src/audio/audio_manager.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_ao.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/video/video_manager.hpp"

#include <string>
#include <unordered_map>

namespace bdg::genie {

using namespace bdg::bison;

void collect_session_memory(context& gs, std::vector<perf::memory_item>& out) {
  using perf::memory_category;
  using perf::memory_domain;
  std::unordered_map<uint32_t, std::string> object_names;
  auto name_of = [](object& obj) {
    const std::string name = obj.get_as<std::string>("name"_key, std::string{});
    return name.empty() ? std::string{"(unnamed)"} : name;
  };
  if (gs.scene_manager)
    gs.scene_manager->for_each_scene([&](key_t, scene& sc) {
      sc.for_each_layer_ordered([&](key_t, layer& lyr) {
        lyr.for_each_descendant([&](object& obj) {
          object_names[obj.get_as<key_t>("id"_key, key_t{}).id] = name_of(obj);
          auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TilemapComponent"_key));
          if (!map)
            return;
          if (const uint64_t bytes = map->memory_bytes())
            out.push_back({memory_domain::system, memory_category::geometry, name_of(obj), "tilemap cells", bytes});
          if (const auto& ao = map->ao_cache())
            out.push_back({memory_domain::system, memory_category::geometry, name_of(obj), "tilemap ambient occlusion",
                ao->memory_bytes()});
        });
      });
    });

  if (gs.particle_manager)
    for (const auto& pool : gs.particle_manager->memory_usage()) {
      if (pool.bytes == 0)
        continue;
      auto it = object_names.find(pool.emitter.id);
      out.push_back({memory_domain::system, memory_category::geometry,
          it != object_names.end() ? it->second : std::string{"Particle emitter"},
          std::to_string(pool.particles) + " particles", pool.bytes});
    }
  if (gs.audio_manager)
    gs.audio_manager->memory_usage(out);
  if (gs.video_manager)
    gs.video_manager->memory_usage(out);
  if (gs.script_manager && gs.script_manager->runtime()) {
    if (const int64_t heap = gs.script_manager->runtime()->heap_bytes(); heap > 0)
      out.push_back({memory_domain::system, memory_category::scripts, "Python heap", "all scripts",
          static_cast<uint64_t>(heap)});
  }
}

} // namespace bdg::genie
