// MIT License © 2026 Binary Dice Games
//
// The game UI's touch controls (spec/44_game_ui/DESIGN.md section 6.15): when
// they show, which fingers they take, what the input actions get and what the
// player sees.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/game_ui/ui_touch_controls.hpp"
#include "src/input/input_config.hpp"
#include "src/input/input_manager.hpp"
#include "src/math/view_2d.hpp"
#include "src/platform/platform.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

constexpr const char* kActions = R"({"action_maps": [{"name": "Player", "actions": [
  {"name": "Move", "kind": "axis2d", "bindings": [{"device": "keyboard", "control": "d", "axis_role": "positive_x"}]},
  {"name": "Turn", "kind": "axis1d", "bindings": [{"device": "keyboard", "control": "e", "axis_role": "positive"}]},
  {"name": "Jump", "kind": "button", "bindings": [{"device": "keyboard", "control": "space"}]},
  {"name": "Fire", "kind": "button", "bindings": [{"device": "touch", "control": "touch0_down"}]}]}]})";

/// A game view of 800 x 600 in a window of 1000 x 800, 100 to the right and
/// 50 down, at zoom 2: canvas (0, 0) is window (500, 350). On the canvas, in
/// units: a stick of 100 x 100 at (-120, 50) with a base of 80 and a knob, and
/// a button of 40 x 40 at (120, 50).
class UiTouchTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    platform::info phone;
    phone.touch = true;
    platform::set_current(phone);

    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["screen_space"_key] = true;
    sc->add_layer("UI"_key, dynamic_ptr{lyr});
    canvas = object::create("Canvas");
    add(*canvas, "PoseComponent");
    add(*canvas, "UiCanvasComponent")["scale_mode"_key] = "ConstantLayerUnits"_key;
    lyr->add_object("Canvas"_key, dynamic_ptr{canvas});

    group = element(*canvas, "Controls", 0, 0, 400, 300);
    add(*group, "UiTouchControlsComponent");
    stick_obj = element(*group, "Stick", -120, 50, 100, 100);
    base = element(*stick_obj, "Base", 0, 0, 80, 80);
    knob = element(*base, "Knob", 0, 0, 30, 30);
    add(*stick_obj, "UiTouchStickComponent");
    stick()["action"_key] = std::string{"Player/Move"};
    stick()["base"_key] = base->id();
    stick()["knob"_key] = knob->id();
    stick()["travel"_key] = 1.0f; // full tilt 40 units, so 80 pixels, away
    button_obj = element(*group, "Button", 120, 50, 40, 40);
    add(*button_obj, "UiTouchButtonComponent");
    button()["action"_key] = std::string{"Jump"};

    events = event_manager::instantiate();
    input = input_manager::instantiate(events, std::filesystem::temp_directory_path());
    for (auto& map : parse_action_maps_json(kActions))
      input->add_action_map(map);
    input->enable_action_map("Player");
    input->debug_tick();
    mgr = ui_manager::instantiate();
    mgr->set_event_manager(events);
    mgr->set_input_manager(input);
    mgr->set_running(true);
    mgr->set_window({{0.0f, 0.0f}, {1000.0f, 800.0f}});
    frame({});
  }

  void TearDown() override {
    platform::set_current(platform::detect());
  }

  dynamic& add(object& obj, const char* cls) {
    const bdg::bison::key_t k{cls};
    obj.set_component(k, dynamic::create_instance("genie"_key, k));
    return *obj.find_component(k);
  }

  std::shared_ptr<object> element(object& parent, const std::string& name, float x, float y, float w, float h) {
    auto obj = object::create(name);
    add(*obj, "PoseComponent");
    static_cast<ui_rect_component&>(add(*obj, "UiRectComponent"))
        .set_offsets({x - w / 2, y - h / 2}, {x + w / 2, y + h / 2});
    (*obj)["sibling_order"_key] = order++;
    parent.add_child(bdg::bison::key_t{name}, dynamic_ptr{obj});
    return obj;
  }

  ui_touch_stick_component& stick() {
    return static_cast<ui_touch_stick_component&>(*stick_obj->find_component("UiTouchStickComponent"_key));
  }
  ui_touch_button_component& button() {
    return static_cast<ui_touch_button_component&>(*button_obj->find_component("UiTouchButtonComponent"_key));
  }

  /// A finger at the canvas position (@p x, @p y).
  static touch_point at(uint64_t id, float x, float y) {
    return {id, (500.0f + x * 2.0f) / 1000.0f, (350.0f + y * 2.0f) / 800.0f};
  }

  /// One frame as the engine runs it: input, layout, the UI's input.
  void frame(std::vector<touch_point> touches) {
    input->debug_inject_touch_points(touches);
    input->debug_tick();
    draw();
  }
  void draw() {
    mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
    mgr->process_input(*sc, view, ui_pointer{}, 1.0f / 60.0f);
    events->dispatch();
  }

  vec2 centre(object& obj) {
    return obj.world_transform().apply({0.0f, 0.0f});
  }

  view_2d view{{0.0f, 0.0f}, 2.0f, {800.0f, 600.0f}, {100.0f, 50.0f}};
  int32_t order = 0;
  scene_ptr sc;
  std::shared_ptr<layer> lyr;
  std::shared_ptr<object> canvas, group, stick_obj, base, knob, button_obj;
  std::shared_ptr<event_manager> events;
  std::shared_ptr<input_manager> input;
  ui_manager_ptr mgr;
};

} // namespace

