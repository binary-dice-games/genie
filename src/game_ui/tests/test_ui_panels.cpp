// MIT License © 2026 Binary Dice Games
//
// ui_manager panels, focus and navigation (spec/44_game_ui/DESIGN.md
// sections 5.5, 5.6).
#include <gtest/gtest.h>

#include "src/game_ui/tests/ui_test_refs.hpp"

#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

/// An 800 x 600 view at zoom 2 over a ConstantLayerUnits canvas (400 x 300
/// units, origin at the centre, y down). Panels:
///  - "Main" (open on start): a 3 x 3 grid of buttons "B<row><col>",
///    100 x 60 units apart, B11 at the centre;
///  - "Options": buttons "O1" (above) and "O2" (below), default focus O2;
///  - "Dialog": modal popup (hide_below off) with button "Yes".
class UiPanelsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["screen_space"_key] = true;
    sc->add_layer("UI"_key, as_ptr(lyr));
    canvas = make("Canvas");
    auto cc = dynamic::instantiate<ui_canvas_component>("genie"_key, "UiCanvasComponent"_key);
    (*cc)["scale_mode"_key] = "ConstantLayerUnits"_key;
    canvas->set_component("UiCanvasComponent"_key, as_ptr(cc));
    lyr->add_object("Canvas"_key, as_ptr(canvas));

    main = add_panel("Main");
    (*panel(main))["open_on_start"_key] = true;
    for (int row = 0; row < 3; ++row)
      for (int col = 0; col < 3; ++col)
        add_button(*main, "B" + std::to_string(row) + std::to_string(col),
                   {(col - 1) * 100.0f, (row - 1) * 60.0f});
    options = add_panel("Options");
    add_button(*options, "O1", {0.0f, -40.0f});
    add_button(*options, "O2", {0.0f, 40.0f});
    test::link(*sc, *panel(options), "default_focus", "O2");
    dialog = add_panel("Dialog");
    (*panel(dialog))["modal"_key] = true;
    (*panel(dialog))["hide_below"_key] = false;
    add_button(*dialog, "Yes", {0.0f, 100.0f}, {60.0f, 20.0f});

    events = event_manager::instantiate();
    for (const char* channel : {"ui_panel_opened", "ui_panel_closed", "ui_click"}) {
      events->subscribe(bdg::bison::key_t{channel}, [this, channel](const event& e) {
        log.push_back(std::string{channel} + ":" + names[e.source_id.id]);
      });
    }
    mgr = ui_manager::instantiate();
    mgr->set_event_manager(events);
    frame();
  }

  std::shared_ptr<object> make(const std::string& name) {
    auto obj = object::create(name);
    obj->set_component("PoseComponent"_key,
        as_ptr(dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)));
    names[obj->id().id] = name;
    (*obj)["sibling_order"_key] = next_order++; // tree order = creation order
    return obj;
  }

  std::shared_ptr<object> add_panel(const std::string& name) {
    auto obj = make(name);
    auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets({-200.0f, -150.0f}, {200.0f, 150.0f});
    obj->set_component("UiRectComponent"_key, as_ptr(rc));
    obj->set_component("UiPanelComponent"_key,
        as_ptr(dynamic::instantiate<ui_panel_component>("genie"_key, "UiPanelComponent"_key)));
    auto mc = dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key);
    obj->set_component("SpriteComponent"_key, as_ptr(mc));
    canvas->add_child(bdg::bison::key_t{name}, as_ptr(obj));
    return obj;
  }

  /// Destroys a panel as the script runtime does.
  void remove_panel(const std::string& name, object& panel) {
    sc->for_each_layer_ordered([&](bdg::bison::key_t, layer& lyr) { lyr.remove_subtree(panel); });
    remove_collection_entry(*canvas, "children"_key, bdg::bison::key_t{name});
    sc->unindex_subtree(panel);
  }

  std::shared_ptr<object> add_button(object& parent, const std::string& name, vec2 centre,
                                     vec2 size = {60.0f, 30.0f}) {
    auto obj = make(name);
    auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets(centre - size * 0.5f, centre + size * 0.5f);
    obj->set_component("UiRectComponent"_key, as_ptr(rc));
    obj->set_component("UiButtonComponent"_key,
        as_ptr(dynamic::instantiate<ui_button_component>("genie"_key, "UiButtonComponent"_key)));
    auto mc = dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key);
    obj->set_component("SpriteComponent"_key, as_ptr(mc));
    parent.add_child(bdg::bison::key_t{name}, as_ptr(obj));
    objects[name] = obj.get();
    return obj;
  }

  static ui_panel_component* panel(const std::shared_ptr<object>& obj) {
    return dynamic_cast<ui_panel_component*>(obj->find_component("UiPanelComponent"_key));
  }
  ui_button_component* button(const std::string& name) {
    return dynamic_cast<ui_button_component*>(objects.at(name)->find_component("UiButtonComponent"_key));
  }

  /// One frame as the renderer runs it: layout, then input.
  bool frame(const ui_nav_input& nav = {}, float dt = 1.0f / 60.0f, ui_pointer pointer = {}) {
    mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
    const bool consumed = mgr->process_input(*sc, base, pointer, dt, nav);
    events->dispatch();
    return consumed;
  }

  /// Press and release @p dir (two frames).
  void press(vec2 dir) {
    ui_nav_input nav;
    nav.navigate = dir;
    frame(nav);
    frame();
  }

  std::string focused() const {
    auto it = names.find(mgr->focused_id());
    return it == names.end() ? std::string{} : it->second;
  }

  void focus(const std::string& name) {
    mgr->set_focus(*sc, objects.at(name), true);
    frame();
  }

  const vec2 kUp{0.0f, -1.0f}, kDown{0.0f, 1.0f}, kLeft{-1.0f, 0.0f}, kRight{1.0f, 0.0f};
  view_2d base{{0.0f, 0.0f}, 2.0f, {800.0f, 600.0f}, {}};
  scene_ptr sc;
  std::shared_ptr<object> canvas, main, options, dialog;
  std::map<std::string, object*> objects;
  std::map<std::uint32_t, std::string> names;
  std::shared_ptr<event_manager> events;
  ui_manager_ptr mgr;
  std::vector<std::string> log;
  int32_t next_order = 0;
};

} // namespace

