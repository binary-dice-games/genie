// MIT License © 2026 Binary Dice Games
/// @file test_prediction.cpp
/// @brief Client-side prediction with a small simulation: a dot moving between
///        two walls (spec/46_network_prediction/PLAN.md steps 1-4).
#include "src/net/tests/net_test_harness.hpp"

#include "src/net/lag_history.hpp"
#include "src/net/prediction.hpp"
#include "src/net/sim_clock.hpp"
#include "src/scene/trigger_component.hpp"

#include <cmath>
#include <cstring>
#include <limits>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

constexpr float kSpeed = 100.0f; ///< units per second
constexpr float kDash = 10.0f;
constexpr float kWall = 500.0f;
constexpr int64_t kFrameMs = 20; ///< one step per frame at sim_rate 50

/// Objects carrying a TriggerComponent move by {x, y, dash pressed}.
struct dot_simulation : predicted_simulation {
  // The app's "input device".
  int8_t x = 0;
  bool dash = false;
  // Observations.
  int effects = 0; ///< side effects: once per dash, never on a replay
  int steps = 0;
  int replays = 0;

  bool latched = false;
  // Spawning: with `shooter` set, a dash also creates an "arrow".
  network_manager* shooter = nullptr;
  bool refuses = false;         ///< host rules that forbid the shot
  bool spawns_on_replay = false;
  int64_t last_view_time = 0;
  int arrows = 0;

  void spawn(object& obj) {
    auto* lyr = std::dynamic_pointer_cast<object_parent>(obj.getUserdata())->owning_layer;
    auto arrow = make_net_object("arrow", position_of(&obj)[0], 50.0f);
    lyr->add_object(bison::key_t{"arrow" + std::to_string(++arrows)},
        dynamic_ptr{std::static_pointer_cast<dynamic>(arrow)});
    shooter->predict_spawn(*arrow);
  }

  bison::key_t component_class() const override { return "TriggerComponent"_key; }
  void latch_input(object&) override {
    latched = latched || dash;
    dash = false;
  }
  void sample_input(object&, std::vector<std::byte>& command) override {
    command = {static_cast<std::byte>(x), std::byte{0}, static_cast<std::byte>(latched ? 1 : 0)};
    latched = false;
  }
  void clear_presses(std::vector<std::byte>& command) const override {
    if (command.size() == 3)
      command[2] = std::byte{0};
  }
  void step(object& obj, std::span<const std::byte> command, const sim_step& s) override {
    s.replaying ? ++replays : ++steps;
    last_view_time = s.view_time;
    if (command.size() != 3)
      return;
    auto* pose = pose_of(&obj);
    auto at = position_of(&obj);
    const int axis = std::clamp(static_cast<int>(static_cast<int8_t>(command[0])), -1, 1);
    float nx = at[0] + static_cast<float>(axis) * kSpeed * s.dt;
    if (command[2] != std::byte{0}) {
      nx += kDash;
      if (!s.replaying)
        ++effects;
      if (shooter && !refuses && (!s.replaying || spawns_on_replay))
        spawn(obj);
    }
    pose->set_position(std::clamp(nx, -kWall, kWall), at[1]);
  }
  void save(const object& obj, std::vector<std::byte>& state) const override {
    const auto at = position_of(const_cast<object*>(&obj));
    state.resize(2 * sizeof(float));
    std::memcpy(state.data(), at.data(), state.size());
  }
  void load(object& obj, std::span<const std::byte> state) override {
    float v[2] = {0.0f, 0.0f};
    if (state.size() == sizeof(v))
      std::memcpy(v, state.data(), sizeof(v));
    pose_of(&obj)->set_position(v[0], v[1]);
  }
  float error(std::span<const std::byte> a, std::span<const std::byte> b) const override {
    float va[2], vb[2];
    if (a.size() != sizeof(va) || b.size() != sizeof(vb))
      return std::numeric_limits<float>::infinity();
    std::memcpy(va, a.data(), sizeof(va));
    std::memcpy(vb, b.data(), sizeof(vb));
    return std::hypot(va[0] - vb[0], va[1] - vb[1]);
  }
  bool owns_field(bison::key_t component, bison::key_t field) const override {
    return component == "PoseComponent"_key && field == "position"_key;
  }
};