// ── Fingers and actions ─────────────────────────────────────────────────────

TEST_F(UiTouchTest, AStickAndAButtonAreHeldByTwoFingersAtOnce) {
  frame({at(1, -100, 50), at(2, 120, 50)});
  EXPECT_NEAR(input->action_value2d("Move").x, 0.5f, 1e-3f);
  EXPECT_NEAR(input->action_value2d("Move").y, 0.0f, 1e-3f);
  EXPECT_TRUE(input->action_pressed("Jump"));
  EXPECT_FALSE(input->action_pressed("Fire")) << "those fingers are not the game's";
  EXPECT_EQ(stick().state(), ui_state::pressed);
  EXPECT_EQ(button().state(), ui_state::pressed);

  frame({at(1, -120, 250)}); // far below: full tilt, and only the stick is held
  EXPECT_NEAR(input->action_value2d("Move").y, 1.0f, 1e-3f);
  EXPECT_FALSE(input->action_pressed("Jump"));
  EXPECT_EQ(button().state(), ui_state::normal);

  frame({});
  EXPECT_NEAR(input->action_value2d("Move").y, 0.0f, 1e-3f);
  EXPECT_EQ(stick().state(), ui_state::normal);
}

TEST_F(UiTouchTest, AFingerBesideTheControlsIsTheGames) {
  frame({at(1, 0, 0)});
  EXPECT_TRUE(input->action_pressed("Fire"));
  frame({at(1, 120, 50)}); // slides onto the button
  EXPECT_FALSE(input->action_pressed("Jump"));
}

TEST_F(UiTouchTest, AButtonGivesItsValueToAnAxis) {
  button()["action"_key] = std::string{"Player/Turn"};
  button()["value"_key] = -1.0f;
  frame({});
  frame({at(1, 120, 50)});
  EXPECT_FLOAT_EQ(input->action_value("Turn"), -1.0f);
}

TEST_F(UiTouchTest, TheDeadZoneAndTheAxesOfAStick) {
  frame({at(1, -116, 50)}); // a tenth
  EXPECT_FLOAT_EQ(input->action_value2d("Move").x, 0.0f);
  frame({});
  stick()["axes"_key] = "Horizontal"_key;
  frame({});
  frame({at(2, -80, 90)}); // diagonal: all of it goes sideways
  EXPECT_NEAR(input->action_value2d("Move").x, 1.0f, 1e-3f);
  EXPECT_FLOAT_EQ(input->action_value2d("Move").y, 0.0f);
}

TEST_F(UiTouchTest, AWidgetInFrontCoversAControl) {
  auto front = element(*canvas, "Front", 120, 50, 60, 60);
  add(*front, "UiButtonComponent");
  frame({});
  frame({at(1, 120, 50)});
  EXPECT_FALSE(input->action_pressed("Jump"));
  (*front)["visible"_key] = false;
  frame({});
  frame({at(2, 120, 50)});
  EXPECT_TRUE(input->action_pressed("Jump"));
}

TEST_F(UiTouchTest, AnActionThatCannotBeUsedDisablesItsControl) {
  input->disable_action_map("Player");
  input->debug_tick();
  frame({});
  EXPECT_EQ(button().state(), ui_state::disabled);
  frame({at(1, 120, 50)});
  EXPECT_FALSE(input->get_touch_overlay()->any_held());
}

TEST_F(UiTouchTest, AFrameWithoutTheUiReleasesEverything) {
  frame({at(1, 120, 50)});
  input->debug_inject_touch_points({at(1, 120, 50)}); // drawn since: still held
  EXPECT_TRUE(input->get_touch_overlay()->any_held());
  input->debug_inject_touch_points({at(1, 120, 50)}); // not drawn in between
  EXPECT_FALSE(input->get_touch_overlay()->any_held());
}

// ── What shows ──────────────────────────────────────────────────────────────

TEST_F(UiTouchTest, TheKnobFollowsTheFingerAndGoesBack) {
  frame({at(1, -100, 50)});
  frame({at(1, -100, 50)}); // placed by the next layout
  EXPECT_NEAR(centre(*knob).x, -100.0f, 1e-2f);
  EXPECT_NEAR(centre(*base).x, -120.0f, 1e-2f);
  frame({});
  frame({});
  EXPECT_NEAR(centre(*knob).x, -120.0f, 1e-2f);
}

