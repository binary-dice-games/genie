// MIT License © 2026 Binary Dice Games
/// @file test_net_demo.cpp
/// @brief The demo project's multiplayer script over loopback
///        (spec/39_networking/PLAN.md step 12): the key opens the
///        host-authority door on every app, late joiners included.
#include "src/net/tests/net_script_harness.hpp"

#include <fstream>
#include <map>
#include <sstream>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

const std::string kScript = "multiplayer.py";

std::string demo_source() {
  std::ifstream in(GENIE_DEMO_MULTIPLAYER_SCRIPT);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

/// Give @p obj a component of @p klass (default field values).
void add_component(object& obj, const char* klass) {
  obj.set_component(bison::key_t{klass}, dynamic::instantiate("genie"_key, bison::key_t{klass}));
}

/// A ScriptComponent running one class of the demo script.
std::shared_ptr<object> with_class(std::shared_ptr<object> obj, const std::string& klass) {
  auto sc = dynamic::instantiate<script_component>("genie"_key, "ScriptComponent"_key);
  sc->add_slot(kScript, klass);
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
  return obj;
}

std::string animation_of(object* obj) {
  auto* anim = obj ? obj->find_component("AnimatedSpriteComponent"_key) : nullptr;
  return anim ? anim->get_as<std::string>("animation"_key, std::string{}) : std::string{};
}

bool door_open(object* door) {
  return door && animation_of(door) == "open" && !door->find_component("RigidbodyComponent"_key);
}

} // namespace

TEST(NetDemo, KeyOpensTheDoorEverywhereAndForLateJoiners) {
  const std::string source = demo_source();
  ASSERT_FALSE(source.empty()) << GENIE_DEMO_MULTIPLAYER_SCRIPT;
  net_test_world w;
  auto& host = w.add("host");
  auto& guest = w.add("guest");
  auto& late = w.add("late");
  write_scripts(w, {{kScript, source}});
  auto door = with_class(make_net_object("Door", 100, 10), "Door");
  add_component(*door, "AnimatedSpriteComponent");
  add_component(*door, "RigidbodyComponent");
  auto key = with_class(make_net_object("Key", -60, -90), "Key");
  make_arena(w, {door, key});

  std::vector<std::unique_ptr<app_scripts>> scripts;
  for (auto* app : {&host, &guest, &late})
    scripts.push_back(std::make_unique<app_scripts>(*app));
  host.net->host(kTestPort, net_mode::client_server, "host");
  guest.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return guest.net->state() == net_state::connected;
  }));
  for (int i = 0; i < 3; ++i)
    frame(w, scripts);
  EXPECT_FALSE(door_open(guest.find("Door")));

  // The host picks the key up (what Key.on_enter does for a player).
  scripts[0]->scripts->runtime()->queue_message(host.find("Key")->id().id, "take", dynamic_ptr{nullptr});
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return door_open(guest.find("Door")) && !guest.find("Key");
  }));
  EXPECT_TRUE(door_open(host.find("Door")));
  EXPECT_FALSE(host.find("Key"));

  late.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return late.net->state() == net_state::connected && door_open(late.find("Door"));
  })) << "late: anim " << animation_of(late.find("Door")) << " body "
      << (late.find("Door") && late.find("Door")->find_component("RigidbodyComponent"_key));
  EXPECT_FALSE(late.find("Key")) << "the taken key stays gone for a late joiner";
  const auto* is_open = netvar(late.find("Door"), "is_open");
  ASSERT_NE(is_open, nullptr);
  EXPECT_TRUE(is_open->get_as<bool>());
}
