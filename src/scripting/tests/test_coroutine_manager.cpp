// MIT License © 2026 Binary Dice Games
// Tests for genie::coroutine/genie::coroutine_manager
// (spec/15_coroutines/DESIGN.md). Every behavioral assertion is driven entirely
// through debug_step() -- never a real wall-clock tick() -- mirroring
// animation_manager::debug_step()'s /input_manager::debug_tick()'s "bypass the
// real driver" precedent, so these tests are deterministic.
#include <gtest/gtest.h>

#include "src/math/field_vector_view.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

// ── Coroutine bodies used across the tests below ──────────────────────────

// Logs 1..n, one value per tick (co_await wait_frames(1) between each).
genie::coroutine count_to(std::vector<int>& log, int n) {
  for (int i = 1; i <= n; ++i) {
    co_await genie::wait_frames(1);
    log.push_back(i);
  }
}

// Logs @p tag once, after @p seconds of accumulated dt have elapsed.
genie::coroutine log_after_seconds(
    std::vector<std::string>& log,
    float seconds,
    std::string tag) {
  co_await genie::wait_seconds(seconds);
  log.push_back(std::move(tag));
}

// Logs @p tag once @p flag becomes true, re-tested every tick.
genie::coroutine log_when_true(
    std::vector<std::string>& log,
    const bool& flag,
    std::string tag) {
  co_await genie::wait_until([&flag] { return flag; });
  log.push_back(std::move(tag));
}

// Composition: an outer coroutine that awaits a nested one directly, the
// same "co_await another coroutine function" shape a real game script uses
// to sequence "move, then animate" (see MoveThenPlayAnimationExample below).
genie::coroutine inner_sequence(std::vector<std::string>& log) {
  log.push_back("inner-start");
  co_await genie::wait_frames(2);
  log.push_back("inner-end");
}

genie::coroutine outer_sequence(std::vector<std::string>& log) {
  log.push_back("outer-start");
  co_await inner_sequence(log);
  log.push_back("outer-after-inner");
}

// An unbounded loop that never yields inside the loop body until told to --
// used to prove start() runs synchronously up to the first suspension.
genie::coroutine runs_immediately(std::vector<std::string>& log) {
  log.push_back("ran");
  co_await genie::wait_frames(1);
  log.push_back("resumed");
}

genie::coroutine throws_before_first_yield() {
  throw std::runtime_error("boom");
  co_return; // NOLINT(unreachable) -- keeps the function a coroutine.
}

genie::coroutine throws_after_yield() {
  co_await genie::wait_frames(1);
  throw std::runtime_error("boom-later");
}

// Move a pose_component's position one step per tick toward a target,
// finishing once within epsilon -- realistic "script moves an object over
// multiple frames" logic, matching object.hpp's subclassing example.
genie::coroutine move_to(
    genie::pose_component& pose,
    float target_x,
    float target_y,
    float step) {
  while (true) {
    genie::vec2 current =
        static_cast<genie::vec2>(genie::vec2_field_view(pose["position"_key]));
    float x = current.x;
    float y = current.y;
    float dx = target_x - x;
    float dy = target_y - y;
    float dist = std::sqrt(dx * dx + dy * dy);
    if (dist <= 0.01f) {
      pose.set_position(target_x, target_y);
      co_return;
    }
    float t = std::min(1.0f, step / dist);
    pose.set_position(x + dx * t, y + dy * t);
    co_await genie::wait_frames(1);
  }
}

// A second coroutine, composed after move_to() finishes -- flips
// "animation"/"playing" the same way a real script would select and start
// an animation, then "finishes playing" after a fixed duration.
genie::coroutine play_animation(
    genie::animated_sprite_component& anim,
    std::string name,
    float duration) {
  anim.as<std::string>("animation"_key) = name;
  anim.as<bool>("playing"_key) = true;
  co_await genie::wait_seconds(duration);
  anim.as<bool>("playing"_key) = false;
}

// The user-facing motivating example: one script function that moves to a
// position, then plays an animation once it arrives, spanning many frames.
genie::coroutine move_then_play_animation(
    genie::pose_component& pose,
    genie::animated_sprite_component& anim,
    float target_x,
    float target_y) {
  co_await move_to(pose, target_x, target_y, /*step=*/5.0f);
  co_await play_animation(anim, "attack", /*duration=*/0.5f);
}

// ── Fixture ─────────────────────────────────────────────────────────────

struct CoroutineManagerTest : public ::testing::Test {
  genie::coroutine_manager_ptr mgr;

