// MIT License © 2026 Binary Dice Games
// Tests for genie::input_injector: the queue agents' input goes through
// (spec/12_input/DESIGN.md, "Injected input"). Time is passed in, no window.
#include <gtest/gtest.h>

#include "src/input/input_injector.hpp"

#include "src/input/input_controls.hpp"

#include <chrono>
#include <string>
#include <vector>

namespace genie = bdg::genie;
using kind = genie::injected_step::kind;
using namespace std::chrono_literals;

namespace {

genie::injected_step step(kind what, std::string name = {}, bool down = false) {
  genie::injected_step s;
  s.what = what;
  s.name = std::move(name);
  s.down = down;
  return s;
}

genie::injected_step wait(int ms) {
  genie::injected_step s;
  s.ms = ms;
  return s;
}

bool ready(std::future<void>& f) {
  return f.wait_for(0s) == std::future_status::ready;
}

TEST(InputInjector, PlaysOneStepAFrameAndEndsAfterTheLastWasDrawn) {
  genie::input_injector injector;
  auto done = injector.submit({step(kind::key, "space", true), step(kind::key, "space", false)});
  const genie::input_injector::clock::time_point now{};

  EXPECT_EQ(injector.next_frame(now).size(), 1u);
  EXPECT_EQ(injector.state().controls.count("space"), 1u);
  EXPECT_EQ(injector.next_frame(now).size(), 1u);
  EXPECT_TRUE(injector.state().controls.empty());
  EXPECT_FALSE(ready(done));
  EXPECT_TRUE(injector.next_frame(now).empty());
  EXPECT_TRUE(ready(done));
  EXPECT_FALSE(injector.busy());
}

TEST(InputInjector, WaitHoldsWhatIsDown) {
  genie::input_injector injector;
  injector.submit({step(kind::key, "w", true), wait(50), step(kind::key, "w", false)});
  const genie::input_injector::clock::time_point start{};
  injector.next_frame(start);
  injector.next_frame(start); // the wait starts here
  injector.next_frame(start + 49ms);
  EXPECT_EQ(injector.state().controls.count("w"), 1u);
  injector.next_frame(start + 50ms);
  EXPECT_TRUE(injector.state().controls.empty());
}

TEST(InputInjector, AGestureLastsOneFrame) {
  genie::input_injector injector;
  injector.submit({step(kind::gesture, "Map/Swipe")});
  injector.next_frame();
  EXPECT_EQ(injector.state().gestures.count("Map/Swipe"), 1u);
  injector.next_frame();
  EXPECT_TRUE(injector.state().gestures.empty());
}

TEST(InputInjector, CancelDropsTheQueueAndReleasesEverything) {
  genie::input_injector injector;
  auto done = injector.submit({step(kind::key, "a", true), wait(1000), step(kind::text, "never")});
  injector.next_frame();
  injector.cancel();
  EXPECT_TRUE(ready(done));
  const auto played = injector.next_frame();
  ASSERT_EQ(played.size(), 1u);
  EXPECT_EQ(played[0].what, kind::release_all);
  EXPECT_TRUE(injector.state().controls.empty());
  EXPECT_TRUE(injector.next_frame().empty());
}

TEST(InputInjector, TheRealMouseTakesOverOnlyBetweenSequences) {
  genie::input_injector injector;
  injector.submit({step(kind::mouse_move), step(kind::mouse_button, "mouse_left", true)});
  injector.next_frame();
  injector.yield_mouse();
  EXPECT_TRUE(injector.state().mouse.has_value());
  injector.next_frame();
  injector.next_frame();
  injector.yield_mouse(); // the button is still down
  EXPECT_TRUE(injector.state().mouse.has_value());
  injector.submit({step(kind::mouse_button, "mouse_left", false)});
  injector.next_frame();
  injector.next_frame();
  injector.yield_mouse();
  EXPECT_FALSE(injector.state().mouse.has_value());
}

TEST(InputInjector, KnowsTheKeysOfInputMaps) {
  for (const char* key : {"a", "0", "f12", "space", "enter", "left_shift", "right_alt", "up"}) {
    EXPECT_TRUE(genie::is_injectable_key(key)) << key;
    EXPECT_TRUE(genie::input_controls::is_valid_control("keyboard", key)) << key;
  }
  EXPECT_TRUE(genie::is_injectable_key("delete"));
  EXPECT_FALSE(genie::is_injectable_key("mouse_left"));
}

} // namespace
