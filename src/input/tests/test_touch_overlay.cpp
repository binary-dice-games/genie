// MIT License © 2026 Binary Dice Games
// The on-screen touch controls (docs/platforms.md): layout, which finger holds
// what, and what input_manager makes of it. No SDL, no window.
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/events/event_manager.hpp"
#include "src/input/input_config.hpp"
#include "src/input/input_injector.hpp"
#include "src/input/input_manager.hpp"
#include "src/input/touch_overlay.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <memory>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

constexpr const char* kSettings = R"({
  "sticks": {"move": {"action": "Player/Move", "x": 0.3, "y": 0.3, "size": 0.4}},
  "buttons": {
    "jump": {"action": "Jump", "label": "A", "x": 0.2, "y": 0.2, "size": 0.2},
    "left": {"action": "Player/Turn", "corner": "top_right", "x": 0.2, "y": 0.2, "size": 0.2, "value": -1},
    "nothing": {"label": "no action"}
  }
})";

/// A 1000x500 window filled by the game: the stick is at (150, 350) with a
/// radius of 100, Jump at (900, 400) and Turn at (900, 100) with one of 50.
std::shared_ptr<genie::touch_overlay> make_overlay() {
  return std::make_shared<genie::touch_overlay>(*extensions::from_json(kSettings));
}

void show(genie::touch_overlay& overlay) {
  overlay.set_view({{1000.0f, 500.0f}, {{0.0f, 0.0f}, {1000.0f, 500.0f}}});
}

genie::touch_point at(uint64_t id, float x, float y) {
  return {id, x / 1000.0f, y / 500.0f};
}

/// One frame; returns the fingers left to the game.
std::vector<genie::touch_point> frame(genie::touch_overlay& overlay, std::vector<genie::touch_point> touches) {
  show(overlay);
  overlay.update(touches);
  return touches;
}

} // namespace

TEST(TouchOverlayTest, ReadsControlsAndPlacesThemFromTheirCorners) {
  auto overlay = make_overlay();
  ASSERT_EQ(overlay->controls().size(), 3u); // the one without an action is skipped
  show(*overlay);
  for (size_t i = 0; i < 3; ++i) {
    const auto& c = overlay->controls()[i];
    const auto p = overlay->place(i);
    if (c.stick) {
      EXPECT_NEAR(p.center.x, 150.0f, 0.01f);
      EXPECT_NEAR(p.center.y, 350.0f, 0.01f);
      EXPECT_NEAR(p.radius, 100.0f, 0.01f);
    } else {
      EXPECT_NEAR(p.center.x, 900.0f, 0.01f);
      EXPECT_NEAR(p.center.y, c.top ? 100.0f : 400.0f, 0.01f);
      EXPECT_FLOAT_EQ(c.value, c.top ? -1.0f : 1.0f);
    }
  }
}

TEST(TouchOverlayTest, AStickFollowsItsFingerPastItsEdge) {
  auto overlay = make_overlay();
  EXPECT_TRUE(frame(*overlay, {at(1, 200, 350)}).empty());
  auto move = overlay->action("Player", "Move");
  ASSERT_TRUE(move);
  EXPECT_NEAR(move->x, 0.5f, 1e-4f);
  EXPECT_NEAR(move->y, 0.0f, 1e-4f);
  EXPECT_FALSE(overlay->action("Menu", "Move")); // another map's action
  frame(*overlay, {at(1, 150, 0)});
  move = overlay->action("Player", "Move");
  ASSERT_TRUE(move);
  EXPECT_NEAR(move->y, -1.0f, 1e-4f); // up, no longer than 1
  frame(*overlay, {});
  EXPECT_FALSE(overlay->action("Player", "Move"));
}

