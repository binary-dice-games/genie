// MIT License © 2026 Binary Dice Games
/// @file test_interpolation.cpp
/// @brief Clock sync and snapshot interpolation
///        (spec/39_networking/PLAN.md step 8).
#include "src/net/interpolator.hpp"
#include "src/net/tests/net_test_harness.hpp"

#include <random>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

const net_id kId{1, 1};
constexpr uint64_t kSlot = 7;

std::vector<float> at(const interpolator& in, int64_t t, const interp_settings& s = {}) {
  auto v = in.sample(kId, kSlot, t, s);
  return v ? *v : std::vector<float>{};
}

} // namespace

// ── Clock ──────────────────────────────────────────────────────────────────

TEST(NetClock, EstimatesTheOffsetUnderSymmetricJitter) {
  std::mt19937 rng(3);
  std::uniform_int_distribution<int> jitter(0, 20);
  net_clock clock;
  const int64_t offset = 123456; // host = local + offset
  int64_t local = 1000;
  for (int i = 0; i < 32; ++i) {
    const int64_t sent = local;
    const int64_t out = 20 + jitter(rng);
    const int64_t back = 20 + jitter(rng);
    const int64_t host = sent + out + offset;
    local = sent + out + back;
    clock.add_sample(sent, host, local);
    local += 100;
  }
  EXPECT_NEAR(static_cast<double>(clock.offset()), static_cast<double>(offset), 2.0);
  EXPECT_GE(clock.best_rtt(), 40);
}

TEST(NetClock, JoinerSyncsToTheHostOverLoopback) {
  net_test_world w;
  w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  loopback_impairment imp;
  imp.latency_ms = 30;
  imp.jitter_ms = 10;
  imp.seed = 5;
  w.hub->set_impairment(imp);
  ASSERT_TRUE(start_session(w));
  for (int i = 0; i < 60; ++i)
    w.step();
  ASSERT_TRUE(joiner.net->clock().synced());
  // One hub clock: the true offset is 0.
  EXPECT_NEAR(static_cast<double>(joiner.net->clock().offset()), 0.0, 6.0);
  EXPECT_NEAR(static_cast<double>(joiner.net->host_time()), static_cast<double>(w.hub->now_ms()), 6.0);
}

// ── Interpolation math ─────────────────────────────────────────────────────

TEST(NetInterpolator, BlendsLinearlyAtRenderTime) {
  interpolator in;
  in.add(kId, kSlot, 0, {0, 0}, false, {});
  in.add(kId, kSlot, 100, {10, 20}, false, {});
  EXPECT_EQ(at(in, 50), (std::vector<float>{5, 10}));
  EXPECT_EQ(at(in, 25), (std::vector<float>{2.5f, 5}));
  EXPECT_EQ(at(in, -10), (std::vector<float>{0, 0})) << "before the oldest: hold";
}

TEST(NetInterpolator, ExtrapolationStopsAtTheLimit) {
  interpolator in;
  interp_settings s;
  s.max_extrapolation_ms = 250;
  in.add(kId, kSlot, 0, {0}, false, s);
  in.add(kId, kSlot, 100, {10}, false, s);
  EXPECT_FLOAT_EQ(at(in, 150, s)[0], 15.0f);
  EXPECT_FLOAT_EQ(at(in, 350, s)[0], 35.0f);
  EXPECT_FLOAT_EQ(at(in, 5000, s)[0], 35.0f);
}

TEST(NetInterpolator, ATeleportSnaps) {
  interpolator in;
  interp_settings s;
  s.snap_distance = 256;
  in.add(kId, kSlot, 0, {0, 0}, false, s);
  in.add(kId, kSlot, 100, {10, 0}, false, s);
  in.add(kId, kSlot, 200, {5000, 0}, false, s);
  EXPECT_EQ(at(in, 150, s), (std::vector<float>{5000, 0})) << "no blend across the jump";
}

