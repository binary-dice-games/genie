// MIT License © 2026 Binary Dice Games
/// @file demo_extension.cpp
/// @brief The demo project's extension: in a scene with a
///        `DemoPredictionComponent`, the host gives every player a predicted
///        mover and shows the prediction counters.
#include "demo_mover.hpp"

#include "src/extensions/extension.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/input/input_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>

namespace bdg::genie::demo {

using namespace bdg::bison;

namespace {

/// How far the host pushes the other players to force a correction.
constexpr float kShove = 60.0f;

struct session_state {
  bool shove_was_down = false;
};

std::unordered_map<std::string, object*> objects_by_name(scene& sc) {
  std::unordered_map<std::string, object*> out;
  sc.for_each_layer_ordered([&](bison::key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) {
      out.emplace(obj.get_as<std::string>("name"_key, std::string{}), &obj);
    });
  });
  return out;
}

void set_text(const std::unordered_map<std::string, object*>& objects, const char* name, const std::string& value) {
  auto it = objects.find(name);
  if (it == objects.end())
    return;
  if (component* text = it->second->find_component("TextComponent"_key))
    if (text->get_as<std::string>("text"_key, std::string{}) != value)
      (*text)["text"_key] = value;
}

class demo_extension : public extension {
 public:
  const char* name() const override { return "demo"; }

  void register_classes() override { register_demo_classes(); }

  void on_session_created(context& ctx) override {
    std::weak_ptr<input_manager> input = ctx.input_manager;
    ctx.network_manager->register_simulation(std::make_shared<demo_mover_simulation>([input] {
      mover_input in;
      if (auto i = input.lock()) {
        const vec2 move = i->action_value2d("Move");
        in = {move.x, move.y, i->action_pressed("Action")};
      }
      return in;
    }));
  }

  void on_tick(context& ctx, scene& sc, float) override {
    bool arena = false;
    sc.for_each_component<component>(
        "DemoPredictionComponent"_key, [&](layer&, object&, component&) { arena = true; });
    if (!arena)
      return;
    network_manager& net = *ctx.network_manager;
    auto objects = objects_by_name(sc);
    if (net.is_host()) {
      for (uint8_t peer : net.peer_ids())
        if (!objects.count("Mover" + std::to_string(peer)))
          spawn(ctx, peer);
      shove(ctx, sc);
    }
    show(net, objects);
  }

 private:
  void spawn(context& ctx, uint8_t peer) {
    const std::array<float, 3> at{-100.0f + 80.0f * static_cast<float>(peer - 1), 40.0f, 0.0f};
    auto obj = ctx.prefab_manager->instantiate_prefab("prefabs/avatar.prefab", ctx.scene_manager->active(),
        "World"_key, nullptr, "Mover" + std::to_string(peer), at);
    if (!obj)
      return;
    // The avatar prefab is the script demo's: its body and script go.
    obj->remove_component("RigidbodyComponent"_key);
    obj->remove_component("ScriptComponent"_key);
    if (component* net = obj->find_component("NetworkComponent"_key))
      (*net)["authority"_key] = "Predicted"_key;
    obj->set_component("DemoMoverComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<demo_mover_component>("genie"_key, "DemoMoverComponent"_key))});
    ctx.network_manager->set_owner(*obj, peer);
  }

  /// Interact (E), on the host: push everybody else, so their prediction is
  /// wrong and corrects itself.
  void shove(context& ctx, scene& sc) {
    auto& state = ctx.extensions->state<session_state>(*this);
    const bool down = ctx.input_manager->action_pressed("Interact");
    const bool pressed = down && !state.shove_was_down;
    state.shove_was_down = down;
    if (!pressed)
      return;
    network_manager& net = *ctx.network_manager;
    sc.for_each_component<component>("DemoMoverComponent"_key, [&](layer&, object& obj, component&) {
      if (net.active() && net.owner_peer(obj) == net.local_peer())
        return;
      if (auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key)))
        pose->set_position(pose->position().x, pose->position().y - kShove);
    });
  }

  void show(network_manager& net, const std::unordered_map<std::string, object*>& objects) {
    char line[160];
    if (!net.active()) {
      std::snprintf(line, sizeof(line), "Offline. Start with --net_host, join with --net_connect=127.0.0.1");
    } else if (net.is_host()) {
      std::snprintf(line, sizeof(line), "Host - %zu players - input held: %zu", net.peer_ids().size(),
          net.buffered_commands());
    } else {
      std::snprintf(line, sizeof(line), "Player %d - ping %d ms - corrections/s %.0f (%.1f units)",
          static_cast<int>(net.local_peer()), static_cast<int>(net.clock().best_rtt()), net.corrections_per_s(),
          net.mean_correction_error());
    }
    set_text(objects, "NetInfo", line);
    set_text(objects, "Status", net.is_host() ? "WASD: move  Space: dash  E: shove the others"
                                              : "WASD: move  Space: dash");
  }
};

} // namespace

} // namespace bdg::genie::demo

GENIE_DEFINE_EXTENSION(bdg::genie::demo::demo_extension)