std::shared_ptr<object> make_dot(const std::string& name, float x = 0.0f) {
  auto obj = make_net_object(name, x, 0.0f);
  (*obj->find_component("NetworkComponent"_key))["authority"_key] = "Predicted"_key;
  auto marker = dynamic::instantiate<trigger_component>("genie"_key, "TriggerComponent"_key);
  obj->set_component("TriggerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(marker)});
  return obj;
}

struct dot_world {
  explicit dot_world(int apps = 2, const std::vector<std::shared_ptr<object>>& objects = {})
      : w(settings()) {
    static const char* names[] = {"host", "owner", "third"};
    for (int i = 0; i < apps; ++i) {
      auto& a = w.add(names[i]);
      sims.push_back(std::make_shared<dot_simulation>());
      a.net->register_simulation(sims.back());
    }
    make_arena(w, objects.empty() ? std::vector<std::shared_ptr<object>>{make_dot("dot")} : objects);
  }

  static net_settings settings() {
    net_settings s;
    s.sim_rate = 50.0f;
    return s;
  }

  net_test_app& app(size_t i) { return *w.apps[i]; }
  object* dot(size_t i) { return app(i).find("dot"); }
  float x(size_t i) { return position_of(dot(i))[0]; }

  /// @brief Host, join, and give the dot to peer 2.
  bool start() {
    if (!start_session(w))
      return false;
    app(0).net->set_owner(*dot(0), 2);
    return w.step_until([&] { return app(1).net->predicts(*dot(1)); });
  }

  /// @brief Frames of one simulation step each.
  void run(int frames) {
    for (int i = 0; i < frames; ++i) {
      w.hub->advance(kFrameMs);
      for (auto& a : w.apps)
        a->net->debug_step(kFrameMs / 1000.0);
    }
  }

  net_test_world w;
  std::vector<std::shared_ptr<dot_simulation>> sims;
};

void impair(dot_world& d, double latency, double jitter = 0.0, double loss = 0.0, double reorder = 0.0) {
  loopback_impairment imp;
  imp.latency_ms = latency;
  imp.jitter_ms = jitter;
  imp.loss = loss;
  imp.reorder = reorder;
  imp.seed = 7;
  d.w.hub->set_impairment(imp);
}

} // namespace

// ── Clock and buffers ──────────────────────────────────────────────────────

TEST(SimClock, StepsAtTheFixedRate) {
  sim_clock c{60.0f};
  EXPECT_EQ(c.advance(1.0 / 180.0), 0);
  EXPECT_NEAR(c.alpha(), 1.0f / 3.0f, 1e-3f);
  EXPECT_EQ(c.advance(1.0 / 180.0), 0);
  EXPECT_EQ(c.advance(1.0 / 180.0), 1);
  int total = 0;
  for (int i = 0; i < 144; ++i)
    total += c.advance(1.0 / 144.0);
  EXPECT_NEAR(total, 60, 1);
}

TEST(SimClock, AStallIsNotCaughtUp) {
  sim_clock c{60.0f};
  EXPECT_EQ(c.advance(2.0), sim_clock::kMaxSteps);
  EXPECT_EQ(c.advance(0.0), 0);
  EXPECT_EQ(c.advance(-1.0), 0);
}

namespace {

input_buffer::command command_of(uint32_t tick) {
  return input_buffer::command{tick, 0, {static_cast<std::byte>(tick)}};
}

} // namespace

