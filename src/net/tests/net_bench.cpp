// MIT License © 2026 Binary Dice Games
/**
 * @file net_bench.cpp
 * @brief Replication cost benchmark (spec/39_networking/PLAN.md step 13,
 *        DESIGN.md section 16).
 *
 * A host and one joiner over the loopback hub; N networked objects move
 * every net tick. Reported per object count:
 *  - `send()` CPU time per net tick on the host (median and p95, ms);
 *  - bytes per second the host sends the joiner;
 *  - convergence: with 10 % packet loss and 30 ms latency, the simulated
 *    time from the last move until the joiner holds every final position.
 *
 * Runs as a ctest smoke run with a small count and no timing assertions.
 * Full run:
 *   GENIE_NET_BENCH_OBJECTS=100,500,2000 build/src/net/tests/genie_net_bench
 */
#include "src/net/tests/net_test_harness.hpp"

#include "src/net/prediction.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

constexpr int64_t kTickMs = 33; // net.tick_rate 30
constexpr int kMovingTicks = 90;

struct bench_result {
  int objects = 0;
  double send_median_ms = 0;
  double send_p95_ms = 0;
  double bytes_per_s = 0;
  int64_t converge_ms = -1; // -1: did not converge
};

std::vector<int> object_counts() {
  std::vector<int> out;
  const char* env = std::getenv("GENIE_NET_BENCH_OBJECTS");
  std::stringstream ss(env && *env ? env : "20");
  for (std::string item; std::getline(ss, item, ',');)
    if (!item.empty())
      out.push_back(std::max(1, std::atoi(item.c_str())));
  return out;
}

std::string name_of(int i) {
  return "Obj" + std::to_string(i);
}

/// Position of object @p i at tick @p t: a small circle per object.
std::pair<float, float> path(int i, int t) {
  return {static_cast<float>(i % 50) * 20.0f + static_cast<float>(t), static_cast<float>(i / 50) * 20.0f};
}

uint64_t bytes_to(network_manager& net, uint8_t peer) {
  for (const auto& s : net.stats())
    if (s.peer == peer)
      return s.bytes_out;
  return 0;
}

/// One host step, timing its send(): receive first, then debug_step()
/// (whose own receive() finds nothing new) does the send.
double host_step_ms(net_test_world& w, net_test_app& host) {
  w.hub->advance(kTickMs);
  host.net->receive();
  const auto t0 = std::chrono::steady_clock::now();
  host.net->debug_step();
  const auto t1 = std::chrono::steady_clock::now();
  for (auto& a : w.apps)
    if (a.get() != &host)
      a->net->debug_step();
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

bench_result run(int count) {
  bench_result r;
  r.objects = count;
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  std::vector<std::shared_ptr<object>> objects;
  for (int i = 0; i < count; ++i) {
    auto [x, y] = path(i, 0);
    objects.push_back(make_net_object(name_of(i), x, y));
  }
  make_arena(w, objects);
  if (!start_session(w))
    return r;
  w.step_until([&] { return joiner.find(name_of(count - 1)) != nullptr; });

  // ── CPU and bandwidth, no impairment ──
  std::vector<pose_component*> poses;
  for (int i = 0; i < count; ++i)
    poses.push_back(pose_of(host.find(name_of(i))));
  const uint8_t joiner_peer = joiner.net->local_peer();
  const uint64_t bytes_before = bytes_to(*host.net, joiner_peer);
  std::vector<double> send_ms;
  for (int t = 1; t <= kMovingTicks; ++t) {
    for (int i = 0; i < count; ++i) {
      auto [x, y] = path(i, t);
      poses[static_cast<size_t>(i)]->set_position(x, y);
    }
    send_ms.push_back(host_step_ms(w, host));
  }
  const double seconds = static_cast<double>(kMovingTicks * kTickMs) / 1000.0;
  r.bytes_per_s = static_cast<double>(bytes_to(*host.net, joiner_peer) - bytes_before) / seconds;
  std::sort(send_ms.begin(), send_ms.end());
  r.send_median_ms = send_ms[send_ms.size() / 2];
  r.send_p95_ms = send_ms[std::min(send_ms.size() - 1, send_ms.size() * 95 / 100)];

  // ── Convergence under 10 % loss ──
  loopback_impairment imp;
  imp.latency_ms = 30;
  imp.loss = 0.10f;
  imp.seed = 7;
  w.hub->set_impairment(imp);
  const int last = 2 * kMovingTicks;
  for (int t = kMovingTicks + 1; t <= last; ++t) {
    for (int i = 0; i < count; ++i) {
      auto [x, y] = path(i, t);
      poses[static_cast<size_t>(i)]->set_position(x, y);
    }
    host_step_ms(w, host);
  }
  auto converged = [&] {
    for (int i = 0; i < count; ++i) {
      object* o = joiner.find(name_of(i));
      if (!o)
        return false;
      const auto p = position_of(o);
      auto [x, y] = path(i, last);
      if (p[0] != x || p[1] != y)
        return false;
    }
    return true;
  };
  for (int64_t elapsed = 0; elapsed <= 10000; elapsed += kTickMs) {
    if (converged()) {
      r.converge_ms = elapsed;
      break;
    }
    host_step_ms(w, host);
  }
  return r;
}

/// A dot the joiner drives, predicted: the cost of the host's step and of
/// one full replay on the client.
struct bench_simulation : predicted_simulation {
  bison::key_t component_class() const override { return "PoseComponent"_key; }
  void sample_input(object&, std::vector<std::byte>& command) override { command.assign(3, std::byte{1}); }
  void clear_presses(std::vector<std::byte>&) const override {}
  void step(object& obj, std::span<const std::byte>, const sim_step& s) override {
    const auto at = position_of(&obj);
    pose_of(&obj)->set_position(at[0] + 100.0f * s.dt, at[1]);
  }
  void save(const object& obj, std::vector<std::byte>& state) const override {
    const auto at = position_of(const_cast<object*>(&obj));
    state.resize(2 * sizeof(float));
    std::memcpy(state.data(), at.data(), state.size());
  }
  void load(object& obj, std::span<const std::byte> state) override {
    float v[2] = {0, 0};
    if (state.size() == sizeof(v))
      std::memcpy(v, state.data(), sizeof(v));
    pose_of(&obj)->set_position(v[0], v[1]);
  }
  float error(std::span<const std::byte> a, std::span<const std::byte> b) const override {
    return std::equal(a.begin(), a.end(), b.begin(), b.end()) ? 0.0f : 1e9f;
  }
  bool owns_field(bison::key_t, bison::key_t field) const override { return field == "position"_key; }
};

} // namespace

