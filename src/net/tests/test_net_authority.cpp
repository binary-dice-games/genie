// MIT License © 2026 Binary Dice Games
/// @file test_net_authority.cpp
/// @brief Remote bodies are kinematic replicas; the host validates what it
///        receives (spec/39_networking/PLAN.md step 7).
#include "src/net/tests/net_test_harness.hpp"

#include "src/physics/physics_manager.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/trigger_component.hpp"

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

constexpr float kDt = 1.0f / 60.0f;

physics_manager_ptr make_physics(net_test_app& app) {
  auto physics = physics_manager::instantiate(app.events);
  std::weak_ptr<network_manager> weak = app.net;
  physics->set_remote_query([weak](const object& obj) {
    auto nm = weak.lock();
    return nm && nm->is_remote(obj);
  });
  return physics;
}

std::shared_ptr<object> make_body(const std::string& name, float x, float y) {
  auto obj = make_net_object(name, x, y);
  auto rb = dynamic::instantiate<rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = "Dynamic"_key;
  obj->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  return obj;
}

/// A raw peer that completed the handshake: its link to the host.
net_link_id forged_peer(net_test_world& w, loopback_driver& raw, net_test_app& host) {
  const net_link_id link = raw.connect(net_endpoint{"host", kTestPort});
  std::vector<net_driver_event> evs;
  w.step_until([&] {
    raw.poll(evs);
    for (const auto& e : evs)
      if (e.type == net_driver_event::kind::connected)
        return true;
    return false;
  });
  raw.send(link, net_channel::reliable, encode(msg_hello{"net_test", project_content_hash(host.res), "raw", "", 0, 60000}));
  w.step();
  w.step();
  return link;
}

} // namespace

TEST(NetAuthority, RemoteDynamicBodyIsKinematicAndTracksItsAuthority) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_body("Ball", 0, 0)});
  ASSERT_TRUE(start_session(w));
  auto host_physics = make_physics(host);
  auto joiner_physics = make_physics(joiner);
  object* jb = joiner.find("Ball");
  object* hb = host.find("Ball");

  // Only the joiner simulates: a local dynamic body would fall; the
  // replica stays where the authority put it.
  for (int i = 0; i < 30; ++i) {
    joiner_physics->debug_step(*joiner.sc(), kDt);
    w.step();
  }
  EXPECT_NEAR(position_of(jb)[1], 0.0f, 1e-3f);

  // The authority simulates it normally; the replica follows.
  for (int i = 0; i < 30; ++i) {
    host_physics->debug_step(*host.sc(), kDt);
    joiner_physics->debug_step(*joiner.sc(), kDt);
    w.step();
  }
  const float fallen = position_of(hb)[1];
  EXPECT_GT(fallen, 0.5f) << "gravity is +y";
  ASSERT_TRUE(w.step_until([&] {
    joiner_physics->debug_step(*joiner.sc(), kDt);
    return std::abs(position_of(jb)[1] - position_of(hb)[1]) < 1e-3f;
  }));
  // The replicated velocity reaches the replica's component.
  auto* rb = dynamic_cast<rigidbody_component*>(jb->find_component("RigidbodyComponent"_key));
  EXPECT_GT(rb->get_as<std::vector<float>>("velocity"_key, {0, 0})[1], 1.0f);
}

TEST(NetAuthority, TriggersFireOnEveryApp) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  auto zone = make_net_object("Zone", 0, 3);
  auto tr = dynamic::instantiate<trigger_component>("genie"_key, "TriggerComponent"_key);
  (*tr)["width"_key] = 4.0f;
  (*tr)["height"_key] = 1.0f;
  zone->set_component("TriggerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tr)});
  make_arena(w, {make_body("Ball", 0, 0), zone});
  ASSERT_TRUE(start_session(w));
  auto host_physics = make_physics(host);
  auto joiner_physics = make_physics(joiner);
  auto host_enter = host.record("trigger_enter");
  auto joiner_enter = joiner.record("trigger_enter");
  for (int i = 0; i < 150 && (host_enter->empty() || joiner_enter->empty()); ++i) {
    host_physics->debug_step(*host.sc(), kDt);
    joiner_physics->debug_step(*joiner.sc(), kDt);
    w.step(17);
  }
  EXPECT_FALSE(host_enter->empty());
  EXPECT_FALSE(joiner_enter->empty());
}

TEST(NetAuthority, ForgedStateIsDroppedAndCounted) {
  net_test_world w;
  auto& host = w.add("host");
  make_arena(w, {make_net_object("Box", 1, 2)});
  host.net->host(kTestPort, net_mode::client_server, "host");
  loopback_driver raw{w.hub, "raw"};
  const net_link_id link = forged_peer(w, raw, host);
  ASSERT_EQ(host.net->peer_ids().size(), 1u) << "not ready yet, but welcomed";

  msg_state forged;
  forged.seq = 1;
  net_object_values ov;
  ov.id = host.net->id_of(*host.find("Box"));
  net_field_value fv;
  fv.component = "PoseComponent"_key;
  fv.key = "position"_key;
  fv.change_seq = 1000;
  fv.value = std::vector<float>{99, 99};
  ov.fields.push_back(fv);
  forged.objects.push_back(ov);
  const uint64_t before = host.net->dropped_messages();
  raw.send(link, net_channel::unreliable, encode(forged));
  w.step();
  w.step();
  EXPECT_GT(host.net->dropped_messages(), before);
  EXPECT_FLOAT_EQ(position_of(host.find("Box"))[0], 1.0f);

  // Repeated violations disconnect the peer.
  for (int i = 0; i < 40; ++i)
    raw.send(link, net_channel::unreliable, encode(forged));
  bool closed = false;
  std::vector<net_driver_event> evs;
  w.step_until([&] {
    raw.poll(evs);
    for (const auto& e : evs)
      if (e.type == net_driver_event::kind::disconnected)
        closed = true;
    return closed;
  });
  EXPECT_TRUE(closed);
}
