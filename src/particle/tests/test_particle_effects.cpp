// MIT License © 2026 Binary Dice Games
/// @file test_particle_effects.cpp
/// @brief Bursts and one-shots, curves, motion and the editor's preview
///        (spec/73_particle_shapes/DESIGN.md sections 5 to 8).
#include "src/particle/tests/particle_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bdg::genie::test {
namespace {

using ParticleEffectsTest = particle_scene_test;

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

// -- Bursts and one-shots ---------------------------------------------------

TEST_F(ParticleEffectsTest, AOneShotBurstsStopsAndReportsOnce) {
  int done = 0;
  events_->subscribe("particle_burst_complete"_key, [&](const auto&) { ++done; });
  auto& e = burst({}, 30, {{"loop", false}, {"life", floats{0.5f, 0.5f}}});
  step(0.1f);
  EXPECT_EQ(count(), 30u);
  EXPECT_FALSE(e.playing());
  EXPECT_EQ(done, 0);
  step(0.1f, 20);
  EXPECT_EQ(count(), 0u);
  EXPECT_EQ(done, 1);
  EXPECT_TRUE(particles_->take_finished().empty()); // nobody asked for removal
  // Switched on again, also at once, it plays again.
  (e)["playing"_key] = true;
  step(0.1f);
  EXPECT_EQ(count(), 30u);
}

TEST_F(ParticleEffectsTest, AOneShotWithDurationEmitsForThatLong) {
  burst({}, 5, {{"loop", false}, {"duration", 1.0f}, {"life", floats{9.0f, 9.0f}}})["spawn_rate"_key] = 20.0f;
  step(0.3f, 10);
  EXPECT_NEAR(static_cast<float>(count()), 25.0f, 1.0f);
}

TEST_F(ParticleEffectsTest, ALoopBurstsEveryDuration) {
  burst({}, 4, {{"duration", 0.5f}, {"life", floats{99.0f, 99.0f}}});
  step(0.1f, 12); // at 0, 0.5 and 1.0
  EXPECT_EQ(count(), 12u);
}

TEST_F(ParticleEffectsTest, MethodsPlayStopAndBurst) {
  auto& e = burst({}, 10, {{"loop", false}, {"life", floats{5.0f, 5.0f}}, {"playing", false}});
  step(0.1f);
  EXPECT_EQ(count(), 0u);
  e.call("burst"_key, dynamic{key_t{0U}, {{"count"_key, field{7}}}});
  step(0.1f);
  EXPECT_EQ(count(), 7u);
  EXPECT_FALSE(e.playing());
  e.play();
  step(0.1f);
  EXPECT_EQ(count(), 17u);
  e.play(); // anew, over what is still there
  step(0.1f);
  EXPECT_EQ(count(), 27u);
  e.stop();
  step(0.1f);
  EXPECT_EQ(count(), 27u);
  e.burst(5);
  e.call("stop"_key, dynamic{key_t{0U}, {{"clear"_key, field{true}}}});
  step(0.1f);
  EXPECT_EQ(count(), 0u);
  e.stop(true);
  e.play();
  step(0.1f);
  EXPECT_EQ(count(), 10u);
}

TEST_F(ParticleEffectsTest, WhatDoesNotFitIsDropped) {
  auto& e = burst({}, 50, {{"max_particles", 20}, {"life", floats{9.0f, 9.0f}}});
  e["spawn_rate"_key] = 100.0f;
  step(0.1f, 30);
  EXPECT_EQ(count(), 20u);
  e["max_particles"_key] = 500; // no backlog comes out
  step(0.1f);
  EXPECT_EQ(count(), 30u);
}

TEST_F(ParticleEffectsTest, AnObjectIsRemovedWhenAllItsEmittersAreDone) {
  burst({}, 3, {{"loop", false}, {"destroy_when_done", true}, {"life", floats{0.2f, 0.2f}}});
  object* root = last_;
  auto& smoke = emitter({}, {{"loop", false}, {"duration", 0.6f}, {"life", floats{0.3f, 0.3f}}}, {}, root);
  step(0.1f, 6);
  EXPECT_EQ(live(root->id()).size(), 0u);
  EXPECT_TRUE(particles_->take_finished().empty()); // its smoke still rises
  step(0.1f, 6);
  EXPECT_FALSE(smoke.playing());
  const auto finished = particles_->take_finished();
  ASSERT_EQ(finished.size(), 1u);
  EXPECT_EQ(finished[0].id, root->id().id);
  step(0.1f, 3);
  EXPECT_TRUE(particles_->take_finished().empty()); // asked once
}

TEST_F(ParticleEffectsTest, OneThatNeverPlayedIsNotRemoved) {
  auto& e = burst({}, 3, {{"loop", false}, {"destroy_when_done", true}, {"playing", false}});
  step(0.1f, 5);
  EXPECT_TRUE(particles_->take_finished().empty());
  // While its particles live it counts as playing: a save then plays it again.
  e["life"_key] = floats{0.5f, 0.5f};
  e.play();
  step(0.1f, 2);
  EXPECT_TRUE(e.playing());
  step(0.1f, 6);
  EXPECT_FALSE(e.playing());
  EXPECT_EQ(particles_->take_finished().size(), 1u);
}

// -- Curves -----------------------------------------------------------------

TEST_F(ParticleEffectsTest, CurvesRunOverSecondsOrOverEachLife) {
  for (const bool over_life : {false, true}) {
    SCOPED_TRACE(over_life);
    for (const float life : {1.0f, 4.0f}) {
      burst({}, 1,
          {{"life", floats{life, life}}, {"size", floats{10.0f, 10.0f}},
              {"curve_time", over_life ? "Life"_key : "Seconds"_key}, {"size_curve", floats{0.0f, 1.0f, 1.0f, 3.0f}},
              {"tint_curve", floats{0.0f, 1, 1, 1, 1, 1.0f, 1, 1, 1, 0}}});
      step(0.5f);
      const float at = over_life ? 0.5f / life : 0.5f;
      EXPECT_NEAR(live().at(0).size, 10.0f * (1.0f + 2.0f * at), 1e-3f);
      EXPECT_NEAR(live()[0].tint.a, 1.0f - at, 1e-4f);
    }
  }
}

TEST_F(ParticleEffectsTest, BoundsFollowTheDrawnSizeAndTurn) {
  burst({}, 1, {{"size", floats{10.0f, 10.0f}}, {"size_curve", floats{0.0f, 2.0f}}});
  step();
  EXPECT_NEAR(particles_->live_bounds(id_)->max.x, 10.0f, 1e-4f);
  burst({}, 1, {{"size", floats{10.0f, 10.0f}}, {"rotation_degrees", floats{45.0f, 45.0f}}});
  step();
  EXPECT_NEAR(particles_->live_bounds(id_)->max.x, 7.0711f, 1e-3f);
}

// -- Motion -----------------------------------------------------------------

TEST_F(ParticleEffectsTest, ParticlesTurn) {
  burst({}, 50, {{"rotation_degrees", floats{10.0f, 30.0f}}, {"spin_degrees", floats{90.0f, 90.0f}}});
  step();
  for (const auto& p : live()) {
    EXPECT_GE(p.rotation, 10.0f * kRadian);
    EXPECT_LE(p.rotation, 30.0f * kRadian);
  }
  const float before = live()[0].rotation;
  step(0.5f);
  EXPECT_NEAR(live()[0].rotation - before, 45.0f * kRadian, 1e-4f);
}

TEST_F(ParticleEffectsTest, AlignedParticlesKeepTheirHeadingWhenTheyStop) {
  burst({}, 1,
      {{"align_to_velocity", true}, {"initial_speed", floats{50.0f, 50.0f}}, {"drag", 200.0f},
          {"spin_degrees", floats{90.0f, 90.0f}}});
  last_->pose()->set_rotation(1.0f);
  step(0.5f);
  step(0.5f);
  const auto p = live().at(0);
  EXPECT_NEAR(std::atan2(p.heading.y, p.heading.x), 1.0f, 1e-3f);
  EXPECT_EQ(p.rotation, 0.0f); // spin is ignored
}

TEST_F(ParticleEffectsTest, GravityAndDragDoNotDependOnTheFrameRate) {
  for (const int rate : {30, 120}) {
    SCOPED_TRACE(rate);
    const float dt = 1.0f / static_cast<float>(rate);
    burst({}, 1,
        {{"initial_speed", floats{100.0f, 100.0f}}, {"gravity", floats{0.0f, 200.0f}}, {"drag", 2.0f},
            {"life", floats{9.0f, 9.0f}}});
    step(dt, rate); // a second
    const vec2 p = live().at(0).world_position;
    // v' = g - k v: the closed solution after a second with k = 2.
    const float fade = (1.0f - std::exp(-2.0f)) / 2.0f;
    EXPECT_NEAR(p.x, 100.0f * fade, 1.6f);
    EXPECT_NEAR(p.y, 100.0f * (1.0f - fade), 1.6f);
  }
}

TEST_F(ParticleEffectsTest, InfluenceScalesForcesButNotGravity) {
  wind({}, {{"strength", 100.0f}});
  for (const float influence : {0.0f, 1.0f, 2.0f}) {
    burst({}, 1, {{"force_influence", influence}, {"gravity", floats{0.0f, 300.0f}}});
    step(0.1f);
    EXPECT_NEAR(live().at(0).world_position.x, influence, 1e-3f);
    EXPECT_NEAR(live()[0].world_position.y, 3.0f, 1e-3f);
  }
}

// -- Preview ----------------------------------------------------------------

TEST_F(ParticleEffectsTest, PreviewRunsTheSelectionAndChangesNothing) {
  int done = 0;
  events_->subscribe("particle_burst_complete"_key, [&](const auto&) { ++done; });
  auto& e = burst({}, 8,
      {{"loop", false}, {"destroy_when_done", true}, {"playing", false}, {"life", floats{0.5f, 0.5f}}});
  const auto root = last_->id();
  emitter({}, {{"spawn_rate", 0.0f}, {"burst_count", floats{2.0f, 2.0f}}}, {}, last_);
  const auto below = id_;
  burst({}, 3, {});
  const auto other = id_;
  EXPECT_TRUE(particles_->preview(*scene_, {root}, 0.1f));
  EXPECT_EQ(live(root).size(), 8u);
  EXPECT_EQ(live(other).size(), 0u);
  EXPECT_EQ(live(below).size(), 2u);
  EXPECT_FALSE(e.playing());
  // It ends, and starts again after a second.
  for (int i = 0; i < 6; ++i)
    particles_->preview(*scene_, {root}, 0.1f);
  EXPECT_EQ(live(root).size(), 0u);
  for (int i = 0; i < 9; ++i)
    particles_->preview(*scene_, {root}, 0.1f);
  EXPECT_EQ(live(root).size(), 8u);
  EXPECT_EQ(done, 0);
  EXPECT_TRUE(particles_->take_finished().empty());
  // Edits apply to the particles in the air.
  e["size_curve"_key] = floats{0.0f, 2.0f};
  particles_->preview(*scene_, {root}, 0.0f); // paused
  EXPECT_EQ(live(root).at(0).size, 16.0f);
  // Deselected, or played, they are gone.
  EXPECT_FALSE(particles_->preview(*scene_, {}, 0.1f));
  EXPECT_EQ(live(root).size(), 0u);
  particles_->preview(*scene_, {root}, 0.1f);
  step(0.0f);
  EXPECT_EQ(live(root).size(), 0u);
}

TEST_F(ParticleEffectsTest, PreviewStartsAnewOnRequest) {
  burst({}, 8, {{"life", floats{5.0f, 5.0f}}})["spawn_rate"_key] = 10.0f;
  for (int i = 0; i < 10; ++i)
    particles_->preview(*scene_, {id_}, 0.1f);
  EXPECT_GT(count(), 16u);
  particles_->restart_preview();
  particles_->preview(*scene_, {id_}, 0.0f);
  EXPECT_EQ(count(), 8u);
}

} // namespace
} // namespace bdg::genie::test
