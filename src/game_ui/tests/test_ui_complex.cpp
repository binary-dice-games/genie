// MIT License © 2026 Binary Dice Games
//
// Game UI widgets with their own machinery: scroll physics and scroll
// views, dropdowns, the text editing model and text inputs, input prompts
// and tooltips (spec/44_game_ui/DESIGN.md sections 5.7, 6.5, 6.8, 6.10,
// 6.12, 6.13).
#include <gtest/gtest.h>

#include "src/game_ui/tests/ui_test_refs.hpp"

#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_complex_widgets.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_navigation.hpp"
#include "src/game_ui/ui_scroll.hpp"
#include "src/game_ui/ui_text_edit.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/game_ui/ui_path.hpp"
#include "src/game_ui/ui_value_widgets.hpp"
#include "src/game_ui/ui_widget_recipes.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/input/input_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/video_settings.hpp"
#include "src/server/genie_context.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

dynamic_ptr list_of(const std::vector<std::shared_ptr<dynamic>>& entries) {
  auto list = std::make_shared<dynamic>();
  for (std::size_t i = 0; i < entries.size(); ++i)
    (*list)[bdg::bison::key_t{static_cast<std::uint32_t>(i)}] = dynamic_ptr{entries[i]};
  return dynamic_ptr{list};
}

std::shared_ptr<dynamic> option(const std::string& label, const std::string& value) {
  auto d = std::make_shared<dynamic>();
  (*d)["label"_key] = label;
  (*d)["value"_key] = value;
  return d;
}

// ── Pure: scroll physics ────────────────────────────────────────────────────

TEST(UiScrollMath, RangesClampAndNormalize) {
  // A 100-high viewport at [-50, 50] over 300 of content laid out from -50.
  const ui::scroll_range r = ui::scroll_range_of(-50.0f, 50.0f, -50.0f, 250.0f);
  EXPECT_FLOAT_EQ(r.lo, -200.0f);
  EXPECT_FLOAT_EQ(r.hi, 0.0f);
  EXPECT_FLOAT_EQ(r.clamp(30.0f), 0.0f);
  EXPECT_FLOAT_EQ(r.overshoot(-230.0f), -30.0f);
  EXPECT_FLOAT_EQ(ui::normalized_of(0.0f, r), 1.0f) << "the start (top) shown";
  EXPECT_FLOAT_EQ(ui::normalized_of(-200.0f, r), 0.0f);
  EXPECT_FLOAT_EQ(ui::offset_of(0.5f, r), -100.0f);
  const ui::scroll_range fits = ui::scroll_range_of(-50.0f, 50.0f, -50.0f, 0.0f);
  EXPECT_FLOAT_EQ(fits.lo, fits.hi) << "content that fits cannot move";
  EXPECT_FLOAT_EQ(ui::reveal_delta(-50.0f, 50.0f, 60.0f, 80.0f), -30.0f);
  EXPECT_FLOAT_EQ(ui::reveal_delta(-50.0f, 50.0f, -60.0f, -40.0f), 10.0f);
  EXPECT_FLOAT_EQ(ui::reveal_delta(-50.0f, 50.0f, 0.0f, 20.0f), 0.0f);
}

TEST(UiScrollMath, ElasticReturnsAndInertiaDecays) {
  const ui::scroll_range r{-200.0f, 0.0f};
  float offset = 40.0f;
  for (int i = 0; i < 60; ++i)
    offset = ui::elastic_step(offset, r, 0.1f, 1.0f / 60.0f);
  EXPECT_FLOAT_EQ(offset, 0.0f) << "back inside after a second with a 0.1 s spring";
  EXPECT_FLOAT_EQ(ui::elastic_step(-50.0f, r, 0.1f, 0.016f), -50.0f) << "inside: unchanged";
  EXPECT_LT(ui::rubber_delta(1000.0f, 100.0f), 100.0f) << "overscroll never passes the viewport size";

  float pos = 0.0f, vel = -1000.0f;
  ui::inertia_step(pos, vel, 0.135f, 1.0f);
  EXPECT_FLOAT_EQ(pos, -1000.0f);
  EXPECT_NEAR(vel, -135.0f, 1e-3f) << "deceleration_rate is the velocity kept after one second";
  for (int i = 0; i < 20; ++i)
    ui::inertia_step(pos, vel, 0.135f, 1.0f);
  EXPECT_EQ(vel, 0.0f) << "stops below 1 unit/s";
}

// ── Pure: text editing ──────────────────────────────────────────────────────

TEST(UiTextEdit, EditsInCodePointsAndHonoursMaxLength) {
  ui::text_edit e;
  EXPECT_TRUE(e.insert("h\xC3\xA9llo", ui::text_content_type::standard, 4, false)); // "héllo"
  EXPECT_EQ(e.text, "h\xC3\xA9ll") << "max length counts code points, not bytes";
  EXPECT_EQ(e.caret, 4);
  EXPECT_FALSE(e.insert("x", ui::text_content_type::standard, 4, false));
  e.move(-2, false);
  e.move(-1, true); // select the "é"
  EXPECT_EQ(e.selected(), "\xC3\xA9");
  EXPECT_TRUE(e.insert("e", ui::text_content_type::standard, 4, false));
  EXPECT_EQ(e.text, "hell");
  EXPECT_TRUE(e.erase_back());
  EXPECT_EQ(e.text, "hll");
  e.line_end(false);
  EXPECT_TRUE(e.erase_back());
  EXPECT_EQ(e.text, "hl");
  EXPECT_FALSE(e.erase_forward()) << "nothing after the caret";
  e.select_all();
  EXPECT_TRUE(e.erase_selection());
  EXPECT_TRUE(e.text.empty());
  EXPECT_FALSE(e.insert("a\nb", ui::text_content_type::standard, 0, false) && e.text.find('\n') != std::string::npos)
      << "single-line drops newlines";
}

TEST(UiTextEdit, ContentTypesFilterAndMask) {
  ui::text_edit i;
  i.insert("-12a3.5-", ui::text_content_type::integer, 0, false);
  EXPECT_EQ(i.text, "-1235") << "digits and one leading minus";
  ui::text_edit d;
  d.insert("3.1.4", ui::text_content_type::decimal, 0, false);
  EXPECT_EQ(d.text, "3.14");
  ui::text_edit a;
  a.insert("ab c_9!", ui::text_content_type::alphanumeric, 0, false);
  EXPECT_EQ(a.text, "abc9");
  ui::text_edit n;
  n.insert(" mary  o'neil-smith", ui::text_content_type::name, 0, false);
  EXPECT_EQ(n.text, "Mary O'neil-Smith") << "words capitalized; no leading or doubled spaces";
  EXPECT_EQ(ui::display_text("p\xC3\xA4ss", ui::text_content_type::password, "*"), "****");
  EXPECT_EQ(ui::display_text("pass", ui::text_content_type::standard, "*"), "pass");
}