// ── Panel stack ─────────────────────────────────────────────────────────────

TEST_F(UiPanelsTest, OnlyOpenOnStartPanelsAreShown) {
  EXPECT_TRUE(main->visible());
  EXPECT_TRUE(panel(main)->is_open());
  EXPECT_FALSE(options->visible());
  EXPECT_FALSE(dialog->visible());
  EXPECT_EQ(mgr->panel_stack(*sc, *canvas), (std::vector<std::uint32_t>{main->id().id}));
  EXPECT_EQ(focused(), "B00") << "the first interactable has (hidden) focus";
  EXPECT_FALSE(mgr->focus_visible());
}

TEST_F(UiPanelsTest, OpenAndBackRestoreThePreviousPanelAndItsFocus) {
  press(kRight); // shows the focus on B00
  EXPECT_TRUE(mgr->focus_visible());
  EXPECT_EQ(focused(), "B00");
  press(kRight);
  EXPECT_EQ(focused(), "B01");
  EXPECT_EQ(button("B01")->state(), ui_state::selected);

  ASSERT_TRUE(mgr->open_panel(*sc, *options));
  frame();
  EXPECT_FALSE(main->visible()) << "hide_below";
  EXPECT_TRUE(options->visible());
  EXPECT_EQ(focused(), "O2") << "default_focus";

  ASSERT_TRUE(mgr->back(*sc));
  frame();
  EXPECT_FALSE(options->visible());
  EXPECT_FALSE(panel(options)->is_open());
  EXPECT_TRUE(main->visible());
  EXPECT_EQ(focused(), "B01") << "remember_focus";
  EXPECT_EQ(log, (std::vector<std::string>{"ui_panel_opened:Options", "ui_panel_closed:Options"}));
}