TEST(InputBuffer, WaitsForTheTargetThenReturnsInOrder) {
  input_buffer b;
  EXPECT_EQ(b.take(2, 5).type, input_buffer::kind::waiting);
  b.push(command_of(2));
  EXPECT_EQ(b.take(2, 5).type, input_buffer::kind::waiting);
  b.push(command_of(1));
  b.push(command_of(1)); // redundant copy
  EXPECT_EQ(b.queued(), 2u);
  EXPECT_EQ(b.take(2, 5).value.tick, 1u);
  EXPECT_EQ(b.take(2, 5).value.tick, 2u);
}

TEST(InputBuffer, StarvationRepeatsThenGoesNeutralAndOwesDebt) {
  input_buffer b;
  b.push(command_of(1));
  EXPECT_EQ(b.take(1, 2).type, input_buffer::kind::real);
  auto r = b.take(1, 2);
  EXPECT_EQ(r.type, input_buffer::kind::repeat);
  EXPECT_EQ(r.value.tick, 1u);
  EXPECT_EQ(b.take(1, 2).type, input_buffer::kind::repeat);
  EXPECT_EQ(b.take(1, 2).type, input_buffer::kind::neutral);
  EXPECT_EQ(b.debt(), 3u);
  // The late commands arrive: the stale ones are not run.
  for (uint32_t t = 2; t <= 6; ++t)
    b.push(command_of(t));
  EXPECT_EQ(b.take(1, 2).value.tick, 5u);
  EXPECT_EQ(b.dropped(), 3u);
  EXPECT_EQ(b.debt(), 0u);
}

TEST(InputBuffer, AFloodIsTrimmed) {
  input_buffer b;
  for (uint32_t t = 1; t <= 100; ++t)
    b.push(command_of(t));
  EXPECT_LE(b.queued(), input_buffer::kMaxQueued);
  b.take(2, 5);
  EXPECT_LE(b.queued(), 2 + input_buffer::kSlack);
}

// ── Protocol ───────────────────────────────────────────────────────────────

TEST(PredictionProtocol, RoundTrips) {
  msg_input in;
  in.id = net_id{0, 5};
  in.commands = {{7, 1234, {std::byte{1}, std::byte{2}}}, {8, 1250, {}}};
  const auto bytes = encode(in);
  msg_input out;
  ASSERT_TRUE(decode(bytes, out));
  EXPECT_EQ(out.id, in.id);
  ASSERT_EQ(out.commands.size(), 2u);
  EXPECT_EQ(out.commands[0].tick, 7u);
  EXPECT_EQ(out.commands[0].view_time, 1234u);
  EXPECT_EQ(out.commands[0].data, in.commands[0].data);
  for (size_t n = 0; n < bytes.size(); ++n)
    EXPECT_FALSE(decode(std::span(bytes).first(n), out)) << "truncated to " << n;

  msg_state st;
  st.predicted.push_back(net_predicted_state{net_id{1, 2}, 3, 99, {std::byte{4}}});
  const auto state_bytes = encode(st);
  msg_state st_out;
  ASSERT_TRUE(decode(state_bytes, st_out));
  ASSERT_EQ(st_out.predicted.size(), 1u);
  EXPECT_EQ(st_out.predicted[0].epoch, 3);
  EXPECT_EQ(st_out.predicted[0].tick, 99u);
  EXPECT_EQ(st_out.predicted[0].state.size(), 1u);
}

TEST(PredictionProtocol, RefusesOversizedInput) {
  msg_input in;
  in.id = net_id{0, 1};
  in.commands.assign(kMaxInputCommands + 1, msg_input_command{1, 0, {}});
  msg_input out;
  EXPECT_FALSE(decode(encode(in), out));
  in.commands.assign(1, msg_input_command{1, 0, std::vector<std::byte>(kMaxCommandBytes + 1)});
  EXPECT_FALSE(decode(encode(in), out));
}

// ── Roles and the fixed tick ───────────────────────────────────────────────