TEST(UiTextEdit, MultilineLinesMoveTheCaretByColumn) {
  ui::text_edit e;
  e.insert("abc\nde\nfghij", ui::text_content_type::standard, 0, true);
  EXPECT_EQ(e.caret_line(), 2);
  EXPECT_EQ(e.caret_column(), 5);
  e.move_line(-1, false);
  EXPECT_EQ(e.caret_line(), 1);
  EXPECT_EQ(e.caret_column(), 2) << "clamped to the shorter line";
  e.line_start(false);
  EXPECT_EQ(e.caret, 4);
  e.move_line(-1, true);
  EXPECT_EQ(e.selected(), "abc\n");
}

TEST(UiPromptText, NamesControlsPerFamily) {
  EXPECT_EQ(ui_prompt_text("keyboard", "space"), "[Space]");
  EXPECT_EQ(ui_prompt_text("keyboard", "w"), "[W]");
  EXPECT_EQ(ui_prompt_text("xbox", "button_south"), "[A]");
  EXPECT_EQ(ui_prompt_text("playstation", "button_south"), "[Cross]");
  EXPECT_EQ(ui_prompt_text("nintendo", "button_east"), "[A]");
  EXPECT_EQ(ui_prompt_text("playstation", "left_shoulder"), "[L1]");
}

// ── Input manager: text keys, last device, bound controls ───────────────────

TEST(UiInputManagerHooks, TypingInAFieldSuspendsTextKeysOnly) {
  register_engine_classes();
  auto events = event_manager::instantiate();
  auto input = input_manager::instantiate(events, std::filesystem::temp_directory_path());
  install_builtin_ui_action_map(*input);

  input->debug_set_key_down("w"_key, true);
  input->debug_tick();
  EXPECT_FLOAT_EQ(input->action_value2d("ui_navigate").y, -1.0f);
  input->set_text_input_active(true);
  input->debug_tick();
  EXPECT_FLOAT_EQ(input->action_value2d("ui_navigate").y, 0.0f) << "a typed 'w' does not walk";
  input->debug_set_key_down("tab"_key, true);
  input->debug_tick();
  EXPECT_TRUE(input->action_pressed("ui_focus_next")) << "Tab still moves the focus";
  input->set_text_input_active(false);
  input->debug_tick();
  EXPECT_FLOAT_EQ(input->action_value2d("ui_navigate").y, -1.0f) << "the held key counts again";
}

TEST(UiInputManagerHooks, TracksTheLastDeviceAndListsBindings) {
  register_engine_classes();
  auto events = event_manager::instantiate();
  auto input = input_manager::instantiate(events, std::filesystem::temp_directory_path());
  install_builtin_ui_action_map(*input);
  EXPECT_EQ(input->last_device(), input_device::keyboard_mouse);
  input->debug_set_key_down("button_south"_key, true);
  input->debug_tick();
  EXPECT_EQ(input->last_device(), input_device::gamepad);
  input->debug_set_key_down("space"_key, true);
  input->debug_tick();
  EXPECT_EQ(input->last_device(), input_device::keyboard_mouse) << "a newly pressed key switches back";

  const auto controls = input->action_controls("UI/ui_submit");
  ASSERT_EQ(controls.size(), 3u);
  EXPECT_EQ(controls[0].control, "enter");
  EXPECT_EQ(controls[2].control, "button_south");
  EXPECT_EQ(controls[2].device, input_device::gamepad);
  EXPECT_TRUE(input->action_controls("UI/nope").empty());
}

// ── Fixture ─────────────────────────────────────────────────────────────────

/// A ConstantLayerUnits canvas (400 x 300 units, origin at the centre, y
/// down) over an 800 x 600 view at zoom 2: canvas (x, y) is screen
/// (400 + 2x, 300 + 2y).
class UiComplexTest : public ::testing::Test {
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