  void SetUp() override {
    genie::register_engine_classes();
    mgr = genie::coroutine_manager::instantiate();
  }
};

} // namespace

// ── Basic scheduling primitives ────────────────────────────────────────────

TEST_F(CoroutineManagerTest, StartRunsSynchronouslyUpToFirstSuspension) {
  std::vector<std::string> log;
  mgr->start(runs_immediately(log));

  // "ran" is logged by start() itself, before any tick -- matches Unity's
  // StartCoroutine() running its argument up to the first yield.
  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log[0], "ran");
  EXPECT_EQ(mgr->running_count(), 1U);

  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 2U);
  EXPECT_EQ(log[1], "resumed");
  EXPECT_EQ(mgr->running_count(), 0U);
}

TEST_F(CoroutineManagerTest, WaitFramesResumesOncePerTick) {
  std::vector<int> log;
  mgr->start(count_to(log, 3));

  EXPECT_TRUE(log.empty());
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log[0], 1);
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 2U);
  EXPECT_EQ(log[1], 2);
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 3U);
  EXPECT_EQ(log[2], 3);
  EXPECT_EQ(mgr->running_count(), 0U);
}

TEST_F(CoroutineManagerTest, WaitSecondsAccumulatesAcrossTicks) {
  std::vector<std::string> log;
  mgr->start(log_after_seconds(log, 1.0f, "done"));

  mgr->debug_step(0.4f);
  EXPECT_TRUE(log.empty());
  mgr->debug_step(0.4f);
  EXPECT_TRUE(log.empty()); // 0.8s elapsed, still short of 1.0s
  mgr->debug_step(0.4f);
  ASSERT_EQ(log.size(), 1U); // 1.2s elapsed, now satisfied
  EXPECT_EQ(log[0], "done");
}

TEST_F(CoroutineManagerTest, WaitUntilResumesOnceConditionIsTrue) {
  std::vector<std::string> log;
  bool flag = false;
  mgr->start(log_when_true(log, flag, "flagged"));

  mgr->debug_step(0.0f);
  EXPECT_TRUE(log.empty());
  flag = true;
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log[0], "flagged");
}

TEST_F(CoroutineManagerTest, StopCancelsARunningCoroutine) {
  std::vector<int> log;
  auto id = mgr->start(count_to(log, 5));
  ASSERT_TRUE(mgr->is_running(id));

  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 1U);

  mgr->stop(id);
  EXPECT_FALSE(mgr->is_running(id));
  EXPECT_EQ(mgr->running_count(), 0U);

  // Stopped, so no further ticks advance it.
  mgr->debug_step(0.0f);
  mgr->debug_step(0.0f);
  EXPECT_EQ(log.size(), 1U);
}

TEST_F(CoroutineManagerTest, StoppingAnUnknownOrFinishedIdIsANoOp) {
  std::vector<int> log;
  auto id = mgr->start(count_to(log, 1));
  mgr->debug_step(0.0f); // finishes
  EXPECT_FALSE(mgr->is_running(id));

  mgr->stop(id); // already finished
  mgr->stop(genie::coroutine_id{9999}); // never existed
  EXPECT_EQ(mgr->running_count(), 0U);
}

// ── start() and stop() from inside a coroutine ─────────────────────────────

TEST_F(CoroutineManagerTest, ACoroutineMayStartOthers) {
  std::vector<int> log;
  bool after = false;
  auto starts_many = [](genie::coroutine_manager& mgr, std::vector<int>& log, bool& after) -> genie::coroutine {
    co_await genie::wait_frames(1);
    for (int i = 0; i < 100; ++i) // Enough to move the list of running ones.
      mgr.start(count_to(log, 1));
    co_await genie::wait_frames(1);
    after = true;
  };
  mgr->start(starts_many(*mgr, log, after));

  mgr->debug_step(0.0f);
  EXPECT_EQ(mgr->running_count(), 101U);
  EXPECT_TRUE(log.empty()); // Their first tick is the next one.

  mgr->debug_step(0.0f);
  EXPECT_TRUE(after);
  EXPECT_EQ(log.size(), 100U);
  EXPECT_EQ(mgr->running_count(), 0U);
}