TEST(TouchOverlayTest, SeveralFingersHoldSeveralControlsAndTheRestIsTheGames) {
  auto overlay = make_overlay();
  const auto left = frame(*overlay, {at(1, 150, 350), at(2, 900, 400), at(3, 500, 100)});
  ASSERT_EQ(left.size(), 1u);
  EXPECT_EQ(left[0].id, 3u);
  EXPECT_TRUE(overlay->action("Player", "Jump")->pressed);
}

TEST(TouchOverlayTest, AFingerThatSlidesOntoAControlDoesNotTakeIt) {
  auto overlay = make_overlay();
  frame(*overlay, {at(1, 500, 100)});
  EXPECT_EQ(frame(*overlay, {at(1, 900, 400)}).size(), 1u);
  EXPECT_FALSE(overlay->any_held());
}

TEST(TouchOverlayTest, OwnsTheMouseUntilTheFrameItsFingerLifted) {
  auto overlay = make_overlay();
  frame(*overlay, {at(1, 900, 400)});
  EXPECT_TRUE(overlay->owns_pointer());
  frame(*overlay, {});
  EXPECT_TRUE(overlay->owns_pointer()); // the button goes up in this frame
  frame(*overlay, {});
  EXPECT_FALSE(overlay->owns_pointer());
  // The mouse is the first finger; a second one on a control leaves it alone.
  frame(*overlay, {at(2, 500, 100)});
  frame(*overlay, {at(2, 500, 100), at(3, 900, 400)});
  EXPECT_TRUE(overlay->any_held());
  EXPECT_FALSE(overlay->owns_pointer());
  EXPECT_FALSE(overlay->pointer());
}

TEST(TouchOverlayTest, TheNextFingerIsTheMouseWhileTheFirstHoldsAControl) {
  auto overlay = make_overlay();
  frame(*overlay, {at(1, 150, 350)});
  EXPECT_FALSE(overlay->pointer());
  frame(*overlay, {at(1, 150, 350), at(2, 900, 400)}); // on a control: no mouse either
  EXPECT_FALSE(overlay->pointer());
  EXPECT_EQ(frame(*overlay, {at(1, 150, 350), at(3, 500, 100)}).size(), 1u); // still a touch for the bindings
  ASSERT_TRUE(overlay->pointer());
  EXPECT_TRUE(overlay->pointer()->pressed);
  EXPECT_NEAR(overlay->pointer()->at.x, 500.0f, 1e-3f);

  frame(*overlay, {at(3, 520, 100)}); // it stays the mouse when the first one lifts
  ASSERT_TRUE(overlay->pointer());
  EXPECT_FALSE(overlay->pointer()->pressed);
  EXPECT_TRUE(overlay->pointer()->down);
  EXPECT_NEAR(overlay->pointer()->at.x, 520.0f, 1e-3f);
  frame(*overlay, {at(3, 520, 100), at(4, 600, 100)}); // the system's mouse now, but there is one already
  EXPECT_TRUE(overlay->owns_pointer());
  EXPECT_NEAR(overlay->pointer()->at.x, 520.0f, 1e-3f);

  frame(*overlay, {at(4, 600, 100)});
  ASSERT_TRUE(overlay->pointer());
  EXPECT_FALSE(overlay->pointer()->down); // told for one frame, where it lifted
  EXPECT_NEAR(overlay->pointer()->at.x, 520.0f, 1e-3f);
  frame(*overlay, {at(4, 600, 100)});
  EXPECT_FALSE(overlay->pointer());
  EXPECT_TRUE(overlay->owns_pointer()); // a finger at rest does not become a click
  frame(*overlay, {});
  frame(*overlay, {});
  EXPECT_FALSE(overlay->owns_pointer());
}

TEST(TouchOverlayTest, AFingerWhoseControlGoesAwayIsNoClick) {
  auto overlay = make_overlay();
  frame(*overlay, {at(1, 900, 400)});
  std::vector<genie::touch_point> touches{at(1, 900, 400)};
  overlay->update(touches); // not drawn in between: a panel opened
  EXPECT_FALSE(overlay->any_held());
  EXPECT_TRUE(overlay->owns_pointer());
}