TEST(NetInterpolator, RotationTakesTheShortestArc) {
  interpolator in;
  in.add(kId, kSlot, 0, {3.0f}, true, {});
  in.add(kId, kSlot, 100, {-3.0f}, true, {});
  const float mid = at(in, 50)[0];
  // Through pi, not through 0.
  EXPECT_NEAR(std::abs(mid), 3.14159f, 1e-3f);
  EXPECT_NEAR(angle_delta(3.0f, -3.0f), 0.2832f, 1e-3f);
}

TEST(NetInterpolator, ForgetDropsAnObjectsBuffers) {
  interpolator in;
  in.add(kId, kSlot, 0, {1}, false, {});
  in.add(net_id{1, 2}, kSlot, 0, {1}, false, {});
  in.forget(kId);
  EXPECT_FALSE(in.sample(kId, kSlot, 0, {}).has_value());
  EXPECT_TRUE(in.sample(net_id{1, 2}, kSlot, 0, {}).has_value());
}

// ── Over loopback ──────────────────────────────────────────────────────────

TEST(NetInterpolation, AuthorityObjectsAreNeverInterpolated) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 0, 0, false, 0, true)});
  ASSERT_TRUE(start_session(w));
  for (int i = 0; i < 20; ++i) {
    pose_of(host.find("Box"))->set_position(static_cast<float>(i), 0);
    w.step();
  }
  EXPECT_TRUE(host.net->interp().empty());
  EXPECT_FALSE(joiner.net->interp().empty());
  EXPECT_FLOAT_EQ(position_of(host.find("Box"))[0], 19.0f);
}

TEST(NetInterpolation, InterpolateOffWritesAtOnce) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 0, 0, false, 0, false)});
  ASSERT_TRUE(start_session(w));
  pose_of(host.find("Box"))->set_position(40, 0);
  w.step();
  w.step();
  EXPECT_TRUE(joiner.net->interp().empty());
  EXPECT_FLOAT_EQ(position_of(joiner.find("Box"))[0], 40.0f);
}

TEST(NetInterpolation, ASuddenStopOrTurnNeverOvershoots) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 0, 0, false, 0, true)});
  ASSERT_TRUE(start_session(w));
  // Walk right, stop dead, then (after a pause) walk back.
  float x = 0;
  float highest = 0;
  const auto run = [&](float step, int ticks) {
    for (int i = 0; i < ticks; ++i) {
      x += step;
      pose_of(host.find("Box"))->set_position(x, 0);
      w.step();
      highest = std::max(highest, position_of(joiner.find("Box"))[0]);
    }
  };
  run(3.0f, 30);
  run(0.0f, 30);
  EXPECT_FLOAT_EQ(position_of(joiner.find("Box"))[0], 90.0f) << "rests where the authority stopped";
  run(-3.0f, 10);
  run(0.0f, 30);
  EXPECT_LE(highest, 90.0f);
  EXPECT_FLOAT_EQ(position_of(joiner.find("Box"))[0], 60.0f);
}

TEST(NetInterpolation, ConstantVelocityHasNoBackwardStepsUnderLoss) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 0, 0, false, 0, true)});
  ASSERT_TRUE(start_session(w));
  loopback_impairment imp;
  imp.latency_ms = 40;
  imp.loss = 0.15f;
  imp.seed = 11;
  w.hub->set_impairment(imp);
  float x = 0;
  float last_shown = -1e9f;
  int backward = 0;
  bool moved = false;
  for (int i = 0; i < 200; ++i) {
    x += 2.0f;
    pose_of(host.find("Box"))->set_position(x, 0);
    w.step();
    const float shown = position_of(joiner.find("Box"))[0];
    if (i > 20) {
      if (shown < last_shown - 1e-3f)
        ++backward;
      moved = moved || shown > 20.0f;
    }
    last_shown = shown;
  }
  EXPECT_TRUE(moved);
  EXPECT_EQ(backward, 0);
  // Displayed about interp_delay behind the authority.
  const float lag = x - position_of(joiner.find("Box"))[0];
  EXPECT_GT(lag, 0.0f);
  EXPECT_LT(lag, 20.0f);
}