TEST_F(CoroutineManagerTest, ACoroutineMayStopItselfAndOthers) {
  std::vector<int> log;
  std::vector<genie::coroutine_id> ids;
  bool ran_on = false;
  auto stops_all =
      [](genie::coroutine_manager& mgr, std::vector<genie::coroutine_id>& ids, bool& ran_on) -> genie::coroutine {
    co_await genie::wait_frames(1);
    for (genie::coroutine_id id : ids)
      mgr.stop(id);
    ran_on = true;
    co_await genie::wait_frames(1);
    ADD_FAILURE() << "resumed after it was stopped";
  };
  ids.push_back(mgr->start(count_to(log, 5)));
  ids.push_back(mgr->start(stops_all(*mgr, ids, ran_on)));
  ids.push_back(mgr->start(count_to(log, 5)));

  mgr->debug_step(0.0f);
  EXPECT_TRUE(ran_on);
  EXPECT_EQ(log.size(), 1U); // The first had its turn, the last did not.
  EXPECT_EQ(mgr->running_count(), 0U);
  mgr->debug_step(0.0f);
  EXPECT_EQ(log.size(), 1U);
}

// ── Composition (nested co_await of another coroutine) ─────────────────────

TEST_F(CoroutineManagerTest, ComposesNestedCoroutinesInOrder) {
  std::vector<std::string> log;
  mgr->start(outer_sequence(log));

  // Only the outer coroutine's own pre-await code has run so far.
  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log[0], "outer-start");

  // Tick 1: the outer's wait_for_coroutine instruction gets its nested
  // coroutine started for the first time (inner's own pre-await code runs).
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 2U);
  EXPECT_EQ(log[1], "inner-start");

  // Tick 2: inner's wait_frames(2) counts its first tick -- not satisfied
  // yet, so nothing new is logged.
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 2U);

  // Tick 3: inner's wait_frames(2) is now satisfied, so inner resumes to
  // completion ("inner-end") *and* the outer immediately resumes past its
  // co_await in this same tick ("outer-after-inner") -- resuming a
  // just-finished nested coroutine costs no extra tick, the same as any
  // other yield_instruction becoming satisfied.
  mgr->debug_step(0.0f);
  ASSERT_EQ(log.size(), 4U);
  EXPECT_EQ(log[2], "inner-end");
  EXPECT_EQ(log[3], "outer-after-inner");
  EXPECT_EQ(mgr->running_count(), 0U);
}

// ── Exception propagation ───────────────────────────────────────────────────

TEST_F(
    CoroutineManagerTest,
    ExceptionBeforeFirstSuspensionPropagatesFromStart) {
  EXPECT_THROW(mgr->start(throws_before_first_yield()), std::runtime_error);
  EXPECT_EQ(mgr->running_count(), 0U);
}

TEST_F(CoroutineManagerTest, ExceptionAfterSuspensionPropagatesFromDebugStep) {
  mgr->start(throws_after_yield());
  EXPECT_EQ(mgr->running_count(), 1U);
  EXPECT_THROW(mgr->debug_step(0.0f), std::runtime_error);
}

// ── The motivating example from the feature request: move, then animate ───

TEST_F(CoroutineManagerTest, MoveThenPlayAnimationExample) {
  auto obj = genie::object::create("Hero");
  auto pose = dynamic::instantiate<genie::pose_component>(
      "genie"_key, "PoseComponent"_key);
  auto anim = dynamic::instantiate<genie::animated_sprite_component>(
      "genie"_key, "AnimatedSpriteComponent"_key);
  obj->set_component(
      "PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  obj->set_component(
      "AnimatedSpriteComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(anim)});

  auto id = mgr->start(move_then_play_animation(*pose, *anim, 10.0f, 0.0f));

  bool reached = false;
  for (int i = 0; i < 10 && !reached; ++i) {
    genie::vec2 current = static_cast<genie::vec2>(
        genie::vec2_field_view((*pose)["position"_key]));
    reached =
        std::abs(current.x - 10.0f) < 0.01f && std::abs(current.y) < 0.01f;
    if (!reached)
      mgr->debug_step(0.0f);
  }
  ASSERT_TRUE(reached) << "move_to() never converged on the target position";
  // The animation hasn't started yet -- move_then_play_animation() is still
  // suspended inside move_to()'s final co_return until the next tick.
  EXPECT_TRUE(mgr->is_running(id));

  bool animation_started = false;
  for (int i = 0; i < 5 && !animation_started; ++i) {
    animation_started =
        anim->get_as<std::string>("animation"_key, "") == "attack";
    if (!animation_started)
      mgr->debug_step(0.0f);
  }
  ASSERT_TRUE(animation_started) << "play_animation() was never composed in";
  EXPECT_TRUE(anim->get_as<bool>("playing"_key, false));

  mgr->debug_step(0.6f); // satisfies play_animation()'s wait_seconds(0.5f)
  EXPECT_FALSE(anim->get_as<bool>("playing"_key, true));
  EXPECT_FALSE(mgr->is_running(id));
}