TEST(TouchOverlayTest, AFrameWithoutTheViewReleasesEverything) {
  auto overlay = make_overlay();
  frame(*overlay, {at(1, 900, 400)});
  std::vector<genie::touch_point> touches{at(1, 900, 400)};
  overlay->update(touches); // not drawn in between
  EXPECT_FALSE(overlay->any_held());
  EXPECT_EQ(frame(*overlay, {at(1, 900, 400)}).size(), 1u); // and does not press again by itself
}

TEST(TouchOverlayTest, HiddenControlsCannotBeTouched) {
  auto overlay = make_overlay();
  for (size_t i = 0; i < overlay->controls().size(); ++i)
    overlay->set_shown(i, false);
  EXPECT_EQ(frame(*overlay, {at(1, 900, 400)}).size(), 1u);
}

TEST(TouchOverlayTest, TheConfigurationTurnsItOn) {
  const auto controls = extensions::from_json(std::string(R"({"controls": )") + kSettings + "}");
  genie::config::load_layers({controls});
  EXPECT_FALSE(genie::touch_overlay::from_config());
  const auto touch = extensions::from_json(R"({"controls": {"overlay": true, "opacity": 1, "buttons": {"jump": null}}})");
  genie::config::load_layers({controls, touch});
  const auto overlay = genie::touch_overlay::from_config();
  ASSERT_TRUE(overlay);
  EXPECT_FLOAT_EQ(overlay->opacity(), 1.0f);
  EXPECT_EQ(overlay->controls().size(), 2u); // a platform can take one away
  genie::config::load_layers({touch});
  EXPECT_FALSE(genie::touch_overlay::from_config()); // nothing to show
}

TEST(TouchOverlayTest, DrivesInputActionsBesideTheirBindings) {
  genie::register_engine_classes();
  auto input = genie::input_manager::instantiate(genie::event_manager::instantiate(), std::filesystem::temp_directory_path());
  for (auto& map : genie::parse_action_maps_json(R"({"action_maps": [{"name": "Player", "actions": [
        {"name": "Move", "kind": "axis2d", "bindings": [{"device": "keyboard", "control": "d", "axis_role": "positive_x"}]},
        {"name": "Turn", "kind": "axis1d", "bindings": [{"device": "keyboard", "control": "e", "axis_role": "positive"}]},
        {"name": "Jump", "kind": "button", "bindings": [{"device": "keyboard", "control": "space"}]},
        {"name": "Fire", "kind": "button", "bindings": [{"device": "touch", "control": "touch0_down"}]}]}]})"))
    input->add_action_map(map);
  auto overlay = make_overlay();
  input->set_touch_overlay(overlay);
  EXPECT_FALSE(input->has_enabled_action("Player/Jump"));
  input->enable_action_map("Player");
  input->debug_tick();
  EXPECT_TRUE(input->has_enabled_action("Player/Jump"));
  EXPECT_TRUE(input->has_enabled_action("Jump"));
  EXPECT_FALSE(input->has_enabled_action("Menu/Jump"));

  auto tick = [&](std::vector<genie::touch_point> touches) {
    show(*overlay);
    input->debug_inject_touch_points(touches);
    input->debug_tick();
  };
  tick({at(1, 200, 350), at(2, 900, 400)});
  EXPECT_NEAR(input->action_value2d("Move").x, 0.5f, 1e-4f);
  EXPECT_TRUE(input->action_pressed("Jump"));
  EXPECT_FALSE(input->action_pressed("Fire")); // those fingers are the overlay's
  EXPECT_EQ(input->last_device(), genie::input_device::touch);
  tick({at(3, 900, 100)});
  EXPECT_FLOAT_EQ(input->action_value("Turn"), -1.0f);
  EXPECT_FALSE(input->action_pressed("Jump"));
  tick({at(4, 500, 250)});
  EXPECT_TRUE(input->action_pressed("Fire"));
  input->debug_set_key_down("space"_key, true); // the keyboard still works
  tick({});
  EXPECT_TRUE(input->action_pressed("Jump"));
  input->debug_set_key_down("space"_key, false);

  input->set_touch_controls_visible(false);
  tick({at(5, 900, 400)});
  EXPECT_FALSE(input->action_pressed("Jump"));
}