TEST_F(UiPanelsTest, OpeningAPanelInTheStackPopsBackToIt) {
  mgr->open_panel(*sc, *options);
  mgr->open_panel(*sc, *dialog);
  frame();
  EXPECT_TRUE(options->visible()) << "the dialog does not hide the panel below";
  EXPECT_EQ(mgr->panel_stack(*sc, *canvas).size(), 3U);
  mgr->open_panel(*sc, *options);
  frame();
  EXPECT_EQ(mgr->panel_stack(*sc, *canvas), (std::vector<std::uint32_t>{main->id().id, options->id().id}));
  EXPECT_FALSE(dialog->visible());
}

TEST_F(UiPanelsTest, ScriptRequestsOpenAndClose) {
  panel(options)->request_open();
  frame();
  EXPECT_TRUE(panel(options)->is_open());
  panel(options)->request_close();
  frame();
  EXPECT_FALSE(panel(options)->is_open());
}

// ── Modal ───────────────────────────────────────────────────────────────────

TEST_F(UiPanelsTest, ModalBlocksPointerAndNavigationBelow) {
  mgr->open_panel(*sc, *dialog);
  frame();
  EXPECT_EQ(focused(), "Yes") << "focus moves into the modal";
  press(kLeft);
  press(kUp);
  EXPECT_EQ(focused(), "Yes") << "focus cannot leave the modal";

  // Screen (400, 300) is canvas (0, 0): B11, below the dialog.
  const vec2 over_b11{400.0f, 300.0f};
  EXPECT_TRUE(frame({}, 0.016f, ui_pointer{true, over_b11, false})) << "the modal takes the pointer";
  frame({}, 0.016f, ui_pointer{true, over_b11, true});
  frame({}, 0.016f, ui_pointer{true, over_b11, false});
  EXPECT_EQ(button("B11")->state(), ui_state::normal);
  EXPECT_TRUE(std::find(log.begin(), log.end(), "ui_click:B11") == log.end());

  mgr->back(*sc);
  frame({}, 0.016f, ui_pointer{true, over_b11, true});
  frame({}, 0.016f, ui_pointer{true, over_b11, false});
  EXPECT_FALSE(std::find(log.begin(), log.end(), "ui_click:B11") == log.end()) << "unblocked after closing";
}

TEST_F(UiPanelsTest, HoveredWidgetGoesBackToNormalWhenItLeavesTheInput) {
  std::vector<std::string> states;
  events->subscribe("ui_state_changed"_key, [&](const event& e) {
    states.push_back(names[e.source_id.id] + ":" + e.params->get_as<std::string>("state"_key));
  });
  const ui_pointer over_b11{true, {400.0f, 300.0f}, false};
  frame({}, 0.016f, over_b11);
  ASSERT_EQ(button("B11")->state(), ui_state::hover);

  mgr->open_panel(*sc, *dialog); // covered by a modal panel
  frame({}, 0.016f, over_b11);
  EXPECT_EQ(button("B11")->state(), ui_state::normal);
  mgr->back(*sc);
  frame({}, 0.016f, over_b11);
  EXPECT_EQ(button("B11")->state(), ui_state::hover);

  mgr->open_panel(*sc, *options); // hidden with its panel
  frame({}, 0.016f, over_b11);
  EXPECT_FALSE(main->visible());
  EXPECT_EQ(button("B11")->state(), ui_state::normal);
  frame({}, 0.016f, over_b11);
  EXPECT_EQ(states, (std::vector<std::string>{"B11:Hover", "B11:Normal", "B11:Hover", "B11:Normal"})) << "told once";
}

