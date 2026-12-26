// MIT License © 2026 Binary Dice Games
/// @file test_replication.cpp
/// @brief Two apps over loopback: state of scene-file networked objects
///        converges (spec/39_networking/PLAN.md step 4).
#include "src/net/tests/net_test_harness.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"

#include "context/context.hpp"

#include <fstream>
#include <random>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

bool near(const std::vector<float>& v, float x, float y) {
  return v.size() >= 2 && std::abs(v[0] - x) < 1e-4f && std::abs(v[1] - y) < 1e-4f;
}

} // namespace

// ── Write paths ────────────────────────────────────────────────────────────

TEST(NetReplication, FieldWriteReferenceWriteAndSetterAllArrive) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  object* hb = host.find("Box");
  object* jb = joiner.find("Box");
  ASSERT_NE(hb, nullptr);
  ASSERT_NE(jb, nullptr);
  EXPECT_EQ(joiner.net->id_of(*jb), host.net->id_of(*hb));
  EXPECT_EQ(host.net->id_of(*hb).origin, 0u);

  // A plain field write on the object.
  (*hb)["visible"_key] = false;
  ASSERT_TRUE(w.step_until([&] { return !jb->get_as<bool>("visible"_key, true); }));

  // A write through as<T>()& (no setter, no hook).
  pose_of(hb)->findField("position"_key)->as<std::vector<float>>()[0] = 42.0f;
  ASSERT_TRUE(w.step_until([&] { return near(position_of(jb), 42, 2); }));

  // The pose setter.
  pose_of(hb)->set_position(-3.0f, 9.0f);
  ASSERT_TRUE(w.step_until([&] { return near(position_of(jb), -3, 9); }));
  // The height (z) replicates with the position (spec/56_scene_grid).
  pose_of(hb)->set_z(12.0f);
  ASSERT_TRUE(w.step_until([&] { return std::abs(pose_of(jb)->z() - 12.0f) < 1e-4f; }));
  EXPECT_TRUE(near(position_of(jb), -3, 9));
  pose_of(hb)->set_rotation(1.25f);
  ASSERT_TRUE(w.step_until([&] { return std::abs(pose_of(jb)->get_as<float>("rotation"_key, 0) - 1.25f) < 1e-5f; }));
  // The facing (spec/64_directional_sprites): what each side sees of it is
  // its own view's business.
  pose_of(hb)->set_facing(facing::north_west);
  ASSERT_TRUE(w.step_until([&] { return pose_of(jb)->facing() == facing::north_west; }));
}

TEST(NetReplication, ScriptBridgeWritesArrive) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  {
    std::ofstream out(host.res / "mover.py");
    out << "from genie import Behaviour, vec2\n"
           "class Mover(Behaviour):\n"
           "    def on_tick(self, dt):\n"
           "        self.object.pose.position = vec2(7, 8)\n";
  }
  auto box = make_net_object("Box", 0, 0);
  auto sc = dynamic::instantiate<script_component>("genie"_key, "ScriptComponent"_key);
  sc->add_slot("mover.py");
  box->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
  make_arena(w, {box});

  auto sync = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(rmi::shared::generate_id()));
  script_services svc;
  svc.scenes = host.scenes;
  svc.events = host.events;
  svc.assets = asset_manager::instantiate(host.res, sync);
  svc.coroutines = coroutine_manager::instantiate();
  svc.resource_dir = host.res;
  script_limits limits;
  limits.callback_ms = 2000;
  limits.frame_ms = 10000;
  auto scripts = script_manager::instantiate(svc, limits);

  ASSERT_TRUE(start_session(w));
  object* jb = joiner.find("Box");
  ASSERT_NE(jb, nullptr);
  scripts->tick(1.0f / 60.0f);
  scripts->late_tick(1.0f / 60.0f);
  EXPECT_TRUE(near(position_of(host.find("Box")), 7, 8));
  EXPECT_TRUE(w.step_until([&] { return near(position_of(jb), 7, 8); }));
  scripts->clear();
}

// ── Lossy links ────────────────────────────────────────────────────────────

class NetReplicationLoss : public ::testing::TestWithParam<uint32_t> {};