TEST(Prediction, RolesOnHostOwnerAndThirdPeer) {
  dot_world d(3);
  ASSERT_TRUE(d.start());
  d.run(5);
  struct row {
    bool authority, owner, remote, predicts;
  };
  const row expected[] = {{true, false, false, false}, {false, true, false, true}, {false, false, true, false}};
  for (size_t i = 0; i < 3; ++i) {
    const object& o = *d.dot(i);
    auto& nm = *d.app(i).net;
    EXPECT_EQ(nm.is_authority(o), expected[i].authority) << i;
    EXPECT_EQ(nm.is_owner(o), expected[i].owner) << i;
    EXPECT_EQ(nm.is_remote(o), expected[i].remote) << i;
    EXPECT_EQ(nm.predicts(o), expected[i].predicts) << i;
    EXPECT_EQ(nm.owner_peer(o), 2) << i;
  }
}

TEST(Prediction, StepsOfflineAndKeepsPresses) {
  dot_world d(1);
  auto& nm = *d.app(0).net;
  d.sims[0]->x = 1;
  nm.simulate(0.005); // no step due
  d.sims[0]->dash = true;
  nm.simulate(0.005);
  EXPECT_EQ(d.sims[0]->steps, 0);
  nm.simulate(0.01);
  EXPECT_EQ(d.sims[0]->steps, 1);
  EXPECT_FLOAT_EQ(d.x(0), 2.0f + kDash);
}

TEST(Prediction, WithoutASimulationItActsAsServer) {
  net_test_world w;
  auto& host = w.add("host");
  auto& client = w.add("owner");
  make_arena(w, {make_dot("dot")});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("dot"), 2);
  ASSERT_TRUE(w.step_until([&] {
    auto* nc = dynamic_cast<network_component*>(client.find("dot")->find_component("NetworkComponent"_key));
    return nc->owner() == 2;
  }));
  EXPECT_FALSE(client.net->is_owner(*client.find("dot")));
  EXPECT_TRUE(client.net->is_remote(*client.find("dot")));
  EXPECT_TRUE(host.net->is_owner(*host.find("dot")));
  EXPECT_EQ(client.net->owner_peer(*client.find("dot")), kHostPeer);
}

TEST(Prediction, ADifferentSimRateIsRefused) {
  dot_world d;
  d.app(1).net->settings().sim_rate = 60.0f;
  auto ended = d.app(1).record("session_ended");
  d.app(0).net->host(kTestPort, net_mode::client_server, "host");
  d.app(1).net->connect("host", kTestPort);
  ASSERT_TRUE(d.w.step_until([&] { return d.app(1).net->state() == net_state::offline; }));
  d.app(1).dispatch();
  ASSERT_FALSE(ended->empty());
  EXPECT_NE((*ended)[0]->get_as<std::string>("reason"_key, std::string{}).find("sim_rate"), std::string::npos);
}

// ── Prediction and reconciliation ──────────────────────────────────────────

TEST(Prediction, TheOwnerMovesOnTheNextStep) {
  dot_world d;
  ASSERT_TRUE(d.start());
  impair(d, 200.0);
  d.run(20);
  const float before = d.x(1);
  d.sims[1]->x = 1;
  d.run(1);
  EXPECT_FLOAT_EQ(d.x(1), before + 2.0f);
  EXPECT_FLOAT_EQ(d.x(0), before); // the host has not heard yet
}

TEST(Prediction, NoCorrectionsOnAnIdealLink) {
  dot_world d(3);
  ASSERT_TRUE(d.start());
  d.sims[1]->x = 1;
  d.run(50);
  d.sims[1]->x = -1;
  d.sims[1]->dash = true;
  d.run(30);
  d.sims[1]->x = 0;
  d.run(60);
  EXPECT_EQ(d.app(1).net->corrections(), 0u);
  EXPECT_NEAR(d.x(0), 50.0f * 2 - 30 * 2 + kDash, 0.01f);
  EXPECT_NEAR(d.x(1), d.x(0), 0.01f);
  EXPECT_NEAR(d.x(2), d.x(0), 0.01f); // the third peer interpolates there
}