    events = event_manager::instantiate();
    for (const char* channel : {"ui_value_changed", "ui_submit", "ui_click"}) {
      events->subscribe(bdg::bison::key_t{channel}, [this, channel](const event& e) {
        std::string v;
        for (const char* name : {"value", "text"})
          if (const field* f = e.params ? e.params->findField(bdg::bison::key_t{name}) : nullptr)
            if (f->is<std::string>())
              v = f->as<std::string>();
        log.push_back(std::string{channel} + ":" + names[e.source_id.id] + (v.empty() ? "" : "=" + v));
      });
    }
    mgr = ui_manager::instantiate();
    mgr->set_event_manager(events);
  }

  std::shared_ptr<object> make(const std::string& name) {
    auto obj = object::create(name);
    obj->set_component("PoseComponent"_key,
        as_ptr(dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)));
    (*obj)["sibling_order"_key] = next_order++;
    names[obj->id().id] = name;
    objects[name] = obj.get();
    return obj;
  }

  std::shared_ptr<object> add(object& parent, const std::string& name, vec2 centre, vec2 size) {
    auto obj = make(name);
    auto rc = dynamic::instantiate<ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets(centre - size * 0.5f, centre + size * 0.5f);
    obj->set_component("UiRectComponent"_key, as_ptr(rc));
    obj->set_component("SpriteComponent"_key,
        as_ptr(dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key)));
    parent.add_child(bdg::bison::key_t{name}, as_ptr(obj));
    return obj;
  }

  template <typename T>
  T* attach(object& obj, const char* cls) {
    auto c = dynamic::instantiate<T>("genie"_key, bdg::bison::key_t{cls});
    obj.set_component(bdg::bison::key_t{cls}, as_ptr(c));
    return c.get();
  }

  ui_rect_component* rect_of(object& obj) {
    return dynamic_cast<ui_rect_component*>(obj.find_component("UiRectComponent"_key));
  }

  text_component* text_of(object& obj) {
    return dynamic_cast<text_component*>(obj.find_component("TextComponent"_key));
  }

  vec2 position_of(object& obj) {
    auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
    return read_vec2_or(pose->findField("position"_key), {0.0f, 0.0f});
  }

  /// One frame: layout (strings are 10 units per code point, 20 high),
  /// then input.
  bool frame(ui_pointer pointer = {}, const ui_nav_input& nav = {}, const ui_text_entry& text = {},
             float dt = 0.016f) {
    mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {},
                [](text_component&, const std::string& s) -> std::optional<vec2> {
                  return vec2{10.0f * static_cast<float>(ui::utf8_length(s)), 20.0f};
                });
    const bool consumed = mgr->process_input(*sc, base, pointer, dt, nav, text);
    events->dispatch();
    return consumed;
  }

  void frames(int n) {
    for (int i = 0; i < n; ++i)
      frame();
  }

  static vec2 screen(vec2 canvas_point) { return {400.0f + 2.0f * canvas_point.x, 300.0f + 2.0f * canvas_point.y}; }
  static ui_pointer at(vec2 canvas_point, bool down) { return ui_pointer{true, screen(canvas_point), down}; }

  void click(vec2 point) {
    frame(at(point, true));
    frame(at(point, false));
  }

  void type(const std::string& s) {
    ui_text_entry e;
    e.typed = s;
    frame({}, {}, e);
  }

  void key(ui_edit_key k) {
    ui_text_entry e;
    e.keys.push_back(k);
    frame({}, {}, e);
  }

  /// A 200 x 100 vertical scroll view at the canvas centre over six
  /// 180 x 40 buttons stacked in a 300-high content (item i's centre is at
  /// canvas y = -25 + 50 i before scrolling).
  ui_scroll_view_component* make_list() {
    auto view = add(*canvas, "View", {0.0f, 0.0f}, {200.0f, 100.0f});
    attach<ui_mask_component>(*view, "UiMaskComponent");
    auto* sv = attach<ui_scroll_view_component>(*view, "UiScrollViewComponent");
    auto content = add(*view, "Content", {0.0f, 0.0f}, {0.0f, 0.0f});
    rect_of(*content)->set_anchors({0.0f, 0.0f}, {1.0f, 0.0f});
    rect_of(*content)->set_offsets({0.0f, 0.0f}, {0.0f, 300.0f});
    (*rect_of(*content))["pivot"_key] = std::vector<float>{0.5f, 0.0f};
    for (int i = 0; i < 6; ++i) {
      auto item = add(*content, "Item" + std::to_string(i), {0.0f, -125.0f + 50.0f * static_cast<float>(i)},
                      {180.0f, 40.0f});
      attach<ui_button_component>(*item, "UiButtonComponent");
    }
    frames(2); // the first layout records where the content sits
    return sv;
  }

  view_2d base{{0.0f, 0.0f}, 2.0f, {800.0f, 600.0f}, {}};
  scene_ptr sc;
  std::shared_ptr<object> canvas;
  std::map<std::string, object*> objects;
  std::map<std::uint32_t, std::string> names;
  std::shared_ptr<event_manager> events;
  ui_manager_ptr mgr;
  std::vector<std::string> log;
  int32_t next_order = 0;
};

// ── Scroll view ─────────────────────────────────────────────────────────────

TEST_F(UiComplexTest, AButtonInAScrollViewClicksOnTapAndScrollsOnDrag) {
  auto* sv = make_list();
  (*sv)["inertia"_key] = false;
  click({0.0f, -25.0f});
  ASSERT_EQ(mgr->click_count(), 1) << "a tap clicks the button under it";

  frame(at({0.0f, -25.0f}, true));
  frame(at({0.0f, -30.0f}, true)); // under the threshold: still the button's
  EXPECT_FALSE(sv->dragging);
  frame(at({0.0f, -45.0f}, true)); // past it: the scroll view takes the drag
  EXPECT_TRUE(sv->dragging);
  frame(at({0.0f, -95.0f}, true));
  EXPECT_NEAR(sv->offset.y, -50.0f, 1e-3f) << "the content follows the pointer from where the drag began";
  frame(at({0.0f, -95.0f}, false));
  EXPECT_EQ(mgr->click_count(), 1) << "a drag never clicks";
  EXPECT_FALSE(sv->dragging);
  frame();
  EXPECT_NEAR(position_of(*objects.at("Content")).y, -50.0f + sv->offset.y, 1.0f)
      << "the layout moves the content by the offset";
}

TEST_F(UiComplexTest, ElasticOverscrollSpringsBackAndClampedStops) {
  auto* sv = make_list();
  frame(at({0.0f, -25.0f}, true));
  frame(at({0.0f, 0.0f}, true));
  frame(at({0.0f, 100.0f}, true)); // pull down past the top
  EXPECT_GT(sv->offset.y, 0.0f);
  EXPECT_LT(sv->offset.y, 100.0f) << "rubber band: less than the pointer moved";
  frame(at({0.0f, 100.0f}, false));
  frames(90);
  EXPECT_NEAR(sv->offset.y, 0.0f, 1e-3f) << "springs back to the top";

  (*sv)["movement"_key] = "Clamped"_key;
  frame(at({0.0f, -25.0f}, true));
  frame(at({0.0f, 0.0f}, true));
  frame(at({0.0f, 100.0f}, true));
  EXPECT_FLOAT_EQ(sv->offset.y, 0.0f) << "clamped: no overscroll";
  frame(at({0.0f, 100.0f}, false));
}

TEST_F(UiComplexTest, WheelScrollsAndScrollbarsFollowBothWays) {
  auto* sv = make_list();
  auto bar_obj = add(*canvas, "Bar", {110.0f, 0.0f}, {10.0f, 100.0f});
  auto* bar = attach<ui_scrollbar_component>(*bar_obj, "UiScrollbarComponent");
  (*bar)["direction"_key] = "BottomToTop"_key;
  test::link(*sc, *sv, "vertical_scrollbar", "../Bar");
  frame();
  EXPECT_NEAR(bar->size(), 1.0f / 3.0f, 1e-4f) << "the handle shows the visible share";
  EXPECT_FLOAT_EQ(bar->value(), 1.0f) << "at the top";

  ui_pointer wheel = at({0.0f, 0.0f}, false);
  wheel.wheel = {0.0f, -1.0f}; // one notch down
  frame(wheel);
  EXPECT_FLOAT_EQ(sv->offset.y, -30.0f);
  frame();
  EXPECT_NEAR(bar->value(), 0.85f, 1e-4f);
  EXPECT_NEAR(sv->normalized_position().y, 0.85f, 1e-4f);
  wheel.wheel = {0.0f, 10.0f};
  frame(wheel);
  EXPECT_FLOAT_EQ(sv->offset.y, 0.0f) << "the wheel stops at the ends";

  (*bar)["value"_key] = 0.0f; // the player drags the scrollbar to the bottom
  frame();
  EXPECT_FLOAT_EQ(sv->offset.y, -200.0f);
  (*sv)["normalized_position"_key] = std::vector<float>{0.0f, 0.5f}; // a binding writes it
  frame();
  EXPECT_FLOAT_EQ(sv->offset.y, -100.0f);
}