// ── Navigation ──────────────────────────────────────────────────────────────

TEST_F(UiPanelsTest, AutomaticNavigationMovesThroughTheGrid) {
  focus("B11");
  press(kUp);
  EXPECT_EQ(focused(), "B01");
  press(kDown);
  press(kDown);
  EXPECT_EQ(focused(), "B21");
  press(kLeft);
  EXPECT_EQ(focused(), "B20");
  press(kLeft);
  EXPECT_EQ(focused(), "B20") << "nothing further left";
  press(kRight);
  press(kRight);
  EXPECT_EQ(focused(), "B22");
}

TEST_F(UiPanelsTest, ExplicitNavigationOverridesAutomatic) {
  test::link(*sc, *button("B00"), "nav_right", "../B22");
  (*button("B22"))["nav_mode"_key] = "Explicit"_key;
  focus("B00");
  press(kRight);
  EXPECT_EQ(focused(), "B22");
  press(kLeft);
  EXPECT_EQ(focused(), "B22") << "Explicit without nav_left: no move";
  (*button("B22"))["nav_mode"_key] = "Horizontal"_key;
  press(kUp);
  EXPECT_EQ(focused(), "B22") << "Horizontal: no automatic up";
  press(kLeft);
  EXPECT_EQ(focused(), "B21");
}

TEST_F(UiPanelsTest, HiddenDisabledAndUnfocusableWidgetsAreSkipped) {
  (*objects.at("B01"))["visible"_key] = false;
  focus("B00");
  press(kRight);
  EXPECT_EQ(focused(), "B02") << "hidden B01 skipped";
  (*objects.at("B01"))["visible"_key] = true;
  (*button("B01"))["interactable"_key] = false;
  press(kLeft);
  EXPECT_EQ(focused(), "B00") << "disabled B01 skipped";
  (*button("B10"))["nav_mode"_key] = "None"_key;
  press(kDown);
  EXPECT_EQ(focused(), "B20") << "nav_mode None skipped";
}

TEST_F(UiPanelsTest, TabSubmitAndCancel) {
  focus("B11");
  ui_nav_input tab;
  tab.focus_next = true;
  frame(tab);
  frame();
  EXPECT_EQ(focused(), "B12") << "Tab: next in tree order";
  ui_nav_input submit;
  submit.submit = true;
  frame(submit);
  frame(submit); // held: one click
  frame();
  EXPECT_EQ(std::count(log.begin(), log.end(), "ui_click:B12"), 1);

  mgr->open_panel(*sc, *options);
  frame();
  ui_nav_input cancel;
  cancel.cancel = true;
  (*panel(options))["close_on_back"_key] = false;
  frame(cancel);
  frame();
  EXPECT_TRUE(panel(options)->is_open()) << "close_on_back off";
  (*panel(options))["close_on_back"_key] = true;
  frame(cancel);
  frame();
  EXPECT_FALSE(panel(options)->is_open());
}

TEST_F(UiPanelsTest, ThePressThatOpensAPanelDoesNotCloseIt) {
  ui_nav_input cancel;
  cancel.cancel = true;
  mgr->request_panel(options->id().id, true); // a script, on the same key
  frame(cancel);
  frame(cancel); // held
  EXPECT_TRUE(panel(options)->is_open());
  frame();
  frame(cancel);
  frame();
  EXPECT_FALSE(panel(options)->is_open()) << "the next press closes it";
}

TEST_F(UiPanelsTest, PointerUseHidesTheFocusHighlight) {
  focus("B11");
  EXPECT_EQ(button("B11")->state(), ui_state::selected);
  frame({}, 0.016f, ui_pointer{true, {10.0f, 10.0f}, false});
  frame({}, 0.016f, ui_pointer{true, {20.0f, 10.0f}, false});
  EXPECT_FALSE(mgr->focus_visible());
  EXPECT_EQ(button("B11")->state(), ui_state::normal);
  EXPECT_EQ(focused(), "B11") << "the focus is remembered";
  press(kRight);
  EXPECT_EQ(focused(), "B11") << "the first press only shows it again";
  EXPECT_EQ(button("B11")->state(), ui_state::selected);
}