// ── The controls of the game's UI (more in game_ui/tests/test_ui_touch.cpp) ──

namespace {

genie::touch_target ui_button(uint32_t id, float x, float y, float size, const std::string& action) {
  genie::touch_target t;
  t.id = id;
  t.area = {{x - size / 2, y - size / 2}, {x + size / 2, y + size / 2}};
  t.action = action;
  return t;
}

} // namespace

TEST(TouchOverlayTest, AFingerTakesTheFrontTargetUnderItElseTheClosestBesideIt) {
  genie::touch_overlay overlay{dynamic{}};
  const auto press = [&](std::vector<genie::touch_target> targets, float x, float y) {
    overlay.set_targets({}, {1000.0f, 500.0f});
    std::vector<genie::touch_point> none;
    overlay.update(none);
    overlay.set_targets(std::move(targets), {1000.0f, 500.0f});
    std::vector<genie::touch_point> touches{at(1, x, y)};
    overlay.update(touches);
    return touches.empty();
  };
  const auto a = ui_button(1, 100, 100, 100, "A"), b = ui_button(2, 140, 100, 100, "B");
  EXPECT_TRUE(press({a, b}, 120, 100));
  EXPECT_TRUE(overlay.held_target(2));
  EXPECT_FALSE(overlay.held_target(1));
  EXPECT_FALSE(press({a, ui_button(3, 100, 100, 50, "")}, 100, 100)) << "covered";
  EXPECT_TRUE(press({a}, 45, 100)) << "just beside it";
  EXPECT_FALSE(press({a}, 30, 100));
}

TEST(TouchOverlayTest, InjectedFingersAreFingers) {
  genie::register_engine_classes();
  auto input = genie::input_manager::instantiate(genie::event_manager::instantiate(), std::filesystem::temp_directory_path());
  for (auto& map : genie::parse_action_maps_json(R"({"action_maps": [{"name": "Player", "actions": [
        {"name": "Jump", "kind": "button", "bindings": [{"device": "keyboard", "control": "space"}]},
        {"name": "Click", "kind": "button", "bindings": [{"device": "mouse", "control": "mouse_left"}]},
        {"name": "Fire", "kind": "button", "bindings": [{"device": "touch", "control": "touch0_down"}]}]}]})"))
    input->add_action_map(map);
  input->enable_action_map("Player");
  auto overlay = make_overlay();
  input->set_touch_overlay(overlay);
  auto injector = std::make_shared<genie::input_injector>();
  input->set_injector(injector);
  const auto finger = [&](int number, bool down, float x = 0.0f, float y = 0.0f) {
    genie::injected_step s;
    s.what = genie::injected_step::kind::touch;
    s.ms = number;
    s.down = down;
    s.x = x;
    s.y = y;
    injector->submit({s});
    injector->next_frame(); // the end of the submission before
    show(*overlay);
    input->tick();
  };
  finger(0, true, 0.9f, 0.8f);
  EXPECT_TRUE(input->action_pressed("Jump"));
  EXPECT_FALSE(input->action_pressed("Click"));
  finger(3, true, 0.5f, 0.2f);
  EXPECT_TRUE(input->action_pressed("Fire"));
  EXPECT_TRUE(input->action_pressed("Click"));
  EXPECT_TRUE(injector->busy());
  finger(0, false);
  EXPECT_FALSE(input->action_pressed("Jump"));
  EXPECT_TRUE(input->action_pressed("Fire"));
}
