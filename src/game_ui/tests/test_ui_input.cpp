// MIT License © 2026 Binary Dice Games
//
// ui_manager input routing and UiButtonComponent (spec/44_game_ui/DESIGN.md
// sections 5.7, 6.1, 6.2).
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <string>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

/// An 800 x 600 game view at zoom 2 over a screen-space layer holding a
/// ConstantLayerUnits canvas (canvas units = layer units; the view is
/// 400 x 300 units, so screen (400, 300) is canvas (0, 0)) with one 100 x 40
/// button at the centre.
class UiInputTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["screen_space"_key] = true;
    sc->add_layer("UI"_key, as_ptr(lyr));
    auto canvas = make("Canvas");
    auto cc = dynamic::instantiate<ui_canvas_component>("genie"_key, "UiCanvasComponent"_key);
    (*cc)["scale_mode"_key] = "ConstantLayerUnits"_key;
    canvas->set_component("UiCanvasComponent"_key, as_ptr(cc));
    lyr->add_object("Canvas"_key, as_ptr(canvas));
    button_obj = make("Button");
    auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets({-50.0f, -20.0f}, {50.0f, 20.0f});
    button_obj->set_component("UiRectComponent"_key, as_ptr(rc));
    auto bc = dynamic::instantiate<ui_button_component>("genie"_key, "UiButtonComponent"_key);
    button = bc.get();
    button_obj->set_component("UiButtonComponent"_key, as_ptr(bc));
    auto mc = dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key);
    mesh = mc.get();
    mesh->set_image("ui.atlas#normal");
    button_obj->set_component("SpriteComponent"_key, as_ptr(mc));
    canvas->add_child("Button"_key, as_ptr(button_obj));
    canvas_obj = canvas;

    events = event_manager::instantiate();
    events->subscribe("ui_click"_key, [this](const event& e) {
      if (e.source_id.id == button_obj->id().id)
        ++clicks;
    });
    events->subscribe("ui_state_changed"_key, [this](const event& e) {
      if (e.params)
        states.push_back(e.params->get_as<std::string>("state"_key, std::string{}));
    });
    mgr = ui_manager::instantiate();
    mgr->set_event_manager(events);
    mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
  }

  std::shared_ptr<object> make(const std::string& name) {
    auto obj = object::create(name);
    obj->set_component("PoseComponent"_key,
        as_ptr(dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)));
    return obj;
  }

  /// One frame of input: the pointer at screen @p at, @p down held.
  bool frame(vec2 at, bool down, float dt = 1.0f / 60.0f) {
    const bool consumed = mgr->process_input(*sc, base, ui_pointer{true, at, down}, dt);
    events->dispatch();
    return consumed;
  }

  const vec2 kOver{400.0f, 300.0f};
  const vec2 kOff{700.0f, 50.0f};
  view_2d base{{0.0f, 0.0f}, 2.0f, {800.0f, 600.0f}, {}};
  scene_ptr sc;
  std::shared_ptr<object> canvas_obj;
  std::shared_ptr<object> button_obj;
  ui_button_component* button = nullptr;
  sprite_component* mesh = nullptr;
  std::shared_ptr<event_manager> events;
  ui_manager_ptr mgr;
  int clicks = 0;
  std::vector<std::string> states;
};

} // namespace

TEST_F(UiInputTest, PressAndReleaseOverTheButtonClicks) {
  EXPECT_TRUE(frame(kOver, false)); // hover
  EXPECT_EQ(button->state(), ui_state::hover);
  EXPECT_TRUE(frame(kOver, true));
  EXPECT_EQ(button->state(), ui_state::pressed);
  EXPECT_EQ(clicks, 0) << "Release mode waits for the release";
  EXPECT_TRUE(frame(kOver, false));
  EXPECT_EQ(clicks, 1);
  EXPECT_EQ(button->state(), ui_state::hover);
  EXPECT_FALSE(frame(kOff, false)) << "the pointer left the UI";
  EXPECT_EQ(button->state(), ui_state::normal);
  EXPECT_EQ(states, (std::vector<std::string>{"Hover", "Pressed", "Hover", "Normal"}));
}

TEST_F(UiInputTest, ReleaseOutsideDoesNotClickButStaysCaptured) {
  frame(kOver, true);
  EXPECT_TRUE(frame(kOff, true)) << "a captured drag is the UI's";
  EXPECT_EQ(button->state(), ui_state::normal) << "dragged off: not shown pressed";
  EXPECT_TRUE(frame(kOff, false)) << "the release is still consumed";
  EXPECT_EQ(clicks, 0);
  EXPECT_FALSE(frame(kOff, false));
}

TEST_F(UiInputTest, PressModeClicksOnPress) {
  (*button)["click_on"_key] = "Press"_key;
  frame(kOver, true);
  EXPECT_EQ(clicks, 1);
  frame(kOver, false);
  EXPECT_EQ(clicks, 1) << "no second click on release";
}

