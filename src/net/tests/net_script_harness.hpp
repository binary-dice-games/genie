// MIT License © 2026 Binary Dice Games
/**
 * @file net_script_harness.hpp
 * @brief Script managers for the apps of a `net_test_world`
 *        (spec/39_networking PLAN steps 9 and 10).
 */
#pragma once

#include "src/net/tests/net_test_harness.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"

#include "context/context.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::test {

inline constexpr float kDt = 1.0f / 60.0f;

/// A script manager for one app.
struct app_scripts {
  explicit app_scripts(net_test_app& app, int callback_ms = 2000) {
    sync = std::make_shared<bdg::wish::sync_context>(
        std::in_place, std::make_unique<bdg::wish::context>(rmi::shared::generate_id()));
    script_services svc;
    svc.scenes = app.scenes;
    svc.events = app.events;
    svc.assets = asset_manager::instantiate(app.res, sync);
    svc.coroutines = coroutine_manager::instantiate();
    svc.resource_dir = app.res;
    std::weak_ptr<network_manager> weak = app.net;
    svc.network = [weak] { return weak.lock(); };
    script_limits limits;
    limits.callback_ms = callback_ms;
    limits.stuck_ms = callback_ms;
    limits.frame_ms = 10000;
    scripts = script_manager::instantiate(svc, limits);
  }
  ~app_scripts() { scripts->clear(); }

  /// Classes of the live instances, sorted.
  std::vector<std::string> classes() const {
    std::vector<std::string> out;
    for (const auto& s : scripts->runtime()->status())
      if (s.state == "ok")
        out.push_back(s.script);
    std::sort(out.begin(), out.end());
    return out;
  }

  std::shared_ptr<bdg::wish::sync_context> sync;
  script_manager_ptr scripts;
};

/// Write @p scripts (sandbox path -> source) into every app's sandbox.
inline void write_scripts(net_test_world& w, const std::map<std::string, std::string>& scripts) {
  for (auto& app : w.apps)
    for (const auto& [rel, source] : scripts) {
      std::ofstream out(app->res / rel);
      out << source;
    }
}

/// Give @p obj a ScriptComponent running @p scripts.
inline std::shared_ptr<object> scripted(std::shared_ptr<object> obj, const std::vector<std::string>& scripts) {
  auto sc = dynamic::instantiate<script_component>("genie"_key, "ScriptComponent"_key);
  for (const auto& s : scripts)
    sc->add_slot(s);
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
  return obj;
}

/// Tick every app's scripts, then step the network.
inline void frame(net_test_world& w, std::vector<std::unique_ptr<app_scripts>>& scripts) {
  for (auto& s : scripts)
    s->scripts->debug_step(kDt);
  w.step();
}

/// Values of @p events' @p key parameter, in order.
inline std::vector<std::string> strings_of(const std::shared_ptr<std::vector<dynamic_ptr>>& events, bison::key_t key) {
  std::vector<std::string> out;
  for (const auto& e : *events)
    out.push_back(e->get_as<std::string>(key, std::string{}));
  return out;
}

/// The NetVar @p name of @p obj (its ScriptComponent "net" map), or null.
inline const bison::field* netvar(object* obj, const std::string& name) {
  if (!obj)
    return nullptr;
  auto* sc = obj->find_component("ScriptComponent"_key);
  auto* map = sc ? sc->findField<dynamic_ptr>("net"_key) : nullptr;
  return (map && *map) ? (*map)->findField(bison::key_t{name}) : nullptr;
}

} // namespace bdg::genie::test
