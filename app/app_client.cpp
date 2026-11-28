// MIT License © 2026 Binary Dice Games
/// @file app_client.cpp
#include "app/app_client.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

namespace bdg::genie::app {

using bdg::bison::operator""_key;
namespace bison = bdg::bison;

std::string app_client::scene_name_for(const std::string& scene_path) {
  return std::filesystem::path{scene_path}.stem().string();
}

void app_client::setup() {
  const std::string name = scene_name_for(options_.scene_path);
  try {
    auto scenes = find_manager("scene_manager").get();
    bison::dynamic params;
    params["path"_key] = options_.scene_path;
    params["name"_key] = bison::key_t{name};
    scenes.call("load"_key, std::move(params)).get();
  } catch (const std::exception& e) {
    throw app_error(kExitSceneLoad, "cannot load scene " + options_.scene_path + ": " + e.what());
  }

  if (!options_.input_maps.empty()) {
    auto input = find_manager("input_manager").get();
    for (const auto& file : options_.input_maps) {
      try {
        bison::dynamic load;
        load["path"_key] = file;
        bison::dynamic loaded = input.call("load_action_maps"_key, std::move(load)).get();
        for (size_t i = 0;; ++i) {
          const auto* map_name = loaded.findField<std::string>(bison::key_t{static_cast<bison::hash_t>(i)});
          if (!map_name)
            break;
          bison::dynamic enable;
          enable["name"_key] = *map_name;
          input.call("enable_action_map"_key, std::move(enable)).get();
        }
      } catch (const std::exception& e) {
        throw app_error(kExitError, "cannot load input map " + file + ": " + e.what());
      }
    }
  }

  // The scene's key name must be resolvable for the Hierarchy and status
  // line (bison's key-name registry is per process, shared with the
  // in-memory server).
  bison::register_key_name(bison::hash(name.c_str()), name);
  const bool editor = options_.mode == app_mode::editor;
  auto shell = instantiate("genie"_key, editor ? "EditorShell"_key : "GameShell"_key).get();
  bison::dynamic fields;
  fields["scene"_key] = name;
  if (editor)
    fields["scene_path"_key] = options_.scene_path;
  shell.set(std::move(fields)).get();
  proxies_.push_back(std::move(shell));
}

void app_client::on_session() {
  setup();
  std::cout << kReadyMarker << std::endl;
  while (!should_quit_ || !should_quit_())
    std::this_thread::sleep_for(std::chrono::milliseconds{16});
}

} // namespace bdg::genie::app