TEST_F(UiPanelsTest, NonNavigableCanvasTakesNoFocus) {
  (*canvas->find_component("UiCanvasComponent"_key))["navigation"_key] = false;
  mgr->set_focus(*sc, nullptr);
  frame();
  press(kRight);
  EXPECT_EQ(mgr->focused_id(), 0U);
}

// ── Transitions and pause ───────────────────────────────────────────────────

TEST_F(UiPanelsTest, PauseGamePanelsFreezeGameTimeAndTransitionsRunUnscaled) {
  auto time = std::make_shared<game_time>();
  mgr->set_game_time(time);
  (*panel(options))["pause_game"_key] = true;
  (*panel(options))["transition"_key] = "Fade"_key;
  (*panel(options))["transition_time"_key] = 0.2f;
  auto* o1 = dynamic_cast<sprite_component*>(objects.at("O1")->find_component("SpriteComponent"_key));

  mgr->open_panel(*sc, *options);
  EXPECT_EQ(time->scale(), 0.0f);
  EXPECT_NEAR(o1->color().a, 0.0f, 1e-4f) << "starts transparent";
  frame({}, 0.1f);
  EXPECT_GT(o1->color().a, 0.1f);
  EXPECT_LT(o1->color().a, 0.9f);
  frame({}, 0.1f);
  EXPECT_NEAR(o1->color().a, 1.0f, 1e-4f) << "done after 0.2 s of unscaled time";

  mgr->back(*sc);
  EXPECT_EQ(time->scale(), 1.0f) << "the scale comes back";
  frame({}, 0.1f);
  EXPECT_TRUE(options->visible()) << "still fading out";
  frame({}, 0.1f);
  EXPECT_FALSE(options->visible());
  EXPECT_NEAR(o1->color().a, 1.0f, 1e-4f) << "colours restored";
}

TEST_F(UiPanelsTest, SlideAndScaleTransitionsMoveAndScaleThePanel) {
  (*panel(options))["transition"_key] = "SlideLeft"_key;
  (*panel(options))["transition_time"_key] = 0.2f;
  mgr->open_panel(*sc, *options);
  frame({}, 0.0f);
  auto x_of = [](object& o) {
    return read_vec2_or(o.find_component("PoseComponent"_key)->findField("position"_key), {0.0f, 0.0f}).x;
  };
  EXPECT_NEAR(x_of(*options), 400.0f, 1e-3f) << "starts one canvas width to the right";
  frame({}, 0.2f);
  frame({}, 0.0f);
  EXPECT_NEAR(x_of(*options), 0.0f, 1e-3f);

  (*panel(dialog))["transition"_key] = "Scale"_key;
  (*panel(dialog))["transition_time"_key] = 0.2f;
  mgr->open_panel(*sc, *dialog);
  auto* pose = dialog->find_component("PoseComponent"_key);
  EXPECT_LT(read_vec2_or(pose->findField("scale"_key), {1.0f, 1.0f}).x, 0.01f);
  frame({}, 0.2f);
  EXPECT_NEAR(read_vec2_or(pose->findField("scale"_key), {1.0f, 1.0f}).x, 1.0f, 1e-4f);
}