TEST_P(NetReplicationLoss, ConvergesUnderLossDuplicationAndReordering) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  std::vector<std::shared_ptr<object>> objs;
  for (int i = 0; i < 20; ++i)
    objs.push_back(make_net_object("O" + std::to_string(i), static_cast<float>(i), 0));
  make_arena(w, objs);
  ASSERT_TRUE(start_session(w));

  loopback_impairment imp;
  imp.latency_ms = 30;
  imp.jitter_ms = 25;
  imp.loss = 0.2f;
  imp.duplicate = 0.2f;
  imp.reorder = 0.2f;
  imp.seed = GetParam();
  w.hub->set_impairment(imp);

  std::mt19937 rng(GetParam());
  std::uniform_real_distribution<float> coord(-500.0f, 500.0f);
  for (int t = 0; t < 60; ++t) {
    for (int k = 0; k < 5; ++k) {
      object* o = host.find("O" + std::to_string(rng() % 20));
      pose_of(o)->set_position(coord(rng), coord(rng));
    }
    w.step();
  }
  auto converged = [&] {
    for (int i = 0; i < 20; ++i) {
      const std::string n = "O" + std::to_string(i);
      if (position_of(host.find(n)) != position_of(joiner.find(n)))
        return false;
    }
    return true;
  };
  EXPECT_TRUE(w.step_until(converged, 300));
  EXPECT_EQ(host.net->dropped_messages(), 0u);
}

INSTANTIATE_TEST_SUITE_P(Seeds, NetReplicationLoss, ::testing::Values(1u, 7u, 42u));

// ── Acknowledgement ────────────────────────────────────────────────────────

TEST(NetReplication, AcknowledgedFieldsAreNotSentAgain) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  pose_of(host.find("Box"))->set_position(5, 5);
  ASSERT_TRUE(w.step_until([&] { return near(position_of(joiner.find("Box")), 5, 5); }));
  for (int i = 0; i < 10; ++i)
    w.step(); // let the ack come back
  const uint64_t sent = host.net->counters().fields_sent;
  for (int i = 0; i < 30; ++i)
    w.step();
  EXPECT_EQ(host.net->counters().fields_sent, sent);
  pose_of(host.find("Box"))->set_position(6, 6);
  w.step_until([&] { return near(position_of(joiner.find("Box")), 6, 6); });
  EXPECT_GT(host.net->counters().fields_sent, sent);
}

TEST(NetReplication, LocalWriteOnReceiverIsOverwrittenAndWarnedOnce) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  object* jb = joiner.find("Box");

  pose_of(jb)->set_position(9, 9); // not the authority: discarded
  pose_of(host.find("Box"))->set_position(3, 4);
  ASSERT_TRUE(w.step_until([&] { return near(position_of(jb), 3, 4); }));
  EXPECT_EQ(joiner.net->counters().local_write_warnings, 1u);
  EXPECT_FALSE(host.net->is_remote(*host.find("Box")));
  EXPECT_TRUE(joiner.net->is_remote(*jb));
  EXPECT_FALSE(joiner.net->is_authority(*jb));

  pose_of(jb)->set_position(8, 8);
  pose_of(host.find("Box"))->set_position(1, 1);
  ASSERT_TRUE(w.step_until([&] { return near(position_of(jb), 1, 1); }));
  EXPECT_EQ(joiner.net->counters().local_write_warnings, 1u);
}

// ── Budget ─────────────────────────────────────────────────────────────────

TEST(NetReplication, PacketBudgetIsRespectedAndEveryObjectProgresses) {
  net_settings s;
  s.max_packets_per_tick = 1;
  net_test_world w{s};
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  std::vector<std::shared_ptr<object>> objs;
  for (int i = 0; i < 300; ++i)
    objs.push_back(make_net_object("O" + std::to_string(i), 0, 0));
  make_arena(w, objs);
  ASSERT_TRUE(start_session(w));

  peer_replication* rp = host.net->repl().find_peer(2);
  ASSERT_NE(rp, nullptr);
  for (int t = 0; t < 10; ++t) {
    for (int i = 0; i < 300; ++i)
      pose_of(host.find("O" + std::to_string(i)))->set_position(static_cast<float>(t), static_cast<float>(i));
    const uint64_t before = rp->bytes_out;
    w.step();
    // One state packet (at most one datagram) plus a ping.
    EXPECT_LE(rp->bytes_out - before, 1200u + 64u);
  }
  auto converged = [&] {
    for (int i = 0; i < 300; ++i)
      if (!near(position_of(joiner.find("O" + std::to_string(i))), 9, static_cast<float>(i)))
        return false;
    return true;
  };
  EXPECT_TRUE(w.step_until(converged, 600));
}