TEST_F(UiInputTest, RepeatClicksAfterTheDelayThenAtTheRate) {
  (*button)["repeat"_key] = true;
  frame(kOver, true, 0.0f);
  for (int i = 0; i < 3; ++i)
    frame(kOver, true, 0.1f); // 0.3 s held
  EXPECT_EQ(clicks, 0);
  frame(kOver, true, 0.1f); // 0.4 s
  EXPECT_EQ(clicks, 1);
  frame(kOver, true, 0.25f); // 0.65 s: 0.5 and 0.6
  EXPECT_EQ(clicks, 3);
  frame(kOver, false, 0.0f);
  EXPECT_EQ(clicks, 3) << "the release adds no click after repeating";
}

TEST_F(UiInputTest, HoldToConfirm) {
  (*button)["hold_time"_key] = 1.0f;
  frame(kOver, true, 0.0f);
  frame(kOver, true, 0.5f);
  EXPECT_NEAR(button->progress(), 0.5f, 1e-5f);
  EXPECT_EQ(clicks, 0);
  frame(kOver, true, 0.6f);
  EXPECT_EQ(clicks, 1);
  frame(kOver, true, 1.0f);
  EXPECT_EQ(clicks, 1) << "one click per hold";
  frame(kOver, false, 0.0f);
  EXPECT_EQ(clicks, 1);
  EXPECT_FLOAT_EQ(button->progress(), 0.0f);
  // Released early: no click.
  frame(kOver, true, 0.0f);
  frame(kOver, true, 0.5f);
  frame(kOver, false, 0.0f);
  EXPECT_EQ(clicks, 1);
}

TEST_F(UiInputTest, SpriteSwapAndDisabled) {
  (*button)["pressed_image"_key] = std::string{"ui.atlas#pressed"};
  (*button)["disabled_image"_key] = std::string{"ui.atlas#disabled"};
  frame(kOver, true);
  EXPECT_EQ(mesh->image(), "ui.atlas#pressed");
  frame(kOver, false);
  EXPECT_EQ(mesh->image(), "ui.atlas#normal") << "empty hover image: the mesh's own image";
  (*button)["interactable"_key] = false;
  EXPECT_TRUE(frame(kOver, true)) << "a disabled button still takes the click";
  frame(kOver, false);
  EXPECT_EQ(clicks, 1);
  EXPECT_EQ(button->state(), ui_state::disabled);
  EXPECT_EQ(mesh->image(), "ui.atlas#disabled");
}

TEST_F(UiInputTest, ColorTintFadesToTheStateColor) {
  (*button)["transition"_key] = "ColorTint"_key;
  (*button)["pressed_color"_key] = std::vector<float>{0.5f, 0.5f, 0.5f, 1.0f};
  (*button)["fade_time"_key] = 0.2f;
  frame(kOver, true, 0.1f);
  EXPECT_NEAR(mesh->color().r, 0.75f, 1e-4f) << "half way";
  frame(kOver, true, 0.2f);
  EXPECT_NEAR(mesh->color().r, 0.5f, 1e-4f);
}

TEST_F(UiInputTest, BlocksInputRectConsumesWithoutBeingInteractable) {
  auto shade = make("Shade");
  auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
  rc->set_anchors({0.0f, 0.0f}, {1.0f, 1.0f});
  rc->set_offsets({0.0f, 0.0f}, {0.0f, 0.0f});
  (*rc)["blocks_input"_key] = true;
  shade->set_component("UiRectComponent"_key, as_ptr(rc));
  (*shade)["sibling_order"_key] = 10; // after the button: on top
  canvas_obj->add_child("Shade"_key, as_ptr(shade));
  mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
  EXPECT_TRUE(frame(kOff, false)) << "anywhere on the shade";
  frame(kOver, true);
  frame(kOver, false);
  EXPECT_EQ(clicks, 0) << "the shade covers the button";
  EXPECT_TRUE(mgr->pointer_over_ui());
}

TEST_F(UiInputTest, ClickFromCodeAndMasks) {
  button->click();
  frame(kOff, false);
  EXPECT_EQ(clicks, 1);
  // A mask that excludes the button's area: the pointer passes through.
  auto mask_parent = make("Window");
  auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
  rc->set_offsets({100.0f, 100.0f}, {150.0f, 140.0f}); // nowhere near the centre
  mask_parent->set_component("UiRectComponent"_key, as_ptr(rc));
  mask_parent->set_component("UiMaskComponent"_key,
      as_ptr(dynamic::instantiate<ui_mask_component>("genie"_key, "UiMaskComponent"_key)));
  auto inner = make("Inner");
  auto irc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
  irc->set_anchors({0.5f, 0.5f}, {0.5f, 0.5f});
  irc->set_offsets({-300.0f, -300.0f}, {300.0f, 300.0f}); // covers the view, but clipped
  (*irc)["blocks_input"_key] = true;
  inner->set_component("UiRectComponent"_key, as_ptr(irc));
  mask_parent->add_child("Inner"_key, as_ptr(inner));
  (*mask_parent)["sibling_order"_key] = 10;
  canvas_obj->add_child("Window"_key, as_ptr(mask_parent));
  mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
  frame(kOver, true);
  frame(kOver, false);
  EXPECT_EQ(clicks, 2) << "the clipped blocker does not cover the button";
}