TEST_F(UiPanelsTest, ASlidPanelsMeshesAreCulledAtTheirFinalPlace) {
  (*panel(options))["transition"_key] = "SlideDown"_key;
  (*panel(options))["transition_time"_key] = 0.2f;
  layer* lyr = nullptr;
  sc->for_each_layer_ordered([&](bdg::bison::key_t, layer& l) { lyr = &l; });
  ASSERT_NE(lyr, nullptr);
  // O1's final place: centred at (0, -40), 60 x 30.
  auto culled_in = [&](const std::string& name) {
    for (const auto& cell : lyr->query(rect{{-20.0f, -50.0f}, {20.0f, -30.0f}}))
      if (cell.obj == objects.at(name))
        return true;
    return false;
  };
  mgr->open_panel(*sc, *options);
  for (int i = 0; i < 20; ++i) {
    frame({}, 0.02f);
    lyr->query(rect{{-400.0f, -300.0f}, {400.0f, 300.0f}}); // the renderer's cull
  }
  EXPECT_TRUE(culled_in("O1")) << "the button's mesh is indexed where it ended up";
}

TEST_F(UiPanelsTest, ScriptRequestsApplyOnTheNextPass) {
  mgr->request_focus(objects.at("B12")->id().id);
  mgr->request_panel(dialog->id().id, true);
  EXPECT_EQ(mgr->top_panel(), main->id().id);
  frame();
  EXPECT_EQ(mgr->top_panel(), dialog->id().id);
  EXPECT_EQ(focused(), "Yes") << "the dialog's default focus wins over the earlier request";
  mgr->request_back();
  frame();
  mgr->request_focus(objects.at("B12")->id().id);
  frame();
  EXPECT_EQ(focused(), "B12");
  EXPECT_TRUE(mgr->focus_visible());
  mgr->request_panel(main->id().id, false);
  frame();
  EXPECT_EQ(mgr->top_panel(), 0U);
}

// ── Released state (spec/69_memory_management) ──────────────────────────────

TEST_F(UiPanelsTest, DestroyedObjectsLeaveNoState) {
  (*panel(options))["transition"_key] = "SlideLeft"_key;
  for (int i = 0; i < 3; ++i)
    frame();
  std::size_t before = 0;
  for (int i = 0; i < 20; ++i) {
    auto obj = add_panel("Temp");
    add_button(*obj, "T1", {0.0f, 0.0f});
    frame();
    mgr->open_panel(*sc, *obj);
    frame();
    remove_panel("Temp", *obj);
    objects.erase("T1");
    obj.reset();
    frame();
    frame();
    if (i == 0) // "Main" remembers its focus from now on
      before = mgr->debug_state_count();
  }
  EXPECT_LE(mgr->debug_state_count(), before);
}

TEST_F(UiPanelsTest, UnloadedSceneReleasesItsStateAndItsPause) {
  auto time = std::make_shared<game_time>();
  mgr->set_game_time(time);
  (*panel(options))["pause_game"_key] = true;
  mgr->open_panel(*sc, *options);
  frame();
  ASSERT_FLOAT_EQ(time->scale(), 0.0f);
  mgr->release_unloaded_scenes({sc->serial()});
  EXPECT_FLOAT_EQ(time->scale(), 0.0f) << "a loaded scene keeps its panels";
  EXPECT_EQ(mgr->panel_stack(*sc, *canvas).size(), 2U);
  mgr->release_unloaded_scenes({});
  EXPECT_EQ(mgr->debug_state_count(), 0U);
  EXPECT_FLOAT_EQ(time->scale(), 1.0f);
}

TEST_F(UiPanelsTest, DestroyingAnOpenPanelResumesTheGame) {
  auto time = std::make_shared<game_time>();
  mgr->set_game_time(time);
  auto pause = add_panel("Pause");
  (*panel(pause))["pause_game"_key] = true;
  mgr->open_panel(*sc, *pause);
  frame();
  ASSERT_FLOAT_EQ(time->scale(), 0.0f);
  remove_panel("Pause", *pause);
  pause.reset();
  frame();
  EXPECT_FLOAT_EQ(time->scale(), 1.0f);
}

TEST_F(UiPanelsTest, ScenesHaveDistinctSerials) {
  auto other = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  EXPECT_NE(other->serial(), sc->serial());
}