TEST_F(UiComplexTest, FollowFocusScrollsTheFocusedItemIntoView) {
  auto* sv = make_list();
  mgr->set_focus(*sc, objects.at("Item5"), true);
  frames(60);
  EXPECT_NEAR(sv->offset.y, -195.0f, 0.5f) << "item 5's bottom edge meets the viewport's";
  mgr->set_focus(*sc, objects.at("Item0"), true);
  frames(60);
  EXPECT_NEAR(sv->offset.y, -5.0f, 0.5f) << "and back up: item 0's top edge meets the viewport's";

  ui_nav_input down;
  down.navigate = {0.0f, 1.0f};
  for (int i = 0; i < 5; ++i) {
    frame({}, down);
    frame();
  }
  EXPECT_EQ(mgr->focused_id(), objects.at("Item5")->id().id) << "navigation reaches items scrolled out of view";
}

TEST_F(UiComplexTest, SnapSettlesOnTheNearestChild) {
  auto* sv = make_list();
  (*sv)["snap"_key] = "Children"_key;
  (*sv)["inertia"_key] = false;
  frame(at({0.0f, -25.0f}, true));
  frame(at({0.0f, -40.0f}, true));
  frame(at({0.0f, -110.0f}, true)); // 70 up
  frame(at({0.0f, -110.0f}, false));
  frames(60);
  EXPECT_NEAR(sv->offset.y, -55.0f, 0.5f) << "item 1's top (5 units into its row) lines up with the viewport's";
}

// ── Dropdown ────────────────────────────────────────────────────────────────

class UiDropdownTest : public UiComplexTest {
 protected:
  /// A dropdown at (0, -100) with a list template below it (top at -70):
  /// 30-high toggle items in a vertical layout.
  ui_dropdown_component* make_dropdown() {
    auto dd_obj = add(*canvas, "Dd", {0.0f, -100.0f}, {200.0f, 40.0f});
    auto caption = add(*dd_obj, "Caption", {0.0f, 0.0f}, {150.0f, 30.0f});
    attach<text_component>(*caption, "TextComponent");
    auto* dd = attach<ui_dropdown_component>(*dd_obj, "UiDropdownComponent");
    (*dd)["options"_key] = list_of({option("Low", "low"), option("Mid", "mid"), option("High", "high")});
    test::link(*sc, *dd, "label", "Caption");
    auto list = add(*dd_obj, "List", {0.0f, 80.0f}, {200.0f, 100.0f});
    attach<ui_mask_component>(*list, "UiMaskComponent");
    attach<ui_scroll_view_component>(*list, "UiScrollViewComponent");
    auto content = add(*list, "Content", {0.0f, 0.0f}, {0.0f, 0.0f});
    rect_of(*content)->set_anchors({0.0f, 0.0f}, {1.0f, 0.0f});
    rect_of(*content)->set_offsets({0.0f, 0.0f}, {0.0f, 0.0f});
    (*rect_of(*content))["pivot"_key] = std::vector<float>{0.5f, 0.0f};
    (*rect_of(*content))["size_mode_y"_key] = "Content"_key;
    attach<ui_layout_component>(*content, "UiLayoutComponent");
    auto item = add(*content, "Item", {0.0f, 0.0f}, {180.0f, 30.0f});
    attach<ui_toggle_component>(*item, "UiToggleComponent");
    auto item_label = add(*item, "Text", {0.0f, 0.0f}, {150.0f, 20.0f});
    attach<text_component>(*item_label, "TextComponent");
    (*list)["visible"_key] = false;
    frames(2);
    return dd;
  }

  /// The name of the object @p id below the canvas (clones included).
  std::string name_of(std::uint32_t id) {
    std::string found;
    std::function<void(object&)> walk = [&](object& o) {
      if (o.id().id == id)
        found = o.get_as<std::string>("name"_key, std::string{});
      if (auto* cf = o.findField<dynamic_ptr>("children"_key); cf && *cf)
        (*cf)->forEachChild<object>([&](bdg::bison::key_t, object& c) { walk(c); });
    };
    walk(*canvas);
    return found;
  }

  /// The visible item clones' labels, in order.
  std::vector<std::string> item_labels() {
    std::vector<std::string> out;
    auto* cf = objects.at("Content")->findField<dynamic_ptr>("children"_key);
    std::vector<std::pair<int32_t, std::string>> rows;
    (*cf)->forEachChild<object>([&](bdg::bison::key_t, object& child) {
      if (!child.visible())
        return;
      auto* lf = child.findField<dynamic_ptr>("children"_key);
      std::string label;
      (*lf)->forEachChild<object>([&](bdg::bison::key_t, object& l) {
        if (auto* t = text_of(l))
          label = t->get_as<std::string>("text"_key, std::string{});
      });
      rows.emplace_back(child.get_as<int32_t>("sibling_order"_key, 0), label);
    });
    std::sort(rows.begin(), rows.end());
    for (auto& r : rows)
      out.push_back(r.second);
    return out;
  }
};

TEST_F(UiDropdownTest, OpensAsAModalListAndSelects) {
  auto* dd = make_dropdown();
  EXPECT_EQ(text_of(*objects.at("Caption"))->get_as<std::string>("text"_key), "Low");
  click({0.0f, -100.0f});
  frame();
  const std::uint32_t list_id = objects.at("List")->id().id;
  EXPECT_EQ(mgr->top_panel(), list_id) << "the list opens as a popup panel";
  EXPECT_TRUE(objects.at("List")->visible());
  EXPECT_EQ(item_labels(), (std::vector<std::string>{"Low", "Mid", "High"})) << "one item per option";
  EXPECT_NEAR(rect_of(*objects.at("List"))->laid_out_rect().max.y - rect_of(*objects.at("List"))->laid_out_rect().min.y,
              90.0f, 1e-3f)
      << "sized for its three items";
  EXPECT_EQ(name_of(mgr->focused_id()), "Item_0") << "the current option has the focus";

  click({0.0f, 5.0f}); // the third item (centres at -55, -25, 5)
  EXPECT_EQ(dd->index(), 2);
  EXPECT_EQ(dd->get_as<std::string>("value"_key), "high");
  EXPECT_EQ(log.back(), "ui_value_changed:Dd=high");
  frame();
  EXPECT_FALSE(objects.at("List")->visible()) << "choosing closes the list";
  EXPECT_TRUE(item_labels().empty()) << "the clones are removed";
  EXPECT_EQ(mgr->focused_id(), objects.at("Dd")->id().id) << "the focus returns to the dropdown";
  EXPECT_EQ(text_of(*objects.at("Caption"))->get_as<std::string>("text"_key), "High");
}