TEST(Prediction, ConvergesUnderLatencyJitterAndLoss) {
  dot_world d;
  ASSERT_TRUE(d.start());
  impair(d, 150.0, 30.0, 0.1, 0.1);
  d.run(30);
  d.sims[1]->x = 1;
  d.run(100);
  d.sims[1]->x = 0;
  d.run(100);
  EXPECT_NEAR(d.x(1), d.x(0), d.app(1).net->settings().prediction_tolerance);
  EXPECT_GT(d.x(0), 150.0f); // most of the 200 units got through
  EXPECT_LE(d.x(0), 200.0f + 0.01f);
}

TEST(Prediction, AHostTeleportCorrectsTheOwnerWithoutRepeatingEffects) {
  dot_world d;
  ASSERT_TRUE(d.start());
  impair(d, 60.0);
  d.sims[1]->x = 1;
  d.sims[1]->dash = true;
  d.run(30);
  pose_of(d.dot(0))->set_position(-100.0f, 0.0f);
  d.run(30);
  d.sims[1]->x = 0;
  d.run(40);
  EXPECT_GE(d.app(1).net->corrections(), 1u);
  EXPECT_GT(d.sims[1]->replays, 0);
  EXPECT_EQ(d.sims[1]->effects, 1);
  EXPECT_EQ(d.sims[0]->effects, 1);
  EXPECT_NEAR(d.x(1), d.x(0), 2.0f);
  EXPECT_LT(d.x(1), 0.0f);
}

TEST(Prediction, ASpedUpClientGainsNothing) {
  dot_world d;
  ASSERT_TRUE(d.start());
  d.sims[1]->x = 1;
  const float start = d.x(0);
  for (int i = 0; i < 100; ++i) {
    d.w.hub->advance(kFrameMs);
    d.app(0).net->debug_step(kFrameMs / 1000.0);
    d.app(1).net->debug_step(3 * kFrameMs / 1000.0);
  }
  EXPECT_LE(d.x(0) - start, 100 * 2.0f + 0.01f);
  EXPECT_LE(d.app(0).net->input_of(*d.dot(0))->queued(), input_buffer::kMaxQueued);
}

TEST(Prediction, InputAfterAnOwnershipChangeIsDropped) {
  dot_world d(3);
  ASSERT_TRUE(d.start());
  impair(d, 100.0);
  d.sims[1]->x = 1;
  d.run(30);
  const uint64_t dropped = d.app(0).net->dropped_messages();
  d.app(0).net->set_owner(*d.dot(0), 3);
  const float at = d.x(0);
  d.run(40);
  EXPECT_GT(d.app(0).net->dropped_messages(), dropped);
  EXPECT_FLOAT_EQ(d.x(0), at);
  EXPECT_FALSE(d.app(1).net->predicts(*d.dot(1)));
  EXPECT_NEAR(d.x(1), at, 0.01f); // the old owner takes the host's values again
  EXPECT_TRUE(d.app(2).net->predicts(*d.dot(2)));
  d.sims[2]->x = -1;
  d.run(40);
  EXPECT_LT(d.x(0), at - 20.0f);
}

TEST(Prediction, AMissingCommandDoesNotRepeatItsPress) {
  dot_world d;
  ASSERT_TRUE(d.start());
  d.run(10);
  d.sims[1]->dash = true;
  d.run(3);
  // The client goes silent: the host repeats held input, never the press.
  for (int i = 0; i < 20; ++i) {
    d.w.hub->advance(kFrameMs);
    d.app(0).net->debug_step(kFrameMs / 1000.0);
  }
  EXPECT_EQ(d.sims[0]->effects, 1);
  EXPECT_FLOAT_EQ(d.x(0), kDash);
}

// ── Drawing ────────────────────────────────────────────────────────────────