TEST_F(UiTouchTest, AFloatingStickMovesToTheFinger) {
  stick()["floating"_key] = true;
  frame({});
  frame({at(1, -150, 80)});
  EXPECT_FLOAT_EQ(input->action_value2d("Move").x, 0.0f) << "it starts in the middle";
  frame({at(1, -130, 80)});
  EXPECT_NEAR(input->action_value2d("Move").x, 0.5f, 1e-3f);
  frame({at(1, -130, 80)});
  EXPECT_NEAR(centre(*base).x, -150.0f, 1e-2f);
  EXPECT_NEAR(centre(*base).y, 80.0f, 1e-2f);
  EXPECT_NEAR(centre(*knob).x, -130.0f, 1e-2f);
  frame({});
  frame({});
  EXPECT_NEAR(centre(*base).x, -120.0f, 1e-2f);
}

TEST_F(UiTouchTest, TheGroupShowsOnTouchScreensOnly) {
  EXPECT_TRUE(group->visible());
  input->debug_set_axis_value("left_stick_x"_key, 1.0f);
  frame({});
  EXPECT_FALSE(group->visible()) << "a gamepad is in use";
  input->debug_set_axis_value("left_stick_x"_key, 0.0f);
  frame({at(1, 0, 0)});
  EXPECT_TRUE(group->visible());

  platform::set_current({});
  frame({at(1, 0, 0)});
  EXPECT_TRUE(group->visible()) << "a computer whose screen was touched";
  frame({});
  input->debug_set_key_down("a"_key, true);
  frame({});
  EXPECT_FALSE(group->visible()) << "back to the keyboard";
  (*group->find_component("UiTouchControlsComponent"_key))["show"_key] = "Always"_key;
  frame({});
  EXPECT_TRUE(group->visible());
}

TEST_F(UiTouchTest, AnotherPlayersGamepadLeavesTheControlsToTheFinger) {
  const int finger = input->add_player("touch");
  const int pad = input->add_player("gamepad1");
  ASSERT_GT(pad, 0);
  frame({at(1, -120, 50)});
  frame({at(1, -80, 50)});
  ASSERT_GT(input->action_value2d("Move", finger).x, 0.9f);

  input->debug_set_gamepad(1, "button_south", 1.0f);
  for (int i = 0; i < 3; ++i) {
    frame({at(1, -80, 50)});
    EXPECT_TRUE(group->visible());
    EXPECT_GT(input->action_value2d("Move", finger).x, 0.9f) << "the finger keeps the stick";
  }

  input->remove_player(finger);
  input->debug_set_gamepad(1, "button_south", 0.0f);
  frame({});
  input->debug_set_gamepad(1, "button_south", 1.0f);
  frame({});
  draw();
  EXPECT_FALSE(group->visible()) << "without a player of the touch screen the gamepad hides them";
}

TEST_F(UiTouchTest, TheGroupHidesForScriptsAndOpenPanels) {
  input->set_touch_controls_visible(false);
  frame({});
  EXPECT_FALSE(group->visible());
  input->set_touch_controls_visible(true);
  frame({});
  EXPECT_TRUE(group->visible());

  auto panel = element(*canvas, "Panel", 0, 0, 100, 100);
  add(*panel, "UiPanelComponent");
  frame({at(1, 120, 50)});
  EXPECT_TRUE(input->action_pressed("Jump"));
  ASSERT_TRUE(mgr->open_panel(*sc, *panel));
  frame({at(1, 120, 50)});
  frame({at(1, 120, 50)});
  frame({at(1, 120, 50)});
  EXPECT_FALSE(group->visible());
  EXPECT_FALSE(input->action_pressed("Jump")) << "the finger lost the hidden button";
  ASSERT_TRUE(mgr->close_panel(*sc, *panel));
  for (int i = 0; i < 3; ++i)
    frame({});
  EXPECT_TRUE(group->visible());
}

TEST_F(UiTouchTest, TheGroupStaysAsAuthoredWhileTheGameDoesNotRun) {
  platform::set_current({});
  mgr->set_running(false);
  draw();
  EXPECT_TRUE(group->visible());
}

TEST_F(UiTouchTest, ThePointerPassesThroughAndTheFocusSkipsThem) {
  const bool consumed = mgr->process_input(*sc, view, ui_pointer{true, {740.0f, 450.0f}, true}, 0.016f);
  EXPECT_FALSE(consumed);
  EXPECT_EQ(button().state(), ui_state::normal);
  ui_nav_input nav;
  nav.navigate = {1.0f, 0.0f};
  mgr->process_input(*sc, view, ui_pointer{}, 0.016f, nav);
  EXPECT_EQ(mgr->focused_id(), 0u);
}