TEST_F(UiDropdownTest, CancelClosesWithoutChanging) {
  auto* dd = make_dropdown();
  mgr->set_focus(*sc, objects.at("Dd"), true);
  ui_nav_input submit;
  submit.submit = true;
  frame({}, submit);
  frame();
  ASSERT_EQ(mgr->top_panel(), objects.at("List")->id().id) << "submit opens it too";
  EXPECT_TRUE(frame(at({150.0f, 100.0f}, false))) << "modal: the pointer is the list's";
  ui_nav_input cancel;
  cancel.cancel = true;
  frame({}, cancel);
  frame();
  EXPECT_FALSE(objects.at("List")->visible());
  EXPECT_EQ(dd->index(), 0);
  EXPECT_TRUE(item_labels().empty());
}

// ── Text input ──────────────────────────────────────────────────────────────

class UiTextInputTest : public UiComplexTest {
 protected:
  ui_text_input_component* make_input() {
    auto obj = add(*canvas, "Name", {0.0f, 0.0f}, {200.0f, 40.0f});
    auto label = add(*obj, "Label", {0.0f, 0.0f}, {180.0f, 30.0f});
    attach<text_component>(*label, "TextComponent");
    auto* input = attach<ui_text_input_component>(*obj, "UiTextInputComponent");
    (*input)["placeholder"_key] = std::string{"Your name"};
    frames(1);
    return input;
  }
  std::string label_text() { return text_of(*objects.at("Label"))->get_as<std::string>("text"_key, std::string{}); }
};

TEST_F(UiTextInputTest, ClickEditsTypesAndSubmits) {
  auto* input = make_input();
  EXPECT_EQ(label_text(), "Your name") << "the placeholder shows while empty";
  EXPECT_NEAR(text_of(*objects.at("Label"))->color().a, 0.5f, 1e-4f) << "greyed";
  EXPECT_FALSE(mgr->wants_text_input()) << "focus alone does not start typing";

  click({0.0f, 0.0f});
  ASSERT_TRUE(mgr->wants_text_input());
  EXPECT_EQ(mgr->editing_id(), objects.at("Name")->id().id);
  (*input)["max_length"_key] = int32_t{4};
  type("h\xC3\xA9llo");
  EXPECT_EQ(input->text(), "h\xC3\xA9ll");
  EXPECT_EQ(log.back(), "ui_value_changed:Name=h\xC3\xA9ll");
  EXPECT_EQ(label_text(), "h\xC3\xA9ll");
  EXPECT_NEAR(text_of(*objects.at("Label"))->color().a, 1.0f, 1e-4f);
  key(ui_edit_key::backspace);
  EXPECT_EQ(input->text(), "h\xC3\xA9l");

  // The caret quad sits after the third character (10 units each).
  frame();
  object* caret = nullptr;
  auto* cf = objects.at("Label")->findField<dynamic_ptr>("children"_key);
  (*cf)->forEachChild<object>([&](bdg::bison::key_t, object& c) {
    if (c.get_as<std::string>("name"_key, std::string{}) == "__caret")
      caret = &c;
  });
  ASSERT_NE(caret, nullptr) << "created under the label";
  EXPECT_NEAR(position_of(*caret).x, -90.0f + 30.0f, 1e-3f);
  ASSERT_TRUE(mgr->text_input_area().has_value());
  EXPECT_NEAR(mgr->text_input_area()->min.x, screen({-60.0f, 0.0f}).x, 1e-3f) << "the IME window goes at the caret";

  ui_text_entry ime;
  ime.composition = "\xE3\x81\x8B"; // "か", being composed
  frame({}, {}, ime);
  EXPECT_EQ(label_text(), "h\xC3\xA9l\xE3\x81\x8B") << "the composition shows at the caret";
  EXPECT_EQ(input->text(), "h\xC3\xA9l") << "but is not text yet";

  key(ui_edit_key::enter);
  EXPECT_EQ(log.back(), "ui_submit:Name=h\xC3\xA9l");
  EXPECT_FALSE(mgr->wants_text_input()) << "submitting a single-line field ends editing";
  EXPECT_EQ(label_text(), "h\xC3\xA9l");
}

TEST_F(UiTextInputTest, ClicksPlaceTheCaretAndContentTypesApply) {
  auto* input = make_input();
  (*input)["text"_key] = std::string{"abcdef"};
  click({0.0f, 0.0f});
  frame();
  click({-90.0f + 22.0f, 0.0f}); // between "b" and "c"
  EXPECT_EQ(input->edit.caret, 2);
  EXPECT_FALSE(input->edit.has_selection());
  type("X");
  EXPECT_EQ(input->text(), "abXcdef");

  ui_text_entry select;
  select.keys = {ui_edit_key::select_all};
  frame({}, {}, select);
  (*input)["content_type"_key] = "Integer"_key;
  type("-4a2");
  EXPECT_EQ(input->text(), "-42");
  (*input)["content_type"_key] = "Password"_key;
  frame();
  EXPECT_EQ(label_text(), "***") << "a password shows the mask";

  ui_nav_input cancel;
  cancel.cancel = true;
  frame({}, cancel);
  EXPECT_FALSE(mgr->wants_text_input()) << "Escape stops typing";
}

TEST_F(UiTextInputTest, ClipboardCopiesAndPastes) {
  auto* input = make_input();
  std::string clipboard;
  mgr->set_clipboard([&] { return clipboard; }, [&](const std::string& s) { clipboard = s; });
  (*input)["text"_key] = std::string{"copy me"};
  mgr->set_focus(*sc, objects.at("Name"), true);
  ui_nav_input submit;
  submit.submit = true;
  frame({}, submit); // keyboard/gamepad: starts editing with all selected
  ASSERT_TRUE(mgr->wants_text_input());
  ui_text_entry cut;
  cut.keys = {ui_edit_key::cut};
  frame({}, {}, cut);
  EXPECT_EQ(clipboard, "copy me");
  EXPECT_EQ(input->text(), "");
  key(ui_edit_key::paste);
  key(ui_edit_key::paste);
  EXPECT_EQ(input->text(), "copy mecopy me");
}