namespace {

float drawn_x(object* obj) {
  return obj->draw_transform().apply({0.0f, 0.0f}).x;
}

/// Host-side jump of @p distance with the owner standing still; the largest
/// per-frame move of the owner's drawn dot.
float largest_drawn_jump(float distance) {
  dot_world d;
  EXPECT_TRUE(d.start());
  d.run(10);
  pose_of(d.dot(0))->set_position(distance, 0.0f);
  float previous = drawn_x(d.dot(1));
  float largest = 0.0f;
  for (int i = 0; i < 20; ++i) {
    d.run(1);
    const float now = drawn_x(d.dot(1));
    largest = std::max(largest, std::abs(now - previous));
    previous = now;
  }
  EXPECT_NEAR(previous, distance, 0.01f);
  return largest;
}

} // namespace

TEST(Prediction, ASmallCorrectionGlides) {
  EXPECT_LT(largest_drawn_jump(20.0f), 8.0f);
}

TEST(Prediction, ALargeCorrectionSnaps) {
  EXPECT_NEAR(largest_drawn_jump(400.0f), 400.0f, 0.01f);
}

TEST(Prediction, DrawsBetweenTheLastTwoSteps) {
  dot_world d(1);
  auto& nm = *d.app(0).net;
  d.sims[0]->x = 1;
  nm.simulate(0.02);
  nm.simulate(0.03); // one step and a half step left over
  EXPECT_FLOAT_EQ(d.x(0), 4.0f); // the simulation
  EXPECT_FLOAT_EQ(d.dot(0)->world_transform().apply({0.0f, 0.0f}).x, 4.0f);
  EXPECT_NEAR(drawn_x(d.dot(0)), 3.0f, 1e-3f);
  nm.reset_sim_clock(); // paused or stopped: drawn where it is
  EXPECT_FLOAT_EQ(drawn_x(d.dot(0)), 4.0f);
}

// ── Predicted spawns ───────────────────────────────────────────────────────

namespace {

void arm(dot_world& d) {
  for (size_t i = 0; i < d.sims.size(); ++i)
    d.sims[i]->shooter = d.app(i).net.get();
}

} // namespace

TEST(PredictedSpawn, TheShooterSeesItAtOnceAndOnlyOnce) {
  dot_world d(3);
  ASSERT_TRUE(d.start());
  arm(d);
  impair(d, 100.0);
  d.run(10);
  d.sims[1]->dash = true;
  d.run(1);
  EXPECT_EQ(d.app(1).count("arrow"), 1); // at once
  EXPECT_EQ(d.app(0).count("arrow"), 0);
  EXPECT_EQ(d.app(1).find("arrow")->find_component("NetworkComponent"_key), nullptr);
  int most = 0;
  for (int i = 0; i < 80; ++i) {
    d.run(1);
    most = std::max(most, d.app(1).count("arrow"));
  }
  EXPECT_EQ(most, 1);
  EXPECT_EQ(d.app(0).count("arrow"), 1);
  EXPECT_EQ(d.app(2).count("arrow"), 1);
  ASSERT_EQ(d.app(1).count("arrow"), 1);
  // Now the host's object, still there after the local copy would expire.
  EXPECT_NE(d.app(1).find("arrow")->find_component("NetworkComponent"_key), nullptr);
}

TEST(PredictedSpawn, ACopyTheHostRefusesExpires) {
  dot_world d;
  ASSERT_TRUE(d.start());
  arm(d);
  d.sims[0]->refuses = true;
  d.run(10);
  d.sims[1]->dash = true;
  d.run(5);
  EXPECT_EQ(d.app(1).count("arrow"), 1);
  d.run(60);
  EXPECT_EQ(d.app(1).count("arrow"), 0);
}

TEST(PredictedSpawn, AReplayDoesNotMakeASecondCopy) {
  dot_world d;
  ASSERT_TRUE(d.start());
  arm(d);
  d.sims[1]->spawns_on_replay = true; // breaks the contract on purpose
  impair(d, 100.0);
  d.run(10);
  d.sims[1]->dash = true;
  d.run(2);
  pose_of(d.dot(0))->set_position(-100.0f, 0.0f);
  int most = 0;
  for (int i = 0; i < 80; ++i) {
    d.run(1);
    most = std::max(most, d.app(1).count("arrow"));
  }
  EXPECT_GE(d.app(1).net->corrections(), 1u);
  EXPECT_EQ(most, 1);
}