TEST(NetBench, PredictionCost) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  host.net->register_simulation(std::make_shared<bench_simulation>());
  joiner.net->register_simulation(std::make_shared<bench_simulation>());
  auto obj = make_net_object("dot", 0, 0);
  (*obj->find_component("NetworkComponent"_key))["authority"_key] = "Predicted"_key;
  make_arena(w, {obj});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("dot"), joiner.net->local_peer());
  ASSERT_TRUE(w.step_until([&] { return joiner.net->predicts(*joiner.find("dot")); }));

  // 100 ms each way, a correction forced every 30 frames.
  loopback_impairment imp;
  imp.latency_ms = 100;
  w.hub->set_impairment(imp);
  std::vector<double> frame_us, replay_us;
  for (int frame = 0; frame < 300; ++frame) {
    if (frame % 30 == 29)
      pose_of(host.find("dot"))->set_position(0.0f, static_cast<float>(frame));
    w.hub->advance(16);
    host.net->debug_step(1.0 / 60.0);
    const uint64_t before = joiner.net->corrections();
    auto t0 = std::chrono::steady_clock::now();
    joiner.net->receive();
    const auto t1 = std::chrono::steady_clock::now();
    joiner.net->simulate(1.0 / 60.0);
    const auto t2 = std::chrono::steady_clock::now();
    joiner.net->debug_step();
    if (joiner.net->corrections() != before)
      replay_us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    frame_us.push_back(std::chrono::duration<double, std::micro>(t2 - t1).count());
  }
  std::sort(frame_us.begin(), frame_us.end());
  std::sort(replay_us.begin(), replay_us.end());
  ASSERT_FALSE(replay_us.empty());
  std::printf("\nPrediction, 1 object, 200 ms round trip: simulate() median %.1f us; receive() with a replay "
              "median %.1f us (%zu replays)\n",
      frame_us[frame_us.size() / 2], replay_us[replay_us.size() / 2], replay_us.size());
}

TEST(NetBench, ReplicationCostPerObjectCount) {
  std::printf("\n| Objects | send() median ms | send() p95 ms | Host -> joiner bytes/s | Converge @10%% loss ms |\n");
  std::printf("|---:|---:|---:|---:|---:|\n");
  for (int count : object_counts()) {
    const bench_result r = run(count);
    std::printf("| %d | %.3f | %.3f | %.0f | %lld |\n", r.objects, r.send_median_ms, r.send_p95_ms, r.bytes_per_s,
        static_cast<long long>(r.converge_ms));
    // A smoke run: the session works; no timing assertions.
    EXPECT_GT(r.bytes_per_s, 0.0) << count << " objects";
    EXPECT_GE(r.converge_ms, 0) << count << " objects never converged";
  }
}