// ── Input prompt ────────────────────────────────────────────────────────────

TEST_F(UiComplexTest, PromptGlyphFollowsTheLastDevice) {
  auto input = input_manager::instantiate(events, std::filesystem::temp_directory_path());
  install_builtin_ui_action_map(*input);
  input->debug_set_gamepad_family("xbox");
  mgr->set_input_manager(input);
  auto glyph = add(*canvas, "Glyph", {0.0f, 100.0f}, {32.0f, 32.0f});
  auto* prompt = attach<ui_input_prompt_component>(*glyph, "UiInputPromptComponent");
  (*prompt)["action"_key] = std::string{"UI/ui_submit"};
  (*prompt)["glyphs"_key] = std::string{"ui/glyphs.atlas"};
  auto hint = add(*canvas, "Hint", {0.0f, 130.0f}, {200.0f, 20.0f});
  auto* hint_text = attach<text_component>(*hint, "TextComponent");
  (*hint_text)["text"_key] = std::string{"Press {0}"};
  (*hint_text)["text_args"_key] = std::string{"@prompt:UI/ui_submit"};
  frame();
  auto* mesh = dynamic_cast<sprite_component*>(glyph->find_component("SpriteComponent"_key));
  EXPECT_EQ(mesh->image(), "ui/glyphs.atlas#keyboard-enter");
  EXPECT_EQ(hint_text->display_text(nullptr), "Press [Enter]");

  input->debug_set_key_down("button_south"_key, true);
  input->debug_tick();
  frame();
  EXPECT_EQ(mesh->image(), "ui/glyphs.atlas#xbox-button_south");
  EXPECT_EQ(hint_text->display_text(nullptr), "Press [A]");
}

// ── Tooltip ─────────────────────────────────────────────────────────────────

TEST_F(UiComplexTest, TooltipShowsAfterTheDelayInsideTheCanvas) {
  auto b = add(*canvas, "B", {0.0f, 0.0f}, {100.0f, 40.0f});
  (*attach<ui_button_component>(*b, "UiButtonComponent"))["tooltip"_key] = std::string{"Hello"};
  auto r = add(*canvas, "R", {180.0f, 140.0f}, {40.0f, 20.0f});
  (*attach<ui_button_component>(*r, "UiButtonComponent"))["tooltip"_key] = std::string{"Edge"};
  auto tip = add(*canvas, "Tip", {0.0f, 0.0f}, {120.0f, 30.0f});
  attach<ui_tooltip_component>(*tip, "UiTooltipComponent");
  auto tip_label = add(*tip, "Text", {0.0f, 0.0f}, {100.0f, 20.0f});
  attach<text_component>(*tip_label, "TextComponent");
  frame();
  EXPECT_FALSE(tip->visible());

  frame(at({0.0f, 0.0f}, false), {}, {}, 0.2f);
  frame(at({0.0f, 0.0f}, false), {}, {}, 0.2f);
  EXPECT_FALSE(tip->visible()) << "not before the delay";
  frame(at({0.0f, 0.0f}, false), {}, {}, 0.2f);
  ASSERT_TRUE(tip->visible());
  EXPECT_EQ(text_of(*tip_label)->get_as<std::string>("text"_key), "Hello");
  frame(at({0.0f, 0.0f}, false), {}, {}, 0.016f);
  EXPECT_NEAR(position_of(*tip).x, 12.0f + 60.0f, 1e-3f) << "below-right of the pointer";
  EXPECT_NEAR(position_of(*tip).y, 20.0f + 15.0f, 1e-3f);

  for (int i = 0; i < 4; ++i)
    frame(at({185.0f, 140.0f}, false), {}, {}, 0.2f);
  frame(at({185.0f, 140.0f}, false), {}, {}, 0.016f);
  ASSERT_TRUE(tip->visible());
  EXPECT_EQ(text_of(*tip_label)->get_as<std::string>("text"_key), "Edge");
  EXPECT_NEAR(position_of(*tip).x, 200.0f - 60.0f, 1e-3f) << "kept inside the right edge";
  EXPECT_NEAR(position_of(*tip).y, 140.0f - 20.0f - 15.0f, 1e-3f) << "flipped above: no room below";

  frame(at({-150.0f, -120.0f}, false));
  EXPECT_FALSE(tip->visible()) << "hidden when the pointer leaves";
}

// ── Built-in widget recipes (Create > UI, step 12) ──────────────────────────

namespace {

/// Every object of @p root's subtree, @p root first.
void walk(object& root, const std::function<void(object&)>& fn) {
  fn(root);
  if (auto* cf = root.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](bdg::bison::key_t, object& c) { walk(c, fn); });
}

} // namespace

TEST(UiWidgetRecipes, EveryFieldMatchesItsClassAndEveryPathResolves) {
  register_engine_classes();
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  const std::vector<std::string> path_fields{"target", "label", "checkmark", "group", "page", "fill", "handle",
      "delayed_fill", "prev_button", "next_button", "template", "vertical_scrollbar", "default_focus",
      "base", "knob"};
  ASSERT_GE(ui_widget_recipe_names().size(), 15u);
  for (const std::string& name : ui_widget_recipe_names()) {
    SCOPED_TRACE(name);
    auto root = build_ui_widget(name);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->get_as<std::string>("name"_key, ""), name);
    std::set<uint32_t> ids;
    walk(*root, [&](object& obj) { ids.insert(obj.id().id); });
    walk(*root, [&](object& obj) {
      EXPECT_NE(obj.find_component("UiRectComponent"_key), nullptr) << obj.get_as<std::string>("name"_key, "");
      std::set<int32_t> orders;
      int kids = 0;
      if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
        (*cf)->forEachChild<object>([&](bdg::bison::key_t, object& c) {
          orders.insert(c.get_as<int32_t>("sibling_order"_key, 0));
          ++kids;
        });
      EXPECT_EQ(static_cast<int>(orders.size()), kids) << "siblings have distinct orders";
      auto* comps = obj.findField<dynamic_ptr>("components"_key);
      ASSERT_TRUE(comps && *comps);
      (*comps)->forEachChild<dynamic>([&](bdg::bison::key_t cls, dynamic& comp) {
        auto proto = find_class_prototype("genie"_key, cls);
        ASSERT_TRUE(proto) << codec_key_name(cls);
        comp.forEach([&](bdg::bison::key_t k, const field& value) {
          const field* pf = proto->findField(k);
          if (!pf)
            return; // bison's own bookkeeping fields
          EXPECT_EQ(static_cast<const field_base&>(value).index(), static_cast<const field_base&>(*pf).index())
              << codec_key_name(cls) << "." << codec_key_name(k);
        });
        // References hold the id of an object of the same widget.
        for (const std::string& pfield : path_fields) {
          const field* f = comp.findField(bdg::bison::key_t{pfield});
          if (!f || !f->is<bdg::bison::key_t>() || f->as<bdg::bison::key_t>().id == 0U)
            continue;
          EXPECT_TRUE(ids.count(f->as<bdg::bison::key_t>().id)) << codec_key_name(cls) << "." << pfield;
        }
      });
    });
  }
  EXPECT_EQ(build_ui_widget("No Such Widget"), nullptr);
  EXPECT_NE(build_ui_canvas()->find_component("UiCanvasComponent"_key), nullptr);
}