// ── Lag compensation ───────────────────────────────────────────────────────

TEST(LagHistory, BlendsAndForgetsTheOldPast) {
  lag_history h;
  EXPECT_FALSE(h.at(1, 0));
  for (int64_t t = 0; t <= 1000; t += 100)
    h.record(1, t, vec2{static_cast<float>(t), 0.0f});
  EXPECT_FLOAT_EQ(h.at(1, 750)->x, 750.0f);
  EXPECT_FLOAT_EQ(h.at(1, 2000)->x, 1000.0f);
  EXPECT_FLOAT_EQ(h.at(1, 0)->x, 500.0f); // nothing older is kept
  h.forget(1);
  EXPECT_FALSE(h.at(1, 750));
}

TEST(LagCompensation, AMovingTargetIsHitWhereItWasSeen) {
  dot_world d(2, {make_dot("dot"), make_net_object("target", 0.0f, 100.0f)});
  ASSERT_TRUE(d.start());
  auto& host = *d.app(0).net;
  object* target = d.app(0).find("target");
  host.track_hit_target(*target);
  const auto walk = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      pose_of(target)->set_position(position_of(target)[0] + 1.0f, 100.0f);
      d.run(1);
    }
  };
  walk(30);
  const float here = position_of(target)[0];
  const int64_t now = host.host_time();
  EXPECT_NEAR(host.position_at(*target, now - 100).x, here - 5.0f, 0.01f);
  EXPECT_NEAR(host.position_at(*target, now - 10000).x, here - 10.0f, 0.01f); // 200 ms at most
  EXPECT_FLOAT_EQ(host.position_at(*target, now).x, here);
  host.settings().lag_compensation_ms = 0.0f;
  EXPECT_FLOAT_EQ(host.position_at(*target, now - 100).x, here);
}

TEST(LagCompensation, OnlyARemoteShooterSeesThePast) {
  dot_world d;
  ASSERT_TRUE(d.start());
  d.run(20);
  EXPECT_LT(d.sims[0]->last_view_time, d.app(0).net->host_time()); // the client's command
  d.app(0).net->set_owner(*d.dot(0), kHostPeer);
  d.run(5);
  EXPECT_EQ(d.sims[0]->last_view_time, d.app(0).net->host_time());
}

// ── Statistics ─────────────────────────────────────────────────────────────

TEST(PredictionStats, CountAForcedCorrection) {
  dot_world d;
  ASSERT_TRUE(d.start());
  d.run(10);
  const auto peer = [&](size_t app, uint8_t id) {
    for (const auto& s : d.app(app).net->stats())
      if (s.peer == id)
        return s;
    return net_peer_stats{};
  };
  EXPECT_EQ(peer(1, kHostPeer).corrections_per_s, 0.0f);
  pose_of(d.dot(0))->set_position(30.0f, 0.0f);
  d.run(5);
  EXPECT_EQ(peer(1, kHostPeer).corrections_per_s, 1.0f);
  EXPECT_NEAR(peer(1, kHostPeer).mean_error, 30.0f, 0.01f);
  EXPECT_GT(peer(0, 2).input_buffer, 0);
  d.run(60); // past the window
  EXPECT_EQ(peer(1, kHostPeer).corrections_per_s, 0.0f);
}

// ── Simulated latency ──────────────────────────────────────────────────────

TEST(Prediction, TheDebugLatencySettingDelaysTheLink) {
  dot_world d;
  d.app(1).net->settings().debug_latency_ms = 100.0f;
  ASSERT_TRUE(d.start());
  d.run(20);
  d.sims[1]->x = 1;
  d.run(3);
  EXPECT_FLOAT_EQ(d.x(0), 0.0f); // still on its way
  d.run(30);
  EXPECT_GT(d.x(0), 10.0f);
}
