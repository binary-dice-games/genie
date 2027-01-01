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

namespace {

/// `genie::kLoadingScreenName`, whose header needs the server's libraries.
constexpr const char* kLoadingScreenName = "__loading";

} // namespace

std::string app_client::scene_name_for(const std::string& scene_path) {
  return std::filesystem::path{scene_path}.stem().string();
}

void app_client::setup() {
  const std::string name = scene_name_for(options_.scene_path);
  const bool editor = options_.mode == app_mode::editor;
  // With a loading screen (game only) the scene loads in the background and
  // the shell shows the screen meanwhile (spec/35_async_loading section 5).
  const bool in_background = !editor && !options_.loading_scene.empty();
  // The game language before anything is shown (spec/44_game_ui section
  // 7.3): --lang, else the saved choice, else the system language.
  try {
    auto l10n = find_manager("localization_manager").get();
    bison::dynamic params;
    params["language"_key] = options_.language;
    l10n.call("startup_language"_key, std::move(params)).get();
  } catch (const std::exception& e) {
    throw app_error(kExitBadOption, std::string{"cannot set the language: "} + e.what());
  }
  auto load_now = [this](const std::string& path, const std::string& as) {
    try {
      auto scenes = find_manager("scene_manager").get();
      bison::dynamic params;
      params["path"_key] = path;
      params["name"_key] = bison::key_t{as};
      scenes.call("load"_key, std::move(params)).get();
    } catch (const std::exception& e) {
      throw app_error(kExitSceneLoad, "cannot load scene " + path + ": " + e.what());
    }
  };
  load_now(in_background ? options_.loading_scene : options_.scene_path, in_background ? kLoadingScreenName : name);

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
  auto shell = instantiate("genie"_key, editor ? "EditorShell"_key : "GameShell"_key).get();
  bison::dynamic fields;
  fields["scene"_key] = name;
  if (editor)
    fields["scene_path"_key] = options_.scene_path;
  else if (options_.perf)
    fields["perf"_key] = std::string{"compact"};
  shell.set(std::move(fields)).get();
  proxies_.push_back(std::move(shell));

  if (in_background)
    load_behind_screen(name);
  if (!editor)
    wait_for_start();
  start_network();
}

void app_client::load_behind_screen(const std::string& name) {
  try {
    auto loader = instantiate("genie"_key, "__GenieSceneLoader"_key).get();
    bison::dynamic params;
    params["path"_key] = options_.scene_path;
    params["name"_key] = name;
    params["loading_scene"_key] = std::string{kLoadingScreenName};
    const auto request = loader.call("load_async"_key, std::move(params)).get().get_as<int32_t>("request"_key);
    while (!should_quit_ || !should_quit_()) {
      bison::dynamic query;
      query["request"_key] = request;
      const auto status = loader.call("status"_key, std::move(query)).get();
      const auto state = status.get_as<std::string>("state"_key, std::string{});
      if (state == "done")
        break;
      if (state == "failed" || state == "cancelled")
        throw std::runtime_error(status.get_as<std::string>("error"_key, state));
      std::this_thread::sleep_for(std::chrono::milliseconds{16});
    }
  } catch (const std::exception& e) {
    throw app_error(kExitSceneLoad, "cannot load scene " + options_.scene_path + ": " + e.what());
  }
}

void app_client::wait_for_start() {
  auto scenes = find_manager("scene_manager").get();
  while (!should_quit_ || !should_quit_()) {
    if (scenes.call("started"_key, bison::dynamic{}).get().get_as<bool>("started"_key, false))
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds{16});
  }
}

void app_client::start_network() {
  const net_request& net = options_.net;
  if (net.action == net_request::none)
    return;
  const bool hosting = net.action == net_request::host;
  try {
    auto mgr = find_manager("network_manager").get();
    bison::dynamic params;
    if (net.port != 0)
      params["port"_key] = net.port;
    if (!net.name.empty())
      params["name"_key] = net.name;
    if (hosting) {
      params["mode"_key] = net.mode;
      mgr.call("host"_key, std::move(params)).get();
    } else {
      params["address"_key] = net.address;
      mgr.call("connect"_key, std::move(params)).get();
    }
  } catch (const std::exception& e) {
    throw app_error(kExitError, std::string(hosting ? "cannot host: " : "cannot connect: ") + e.what());
  }
  if (hosting)
    std::cout << "[genie] hosting (" << net.mode << ")" << std::endl;
  else
    std::cout << "[genie] connecting to " << net.address << std::endl;
}

void app_client::on_session() {
  setup();
  if (options_.on_ready)
    options_.on_ready();
  std::cout << kReadyMarker << std::endl;
  while (!should_quit_ || !should_quit_())
    std::this_thread::sleep_for(std::chrono::milliseconds{16});
}

} // namespace bdg::genie::app