class UiRecipeTest : public UiComplexTest {
 protected:
  /// The built-in widget @p name with its centre at @p centre on the canvas.
  object& place(const std::string& name, vec2 centre) {
    auto root = build_ui_widget(name);
    auto* rc = rect_of(*root);
    const ui::rect_spec spec = rc->spec();
    const vec2 half = (spec.offset_max - spec.offset_min) * 0.5f;
    if (spec.anchor_min.x == spec.anchor_max.x)
      rc->set_offsets(centre - half, centre + half);
    names[root->id().id] = name;
    objects[name] = root.get();
    canvas->add_child(root->id(), as_ptr(root));
    frames(2);
    return *root;
  }

  object& part(object& root, const std::string& path) {
    object* found = resolve_ui_path(*sc, root, path);
    EXPECT_NE(found, nullptr) << path;
    return *found;
  }
};

TEST_F(UiRecipeTest, BuiltInButtonToggleAndSliderWork) {
  place("Button", {-100.0f, -100.0f});
  click({-100.0f, -100.0f});
  EXPECT_NE(std::find(log.begin(), log.end(), "ui_click:Button"), log.end());

  object& toggle = place("Toggle", {100.0f, -100.0f});
  auto* t = dynamic_cast<ui_toggle_component*>(toggle.find_component("UiToggleComponent"_key));
  ASSERT_TRUE(t->is_on());
  EXPECT_TRUE(part(toggle, "Box/Checkmark").visible());
  click({100.0f, -100.0f});
  EXPECT_FALSE(t->is_on());
  frame();
  EXPECT_FALSE(part(toggle, "Box/Checkmark").visible());

  object& slider = place("Slider", {0.0f, 50.0f});
  auto* s = dynamic_cast<ui_slider_component*>(slider.find_component("UiSliderComponent"_key));
  click({65.0f, 50.0f}); // three quarters along the 260-wide track
  EXPECT_NEAR(s->value(), 0.75f, 0.01f);
  EXPECT_NEAR(rect_of(part(slider, "Track/Fill"))->spec().anchor_max.x, 0.75f, 0.01f);
}

TEST_F(UiRecipeTest, BuiltInDropdownOpensAndTextInputTakesText) {
  object& dd_obj = place("Dropdown", {0.0f, -120.0f});
  auto* dd = dynamic_cast<ui_dropdown_component*>(dd_obj.find_component("UiDropdownComponent"_key));
  click({0.0f, -120.0f});
  frame();
  EXPECT_EQ(dd->items.size(), 3u) << "one item per option";
  EXPECT_TRUE(part(dd_obj, "List").visible());
  ui_nav_input cancel;
  cancel.cancel = true;
  frame({}, cancel);
  frame();
  EXPECT_FALSE(part(dd_obj, "List").visible());

  object& input = place("Text Input", {0.0f, 60.0f});
  auto* ti = dynamic_cast<ui_text_input_component*>(input.find_component("UiTextInputComponent"_key));
  EXPECT_EQ(text_of(part(input, "Text"))->get_as<std::string>("text"_key), "Enter text...") << "placeholder";
  click({0.0f, 60.0f});
  type("Ada");
  EXPECT_EQ(ti->text(), "Ada");
}

// Its buttons only raise events (a script decides what they do); "back"
// closes it without one.
TEST_F(UiRecipeTest, BuiltInModalDialogOpensAndBackClosesIt) {
  object& dialog = place("Modal Dialog", {0.0f, 0.0f});
  frame();
  ASSERT_TRUE(dialog.visible());
  ui_nav_input cancel;
  cancel.cancel = true;
  frame({}, cancel);
  frames(30); // the fade out
  EXPECT_FALSE(dialog.visible());
}

TEST_F(UiRecipeTest, BuiltInScrollViewScrollsWithTheWheelAndMovesItsScrollbar) {
  object& view = place("Scroll View", {0.0f, 0.0f});
  auto* sv = dynamic_cast<ui_scroll_view_component*>(view.find_component("UiScrollViewComponent"_key));
  auto* bar = dynamic_cast<ui_scrollbar_component*>(part(view, "Scrollbar").find_component("UiScrollbarComponent"_key));
  frame();
  EXPECT_LT(bar->size(), 1.0f) << "ten rows do not fit";
  ui_pointer wheel = at({0.0f, 0.0f}, false);
  wheel.wheel = {0.0f, -1.0f};
  frame(wheel);
  frame();
  EXPECT_LT(sv->offset.y, 0.0f);
  EXPECT_LT(bar->value(), 1.0f);
}

// ── Video and text settings (step 12) ───────────────────────────────────────

TEST(UiVideoSettings, ModesParseAndFormat) {
  EXPECT_EQ(format_resolution({1920, 1080, 60.0f}), "1920x1080");
  EXPECT_EQ(format_display_mode({1920, 1080, 59.94f}), "1920x1080@59.94");
  EXPECT_EQ(format_display_mode({1280, 720, 60.0f}), "1280x720@60");
  EXPECT_EQ(format_display_mode({1280, 720, 0.0f}), "1280x720");
  const auto m = parse_display_mode("1920x1080@144");
  ASSERT_TRUE(m.has_value());
  EXPECT_EQ(m->width, 1920);
  EXPECT_EQ(m->height, 1080);
  EXPECT_FLOAT_EQ(m->refresh_rate, 144.0f);
  EXPECT_EQ(parse_display_mode("800x600")->refresh_rate, 0.0f);
  for (const char* bad : {"", "1920", "1920x", "0x10", "1920x1080@", "1920x1080@60Hz", "axb"})
    EXPECT_FALSE(parse_display_mode(bad).has_value()) << bad;
}

