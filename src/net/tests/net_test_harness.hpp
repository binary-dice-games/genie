// MIT License © 2026 Binary Dice Games
/**
 * @file net_test_harness.hpp
 * @brief Several genie apps in one process over a manual-clock loopback hub
 *        (spec/39_networking/DESIGN.md section 15).
 *
 * Each `net_test_app` has its own sandbox directory, scene manager, event
 * manager and network manager. `net_test_world::step()` advances the hub
 * clock and runs every app's `debug_step()`, so a test is deterministic.
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/net/loopback_driver.hpp"
#include "src/net/network_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/network_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::test {

namespace fs = std::filesystem;
using namespace bdg::bison;

/// @brief Fixed loopback port of the test host.
inline constexpr uint16_t kTestPort = 7777;

/// @brief One app: sandbox, scenes, events, network.
struct net_test_app {
  /// @param make_driver  Replaces the loopback driver (UDP tests); such
  ///        apps use the real clock and do not listen for direct links.
  net_test_app(const loopback_hub_ptr& hub, const std::string& name, const net_settings& settings,
      std::function<std::unique_ptr<net_driver>()> make_driver = {}) {
    res = fs::temp_directory_path() /
        ("genie_net_" + std::to_string(bison::rmi::shared::generate_id().id) + "_" + name);
    fs::create_directories(res);
    scenes = scene_manager::instantiate(res);
    events = event_manager::instantiate();
    net_services svc;
    svc.scenes = scenes;
    svc.events = events;
    if (make_driver) {
      svc.make_driver = std::move(make_driver);
    } else {
      svc.clock = hub->clock();
      svc.make_driver = [hub, name]() -> std::unique_ptr<net_driver> {
        return std::make_unique<loopback_driver>(hub, name);
      };
    }
    const bool loopback = static_cast<bool>(svc.clock);
    svc.project_id = "net_test";
    svc.content_hash = [dir = res] { return project_content_hash(dir); };
    svc.settings = settings;
    net = network_manager::instantiate(std::move(svc));
    net->set_display_name(name);
    if (loopback)
      net->set_listen_endpoint(net_endpoint{name, kTestPort});
  }
  ~net_test_app() {
    net.reset();
    std::error_code ec;
    fs::remove_all(res, ec);
  }

  /// @brief The scene the session replicates (or the active one).
  scene_ptr sc() const {
    auto s = net->net_scene();
    return s ? s : scenes->active_scene();
  }
  /// @brief Find an object of the replicated scene by name.
  object* find(const std::string& name) const {
    object* out = nullptr;
    if (auto s = sc())
      s->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
        lyr.for_each_descendant([&](object& o) {
          if (!out && o.get_as<std::string>(bison::key_t{"name"}, std::string{}) == name)
            out = &o;
        });
      });
    return out;
  }
  /// @brief Count objects named @p name.
  int count(const std::string& name) const {
    int n = 0;
    if (auto s = sc())
      s->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
        lyr.for_each_descendant([&](object& o) {
          if (o.get_as<std::string>(bison::key_t{"name"}, std::string{}) == name)
            ++n;
        });
      });
    return n;
  }
  /// @brief Record every event of @p channel (names in order).
  std::shared_ptr<std::vector<dynamic_ptr>> record(const std::string& channel) {
    auto out = std::make_shared<std::vector<dynamic_ptr>>();
    events->subscribe(bison::key_t{channel}, [out](const auto& ev) { out->push_back(ev.params); });
    return out;
  }
  void dispatch() { events->dispatch(); }

  fs::path res;
  scene_manager_ptr scenes;
  event_manager_ptr events;
  network_manager_ptr net;
};

/// @brief Create a pose + network object (not attached).
inline std::shared_ptr<object> make_net_object(const std::string& name, float x, float y, bool owner_authority = false,
    int32_t owner = 0, bool interpolate = false) {
  auto obj = object::create(name);
  auto pose = dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto nc = dynamic::instantiate<network_component>("genie"_key, "NetworkComponent"_key);
  if (owner_authority)
    (*nc)["authority"_key] = bison::key_t{"Owner"};
  nc->set_owner(owner);
  (*nc)["interpolate"_key] = interpolate;
  obj->set_component("NetworkComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(nc)});
  return obj;
}

inline pose_component* pose_of(object* obj) {
  return obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
}

inline std::vector<float> position_of(object* obj) {
  auto* pose = pose_of(obj);
  if (!pose)
    return {};
  return pose->get_as<std::vector<float>>("position"_key, std::vector<float>{});
}

/// @brief Several apps on one hub.
struct net_test_world {
  explicit net_test_world(net_settings s = {}) : settings(s) {
    register_engine_classes();
    hub = std::make_shared<loopback_hub>(true);
    hub->set_time(1000);
  }

  net_test_app& add(const std::string& name, std::function<std::unique_ptr<net_driver>()> make_driver = {}) {
    apps.push_back(std::make_unique<net_test_app>(hub, name, settings, std::move(make_driver)));
    return *apps.back();
  }

  /// @brief Advance the clock by @p ms and step every app once.
  void step(int64_t ms = 33) {
    hub->advance(ms);
    for (auto& a : apps)
      a->net->debug_step();
  }

  /// @brief Step until @p done or @p max_steps; returns @p done().
  bool step_until(const std::function<bool()>& done, int max_steps = 400, int64_t ms = 33) {
    for (int i = 0; i < max_steps && !done(); ++i)
      step(ms);
    return done();
  }

  /// @brief Save @p sc as @p rel into every app's sandbox (same file for all).
  void save_everywhere(const scene& sc, const std::string& rel) {
    sc.save(rel, apps.front()->res);
    for (size_t i = 1; i < apps.size(); ++i) {
      fs::create_directories((apps[i]->res / rel).parent_path());
      fs::copy_file(apps.front()->res / rel, apps[i]->res / rel, fs::copy_options::overwrite_existing);
    }
  }

  net_settings settings;
  loopback_hub_ptr hub;
  std::vector<std::unique_ptr<net_test_app>> apps;
};

/**
 * @brief Build an "arena" scene with a layer "L" and @p objects, save it to
 *        every app, and load it as the active scene of app 0 (the host).
 */
inline scene_ptr make_arena(net_test_world& w, const std::vector<std::shared_ptr<object>>& objects,
    const std::string& rel = "arena.scene", const std::string& name = "Arena") {
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  (*lyr)["name"_key] = std::string{"L"};
  sc->add_layer(bison::key_t{"L"}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  for (const auto& o : objects)
    lyr->add_object(bison::key_t{o->get_as<std::string>("name"_key, std::string{})},
        dynamic_ptr{std::static_pointer_cast<dynamic>(o)});
  w.save_everywhere(*sc, rel);
  bison::register_key_name(bison::key_t{name}.id, name);
  auto loaded = w.apps.front()->scenes->load(rel, bison::key_t{name});
  w.apps.front()->scenes->apply_switch();
  return loaded;
}

/// @brief Host on app 0, join every other app, step until all are
///        connected; false on timeout.
inline bool start_session(net_test_world& w, net_mode mode = net_mode::client_server) {
  w.apps.front()->net->host(kTestPort, mode, "host");
  for (size_t i = 1; i < w.apps.size(); ++i)
    w.apps[i]->net->connect("host", kTestPort);
  return w.step_until([&] {
    for (size_t i = 1; i < w.apps.size(); ++i)
      if (w.apps[i]->net->state() != net_state::connected)
        return false;
    return true;
  });
}

} // namespace bdg::genie::test