TEST(UiVideoSettings, SettingsBecomeOneRequestTakenOnce) {
  video_settings_state video;
  EXPECT_FALSE(video.take().has_value());
  apply_engine_setting("video.fullscreen", field{true}, nullptr, nullptr, nullptr, &video);
  apply_engine_setting("video.vsync", field{false}, nullptr, nullptr, nullptr, &video);
  apply_engine_setting("video.resolution", field{std::string{"1280x720"}}, nullptr, nullptr, nullptr, &video);
  apply_engine_setting("video.display_mode", field{std::string{"1920x1080@60"}}, nullptr, nullptr, nullptr, &video);
  apply_engine_setting("video.resolution", field{std::string{"huge"}}, nullptr, nullptr, nullptr, &video);
  apply_engine_setting("video.fullscreen", field{std::string{"yes"}}, nullptr, nullptr, nullptr, &video);
  const auto request = video.take();
  ASSERT_TRUE(request.has_value());
  EXPECT_EQ(request->fullscreen, std::optional<bool>{true}) << "the wrong-typed write is ignored";
  EXPECT_EQ(request->vsync, std::optional<bool>{false});
  EXPECT_EQ(request->window_size, (std::optional<display_mode>{display_mode{1280, 720, 0.0f}}));
  EXPECT_EQ(request->fullscreen_mode, (std::optional<display_mode>{display_mode{1920, 1080, 60.0f}}));
  EXPECT_FALSE(video.take().has_value()) << "applied once";
}

TEST(UiVideoSettings, EngineDefaultsReportTheCurrentState) {
  auto ui = ui_manager::instantiate();
  ui->set_text_scale(1.25f);
  EXPECT_FLOAT_EQ(engine_setting_default("ui.text_scale", nullptr, nullptr, ui.get())->get_as<float>(), 1.25f);
  EXPECT_FLOAT_EQ(engine_setting_default("ui.scale", nullptr, nullptr, ui.get())->get_as<float>(), 1.0f);
  const auto res = engine_setting_default("video.resolution", nullptr, nullptr, nullptr);
  ASSERT_TRUE(res.has_value());
  EXPECT_TRUE(parse_display_mode(res->get_as<std::string>()).has_value()) << res->get_as<std::string>();
  EXPECT_TRUE(engine_setting_default("video.fullscreen", nullptr, nullptr, nullptr)->is<bool>());
  EXPECT_FALSE(engine_setting_default("audio.music_volume", nullptr, nullptr, nullptr)) << "no audio manager";
  EXPECT_FALSE(engine_setting_default("player.name", nullptr, nullptr, ui.get())) << "not an engine key";
}

TEST_F(UiComplexTest, ResolutionAndDisplayModeSourcesListTheDisplay) {
  auto video = std::make_shared<video_settings_state>();
  video->set_display_modes({{1920, 1080, 144.0f}, {1920, 1080, 60.0f}, {1280, 720, 60.0f}});
  mgr->set_video_settings(video);
  auto obj = add(*canvas, "Res", {0.0f, 0.0f}, {200.0f, 40.0f});
  auto label = add(*obj, "Label", {0.0f, 0.0f}, {150.0f, 30.0f});
  attach<text_component>(*label, "TextComponent");
  auto* sel = attach<ui_selector_component>(*obj, "UiSelectorComponent");
  (*sel)["options_source"_key] = "Resolutions"_key;
  test::link(*sc, *sel, "label", "Label");
  frames(2);
  EXPECT_EQ(text_of(*label)->get_as<std::string>("text"_key), "1920 x 1080");
  EXPECT_EQ(sel->get_as<std::string>("value"_key, ""), "1920x1080");
  (*sel)["index"_key] = int32_t{1};
  frames(2);
  EXPECT_EQ(sel->get_as<std::string>("value"_key, ""), "1280x720") << "sizes are listed once";

  (*sel)["options_source"_key] = "DisplayModes"_key;
  (*sel)["index"_key] = int32_t{1};
  frames(2);
  EXPECT_EQ(sel->get_as<std::string>("value"_key, ""), "1920x1080@60");
  EXPECT_EQ(text_of(*label)->get_as<std::string>("text"_key), "1920 x 1080 @ 60 Hz");
}

TEST_F(UiComplexTest, AnUnlistedValueIsKeptUntilAnOptionIsPicked) {
  auto video = std::make_shared<video_settings_state>();
  video->set_display_modes({{1920, 1080, 60.0f}, {1024, 768, 60.0f}});
  mgr->set_video_settings(video);
  auto obj = add(*canvas, "Res", {0.0f, 0.0f}, {200.0f, 40.0f});
  auto label = add(*obj, "Label", {0.0f, 0.0f}, {150.0f, 30.0f});
  attach<text_component>(*label, "TextComponent");
  auto* sel = attach<ui_selector_component>(*obj, "UiSelectorComponent");
  (*sel)["options_source"_key] = "Resolutions"_key;
  test::link(*sc, *sel, "label", "Label");
  (*sel)["value"_key] = std::string{"1024x768"}; // e.g. a bound setting
  frames(2);
  EXPECT_EQ(sel->index(), 1) << "a value set before the first pass selects its option";
  (*sel)["value"_key] = std::string{"1280x720"}; // the window, not listed
  frames(3);
  EXPECT_EQ(sel->get_as<std::string>("value"_key, ""), "1280x720") << "kept, not replaced";
  EXPECT_EQ(text_of(*label)->get_as<std::string>("text"_key), "1280x720");
  (*sel)["index"_key] = int32_t{0};
  frames(2);
  EXPECT_EQ(sel->get_as<std::string>("value"_key, ""), "1920x1080") << "picking an option replaces it";
}

TEST_F(UiComplexTest, TextScaleMultipliesCanvasTextSize) {
  auto obj = add(*canvas, "Caption", {0.0f, 0.0f}, {200.0f, 40.0f});
  auto* text = attach<text_component>(*obj, "TextComponent");
  frame();
  EXPECT_FLOAT_EQ(text->size_scale(), 1.0f);
  apply_engine_setting("ui.text_scale", field{1.5f}, nullptr, nullptr, mgr.get());
  EXPECT_FLOAT_EQ(mgr->text_scale(), 1.5f);
  frame();
  EXPECT_FLOAT_EQ(text->size_scale(), 1.5f);
  EXPECT_FLOAT_EQ(text->font_size(), 0.0f) << "the saved size is unchanged";
  mgr->set_text_scale(0.0f);
  frame();
  EXPECT_FLOAT_EQ(text->size_scale(), 1.0f);
}

} // namespace
