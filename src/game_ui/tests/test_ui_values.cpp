// MIT License © 2026 Binary Dice Games
//
// Game UI value widgets: toggles, groups and tabs, selectors, sliders,
// scrollbars, progress bars, and the interactable target/label/animation
// (spec/44_game_ui/DESIGN.md sections 6.1, 6.3, 6.4, 6.6, 6.7, 6.9).
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_strings.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_value_widgets.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/math/view_2d.hpp"
#include "src/packaging/vfs.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/animation_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <filesystem>
#include <random>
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

/// An entry list (actions, options, gradient keys) from @p entries.
dynamic_ptr list_of(const std::vector<std::shared_ptr<dynamic>>& entries) {
  auto list = std::make_shared<dynamic>();
  for (std::size_t i = 0; i < entries.size(); ++i)
    (*list)[bdg::bison::key_t{static_cast<std::uint32_t>(i)}] = dynamic_ptr{entries[i]};
  return dynamic_ptr{list};
}

std::shared_ptr<dynamic> entry(std::initializer_list<std::pair<const char*, field>> fields) {
  auto d = std::make_shared<dynamic>();
  for (const auto& [name, value] : fields) {
    register_key_name(hash(name), name);
    (*d)[bdg::bison::key_t{name}] = value;
  }
  return d;
}

/// A ConstantLayerUnits canvas (400 x 300 units, origin at the centre, y
/// down) over an 800 x 600 view at zoom 2: canvas (x, y) is screen
/// (400 + 2x, 300 + 2y).
class UiValuesTest : public ::testing::Test {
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
    for (const char* channel : {"ui_value_changed", "ui_value_committed"}) {
      events->subscribe(bdg::bison::key_t{channel}, [this, channel](const event& e) {
        std::string v;
        if (const field* f = e.params ? e.params->findField("value"_key) : nullptr) {
          if (f->is<bool>())
            v = f->as<bool>() ? "true" : "false";
          else if (f->is<float>())
            v = std::to_string(static_cast<int>(f->as<float>() * 100.0f + 0.5f));
          else if (f->is<std::string>())
            v = f->as<std::string>();
        }
        log.push_back(std::string{channel == std::string{"ui_value_changed"} ? "changed:" : "committed:"} +
                      names[e.source_id.id] + "=" + v);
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

  /// A child of @p parent with a rect at @p centre of @p size.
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

  /// A child that fills @p parent (anchors 0..1), for fills.
  std::shared_ptr<object> add_fill(object& parent, const std::string& name) {
    auto obj = add(parent, name, {0.0f, 0.0f}, {0.0f, 0.0f});
    rect_of(name)->set_anchors({0.0f, 0.0f}, {1.0f, 1.0f});
    rect_of(name)->set_offsets({0.0f, 0.0f}, {0.0f, 0.0f});
    return obj;
  }

  template <typename T>
  T* attach(object& obj, const char* cls) {
    auto c = dynamic::instantiate<T>("genie"_key, bdg::bison::key_t{cls});
    obj.set_component(bdg::bison::key_t{cls}, as_ptr(c));
    return c.get();
  }

  ui_rect_component* rect_of(const std::string& name) {
    return dynamic_cast<ui_rect_component*>(objects.at(name)->find_component("UiRectComponent"_key));
  }
  sprite_component* mesh_of(const std::string& name) {
    return dynamic_cast<sprite_component*>(objects.at(name)->find_component("SpriteComponent"_key));
  }

  /// One frame: layout, then input.
  bool frame(const ui_nav_input& nav = {}, float dt = 1.0f / 60.0f, ui_pointer pointer = {}) {
    mgr->layout(*sc, ui_viewport{{800.0f, 600.0f}, 2.0f, {0.0f, 0.0f}, {}}, {});
    const bool consumed = mgr->process_input(*sc, base, pointer, dt, nav);
    events->dispatch();
    return consumed;
  }

  static vec2 screen(vec2 canvas_point) { return {400.0f + 2.0f * canvas_point.x, 300.0f + 2.0f * canvas_point.y}; }

  /// A press and release at canvas point @p at.
  void click(vec2 at) {
    frame({}, 0.016f, ui_pointer{true, screen(at), true});
    frame({}, 0.016f, ui_pointer{true, screen(at), false});
  }

  void nav(vec2 dir) {
    ui_nav_input n;
    n.navigate = dir;
    frame(n);
    frame();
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

} // namespace

// ── Toggles ─────────────────────────────────────────────────────────────────

TEST_F(UiValuesTest, ToggleFlipsOnClickAndShowsItsCheckmarkAndImage) {
  auto box = add(*canvas, "Check", {0.0f, 0.0f}, {40.0f, 40.0f});
  add(*box, "Mark", {0.0f, 0.0f}, {20.0f, 20.0f});
  auto* t = attach<ui_toggle_component>(*box, "UiToggleComponent");
  (*t)["checkmark"_key] = std::string{"Mark"};
  (*t)["on_image"_key] = std::string{"ui.atlas#on"};
  (*t)["off_image"_key] = std::string{"ui.atlas#off"};
  frame();
  EXPECT_FALSE(objects["Mark"]->visible());
  EXPECT_EQ(mesh_of("Check")->image(), "ui.atlas#off");

  click({0.0f, 0.0f});
  EXPECT_TRUE(t->is_on());
  frame();
  EXPECT_TRUE(objects["Mark"]->visible());
  EXPECT_EQ(mesh_of("Check")->image(), "ui.atlas#on");
  click({0.0f, 0.0f});
  EXPECT_FALSE(t->is_on());
  EXPECT_EQ(log, (std::vector<std::string>{"changed:Check=true", "changed:Check=false"}));

  // A write from outside (a binding, a script) updates the look only.
  (*t)["is_on"_key] = true;
  frame();
  EXPECT_TRUE(objects["Mark"]->visible());
  EXPECT_EQ(log.size(), 2U) << "no on_changed for a source write";
}

TEST_F(UiValuesTest, RadioGroupKeepsOneOnUnlessAllowNone) {
  auto radio = add(*canvas, "Radio", {0.0f, 0.0f}, {300.0f, 60.0f});
  auto* group = attach<ui_toggle_group_component>(*radio, "UiToggleGroupComponent");
  std::vector<ui_toggle_component*> r;
  for (int i = 0; i < 2; ++i) {
    auto o = add(*radio, "R" + std::to_string(i + 1), {i * 100.0f - 50.0f, 0.0f}, {40.0f, 40.0f});
    r.push_back(attach<ui_toggle_component>(*o, "UiToggleComponent"));
    (*r.back())["group"_key] = std::string{".."};
  }
  frame();
  EXPECT_TRUE(r[0]->is_on()) << "allow_none off: the first is turned on";
  EXPECT_EQ(group->value(), "R1");

  click({50.0f, 0.0f}); // R2
  EXPECT_TRUE(r[1]->is_on());
  EXPECT_FALSE(r[0]->is_on());
  EXPECT_EQ(group->value(), "R2");
  click({50.0f, 0.0f});
  EXPECT_TRUE(r[1]->is_on()) << "a radio button does not turn itself off";
  EXPECT_TRUE(std::find(log.begin(), log.end(), "changed:Radio=R2") != log.end());

  (*group)["value"_key] = std::string{"R1"}; // a binding writes the group
  frame();
  EXPECT_TRUE(r[0]->is_on());
  EXPECT_FALSE(r[1]->is_on());

  (*group)["allow_none"_key] = true;
  click({-50.0f, 0.0f});
  EXPECT_FALSE(r[0]->is_on());
  EXPECT_EQ(group->value(), "");
}

TEST_F(UiValuesTest, TabsShowTheirPagesAndPageWithShoulders) {
  auto tabs = add(*canvas, "Tabs", {0.0f, -100.0f}, {300.0f, 40.0f});
  auto* group = attach<ui_toggle_group_component>(*tabs, "UiToggleGroupComponent");
  (*group)["pages"_key] = true;
  std::vector<ui_toggle_component*> t;
  for (int i = 0; i < 3; ++i) {
    const std::string n = std::to_string(i + 1);
    auto o = add(*tabs, "T" + n, {i * 100.0f - 100.0f, 0.0f}, {80.0f, 30.0f});
    t.push_back(attach<ui_toggle_component>(*o, "UiToggleComponent"));
    (*t.back())["group"_key] = std::string{".."};
    (*t.back())["page"_key] = std::string{"../../P" + n};
    add(*canvas, "P" + n, {0.0f, 50.0f}, {300.0f, 100.0f});
  }
  frame();
  EXPECT_TRUE(objects["P1"]->visible());
  EXPECT_FALSE(objects["P2"]->visible());
  EXPECT_FALSE(objects["P3"]->visible());

  ui_nav_input next;
  next.page_next = true;
  frame(next);
  frame(next); // held: one page
  frame();
  EXPECT_TRUE(t[1]->is_on());
  EXPECT_FALSE(objects["P1"]->visible());
  EXPECT_TRUE(objects["P2"]->visible());

  ui_nav_input prev;
  prev.page_prev = true;
  frame(prev);
  frame();
  frame(prev);
  frame();
  EXPECT_TRUE(t[2]->is_on()) << "wraps from the first tab to the last";
  EXPECT_TRUE(objects["P3"]->visible());
  EXPECT_EQ(group->value(), "T3");
}

// ── Selector ────────────────────────────────────────────────────────────────

TEST_F(UiValuesTest, SelectorStepsStopsAtTheEndsAndShowsTheOptionLabel) {
  auto sel = add(*canvas, "Sel", {0.0f, 0.0f}, {200.0f, 40.0f});
  auto label = add(*sel, "Label", {0.0f, 0.0f}, {100.0f, 30.0f});
  attach<text_component>(*label, "TextComponent");
  auto prev = add(*sel, "Prev", {-80.0f, 0.0f}, {30.0f, 30.0f});
  auto next = add(*sel, "Next", {80.0f, 0.0f}, {30.0f, 30.0f});
  auto* prev_b = attach<ui_button_component>(*prev, "UiButtonComponent");
  auto* next_b = attach<ui_button_component>(*next, "UiButtonComponent");
  (*prev_b)["nav_mode"_key] = "None"_key;
  (*next_b)["nav_mode"_key] = "None"_key;
  auto* s = attach<ui_selector_component>(*sel, "UiSelectorComponent");
  (*s)["options"_key] = list_of({entry({{"label", field{std::string{"$$EASY"}}}, {"value", field{std::string{"easy"}}}}),
      entry({{"label", field{std::string{"Normal"}}}, {"value", field{std::string{"normal"}}}}),
      entry({{"label", field{std::string{"Hard"}}}})});
  (*s)["wrap"_key] = false;
  (*s)["prev_button"_key] = std::string{"Prev"};
  (*s)["next_button"_key] = std::string{"Next"};
  frame();
  auto* text = dynamic_cast<text_component*>(label->find_component("TextComponent"_key));
  EXPECT_EQ(text->get_as<std::string>("text"_key), "$$EASY") << "the key is kept: a language switch re-translates it";
  EXPECT_EQ(s->get_as<std::string>("value"_key), "easy");
  EXPECT_FALSE(prev_b->interactable()) << "no previous option without wrap";

  mgr->set_focus(*sc, sel.get(), true);
  frame();
  nav({1.0f, 0.0f});
  EXPECT_EQ(s->index(), 1);
  nav({1.0f, 0.0f});
  EXPECT_EQ(s->index(), 2);
  EXPECT_EQ(s->get_as<std::string>("value"_key), "2") << "the value defaults to the index";
  EXPECT_EQ(text->get_as<std::string>("text"_key), "Hard");
  nav({1.0f, 0.0f});
  EXPECT_EQ(s->index(), 2) << "stops at the end";
  EXPECT_FALSE(next_b->interactable());
  EXPECT_EQ(mgr->focused_id(), sel->id().id) << "left/right do not move the focus off a selector";

  click({-80.0f, 0.0f}); // the "<" button
  EXPECT_EQ(s->index(), 1);
  EXPECT_EQ(log.back(), "changed:Sel=normal");

  (*s)["value"_key] = std::string{"easy"}; // bound by value
  frame();
  EXPECT_EQ(s->index(), 0);

  (*s)["wrap"_key] = true;
  mgr->set_focus(*sc, sel.get(), true); // the click hid the focus
  nav({-1.0f, 0.0f});
  EXPECT_EQ(s->index(), 2) << "wraps";
}

TEST_F(UiValuesTest, LanguageSelectorListsLanguagesAndLabelsRetranslate) {
  namespace fs = std::filesystem;
  std::random_device rd;
  const fs::path root = fs::temp_directory_path() / ("genie_ui_values_l10n_" + std::to_string(rd()));
  fs::create_directories(root / "i18n");
  std::string error;
  for (const auto& [lang, easy] : {std::pair{"en", "Easy"}, std::pair{"es", "Facil"}}) {
    baked::string_table_record t;
    t.language = lang;
    t.entries = {{"EASY", easy}};
    ASSERT_TRUE(baked::write_file(root / "i18n" / (std::string{lang} + ".strings"), baked::encode_string_table(t),
                                  error));
  }
  baked::language_index_record index;
  index.default_language = "en";
  index.languages = {{"en", "English"}, {"es", "Espanol"}};
  ASSERT_TRUE(baked::write_file(root / "i18n" / "strings.languages", baked::encode_language_index(index), error));
  auto l10n = localization_manager::instantiate(std::make_shared<file_system>(root), events);
  ui_action_services svc;
  svc.localization = l10n;
  mgr->set_action_services(svc);

  auto langs = add(*canvas, "Lang", {0.0f, -60.0f}, {200.0f, 40.0f});
  auto lang_label = add(*langs, "LangLabel", {0.0f, 0.0f}, {100.0f, 30.0f});
  auto* lang_text = attach<text_component>(*lang_label, "TextComponent");
  auto* ls = attach<ui_selector_component>(*langs, "UiSelectorComponent");
  (*ls)["options_source"_key] = "Languages"_key;
  auto diff = add(*canvas, "Diff", {0.0f, 60.0f}, {200.0f, 40.0f});
  auto diff_label = add(*diff, "DiffLabel", {0.0f, 0.0f}, {100.0f, 30.0f});
  auto* diff_text = attach<text_component>(*diff_label, "TextComponent");
  auto* ds = attach<ui_selector_component>(*diff, "UiSelectorComponent");
  (*ds)["options"_key] = list_of({entry({{"label", field{std::string{"$$EASY"}}}})});
  frame();
  EXPECT_EQ(lang_text->get_as<std::string>("text"_key), "English") << "each language in its own name";
  EXPECT_EQ(diff_text->display_text(l10n.get()), "Easy");

  mgr->set_focus(*sc, langs.get(), true);
  nav({1.0f, 0.0f});
  EXPECT_EQ(ls->get_as<std::string>("value"_key), "es");
  EXPECT_EQ(lang_text->get_as<std::string>("text"_key), "Espanol");
  l10n->set_language(ls->get_as<std::string>("value"_key)); // what a SetLanguage action does
  frame();
  EXPECT_EQ(diff_text->display_text(l10n.get()), "Facil") << "the option label follows the language";
  l10n.reset();
  std::error_code ec;
  fs::remove_all(root, ec);
}

// ── Slider ──────────────────────────────────────────────────────────────────

class UiSliderTest : public UiValuesTest {
 protected:
  void SetUp() override {
    UiValuesTest::SetUp();
    auto obj = add(*canvas, "Vol", {0.0f, 0.0f}, {200.0f, 20.0f});
    add_fill(*obj, "Fill");
    add(*obj, "Handle", {0.0f, 0.0f}, {10.0f, 20.0f});
    slider = attach<ui_slider_component>(*obj, "UiSliderComponent");
    (*slider)["max"_key] = 10.0f;
    (*slider)["step"_key] = 1.0f;
    (*slider)["fill"_key] = std::string{"Fill"};
    (*slider)["handle"_key] = std::string{"Handle"};
    auto label = add(*canvas, "VolLabel", {0.0f, 50.0f}, {100.0f, 20.0f});
    attach<text_component>(*label, "TextComponent");
    (*slider)["value_label"_key] = std::string{"../VolLabel"};
    frame();
  }

  std::string label_text() {
    return objects["VolLabel"]->find_component("TextComponent"_key)->get_as<std::string>("text"_key);
  }

  ui_slider_component* slider = nullptr;
};

TEST_F(UiSliderTest, DraggingJumpsSnapsAndCommitsOnce) {
  frame({}, 0.016f, ui_pointer{true, screen({0.0f, 0.0f}), true});
  EXPECT_FLOAT_EQ(slider->value(), 5.0f) << "Jump: the press sets the value";
  frame({}, 0.016f, ui_pointer{true, screen({52.0f, 0.0f}), true});
  EXPECT_FLOAT_EQ(slider->value(), 8.0f) << "0.76 of 10 snaps to 8";
  frame({}, 0.016f, ui_pointer{true, screen({300.0f, 0.0f}), true});
  EXPECT_FLOAT_EQ(slider->value(), 10.0f) << "clamped past the end";
  frame({}, 0.016f, ui_pointer{true, screen({300.0f, 0.0f}), false});
  frame();
  EXPECT_EQ(log, (std::vector<std::string>{"changed:Vol=500", "changed:Vol=800", "changed:Vol=1000",
                     "committed:Vol=1000"}));
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 1.0f, 1e-5f);
  EXPECT_NEAR(rect_of("Handle")->spec().anchor_min.x, 1.0f, 1e-5f);
  EXPECT_EQ(label_text(), "10");
}

TEST_F(UiSliderTest, StepTrackClickMovesOneStepTowardsThePress) {
  (*slider)["track_click"_key] = "Step"_key;
  (*slider)["value"_key] = 2.0f;
  frame();
  click({90.0f, 0.0f});
  EXPECT_FLOAT_EQ(slider->value(), 3.0f);
  click({-90.0f, 0.0f});
  EXPECT_FLOAT_EQ(slider->value(), 2.0f);
}

TEST_F(UiSliderTest, NavigationStepsAndCommitsWhenItStops) {
  mgr->set_focus(*sc, objects["Vol"], true);
  frame();
  ui_nav_input right;
  right.navigate = {1.0f, 0.0f};
  frame(right, 0.0f);
  EXPECT_FLOAT_EQ(slider->value(), 1.0f);
  frame(right, 0.45f); // repeat after 0.4 s
  EXPECT_FLOAT_EQ(slider->value(), 2.0f);
  EXPECT_TRUE(std::count_if(log.begin(), log.end(), [](const std::string& l) { return l.rfind("committed", 0) == 0; }) ==
              0);
  frame();
  EXPECT_EQ(log.back(), "committed:Vol=200") << "once, when navigation stops";
  EXPECT_EQ(mgr->focused_id(), objects["Vol"]->id().id);
}

TEST_F(UiSliderTest, AllFourDirectionsPlaceTheFill) {
  (*slider)["value"_key] = 2.0f;
  frame();
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 0.2f, 1e-5f);
  (*slider)["direction"_key] = "RightToLeft"_key;
  frame();
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_min.x, 0.8f, 1e-5f);
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 1.0f, 1e-5f);
  (*slider)["direction"_key] = "TopToBottom"_key;
  frame();
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.y, 0.2f, 1e-5f);
  (*slider)["direction"_key] = "BottomToTop"_key;
  frame();
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_min.y, 0.8f, 1e-5f);
  EXPECT_NEAR(rect_of("Handle")->spec().anchor_min.y, 0.8f, 1e-5f);
  // A fill image with a fill method uses fill_amount instead.
  (*mesh_of("Fill"))["fill_method"_key] = "Vertical"_key;
  (*slider)["value"_key] = 7.0f;
  frame();
  EXPECT_NEAR(mesh_of("Fill")->get_as<float>("fill_amount"_key), 0.7f, 1e-5f);
}

TEST_F(UiSliderTest, PercentFormatAndSettingsBindingRunNoActionsOnSourceWrites) {
  (*slider)["value_format"_key] = std::string{"percent"};
  auto settings = settings_store::instantiate({});
  settings->set("audio.music_volume", field{4.0f});
  ui_binding_services svc;
  svc.settings = settings;
  mgr->set_binding_services(svc);
  register_key_name(hash("value_binding"), "value_binding");
  (*slider)["value_binding"_key] = std::string{"settings:audio.music_volume"};
  mgr->update_bindings(*sc, 0.016f);
  frame();
  EXPECT_FLOAT_EQ(slider->value(), 4.0f);
  EXPECT_EQ(label_text(), "40%");
  EXPECT_TRUE(log.empty()) << "a source write fires no on_changed";

  mgr->set_focus(*sc, objects["Vol"], true);
  nav({1.0f, 0.0f});
  mgr->update_bindings(*sc, 0.016f);
  EXPECT_FLOAT_EQ(settings->get("audio.music_volume")->as<float>(), 5.0f) << "two-way: the widget writes back";
}

// ── Scrollbar ───────────────────────────────────────────────────────────────

TEST_F(UiValuesTest, ScrollbarDragsItsHandleAndPagesOnTrackClicks) {
  auto obj = add(*canvas, "Bar", {0.0f, 0.0f}, {20.0f, 200.0f});
  add(*obj, "Thumb", {0.0f, 0.0f}, {20.0f, 0.0f});
  auto* bar = attach<ui_scrollbar_component>(*obj, "UiScrollbarComponent");
  (*bar)["direction"_key] = "TopToBottom"_key;
  (*bar)["size"_key] = 0.25f;
  (*bar)["handle"_key] = std::string{"Thumb"};
  frame();
  EXPECT_NEAR(rect_of("Thumb")->spec().anchor_max.y, 0.25f, 1e-5f);
  click({0.0f, 90.0f}); // below the handle: one page down
  EXPECT_NEAR(bar->value(), 0.25f / 0.75f, 1e-4f);
  // Drag the handle (now over [0.25, 0.5] of the track) down by 0.25.
  frame({}, 0.016f, ui_pointer{true, screen({0.0f, -25.0f}), true});
  frame({}, 0.016f, ui_pointer{true, screen({0.0f, 25.0f}), true});
  frame({}, 0.016f, ui_pointer{true, screen({0.0f, 25.0f}), false});
  EXPECT_NEAR(bar->value(), 0.5f / 0.75f, 1e-4f);
}

// ── Progress bar ────────────────────────────────────────────────────────────

TEST_F(UiValuesTest, ProgressBarSmoothsTrailsAndColoursByGradient) {
  auto obj = add(*canvas, "HP", {0.0f, 0.0f}, {200.0f, 20.0f});
  add_fill(*obj, "Trail");
  add_fill(*obj, "Fill");
  auto* bar = attach<ui_progress_bar_component>(*obj, "UiProgressBarComponent");
  (*bar)["value"_key] = 1.0f;
  (*bar)["fill"_key] = std::string{"Fill"};
  (*bar)["delayed_fill"_key] = std::string{"Trail"};
  (*bar)["smoothing"_key] = 0.2f;
  (*bar)["delay"_key] = 0.3f;
  (*bar)["catch_up_speed"_key] = 1.0f;
  (*bar)["gradient"_key] =
      list_of({entry({{"at", field{0.0f}}, {"color", field{std::vector<float>{1.0f, 0.0f, 0.0f, 1.0f}}}}),
          entry({{"at", field{1.0f}}, {"color", field{std::vector<float>{0.0f, 1.0f, 0.0f, 1.0f}}}})});
  frame({}, 0.0f);
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 1.0f, 1e-5f);

  (*bar)["value"_key] = 0.5f;
  frame({}, 0.1f);
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 0.75f, 1e-4f) << "halfway through the smoothing";
  EXPECT_NEAR(rect_of("Trail")->spec().anchor_max.x, 1.0f, 1e-4f) << "the trail waits";
  frame({}, 0.1f);
  EXPECT_NEAR(rect_of("Fill")->spec().anchor_max.x, 0.5f, 1e-4f);
  const color4 c = mesh_of("Fill")->color();
  EXPECT_NEAR(c.r, 0.5f, 1e-4f);
  EXPECT_NEAR(c.g, 0.5f, 1e-4f);
  frame({}, 0.1f); // 0.3 s: the delay is over
  frame({}, 0.2f);
  EXPECT_NEAR(rect_of("Trail")->spec().anchor_max.x, 0.8f, 1e-4f) << "catching up at 1 bar per second";
  frame({}, 1.0f);
  EXPECT_NEAR(rect_of("Trail")->spec().anchor_max.x, 0.5f, 1e-4f) << "stops at the fill";
  (*bar)["value"_key] = 0.9f;
  (*bar)["smoothing"_key] = 0.0f;
  frame({}, 0.0f);
  EXPECT_NEAR(rect_of("Trail")->spec().anchor_max.x, 0.9f, 1e-4f) << "a rise snaps the trail up";
}

TEST(UiValueFormat, FormatsNumbersPercentAndMax) {
  EXPECT_EQ(ui_format_value("{0}", 3.0f, 10.0f, 0.3f), "3");
  EXPECT_EQ(ui_format_value("{0}/{1}", 2.5f, 10.0f, 0.25f), "2.5/10");
  EXPECT_EQ(ui_format_value("percent", 0.0f, 1.0f, 0.456f), "46%");
  EXPECT_EQ(ui_format_value("HP {0}", 0.126f, 1.0f, 0.126f), "HP 0.13");
}

// ── Interactable target, label and animation (DESIGN 6.1) ───────────────────

TEST_F(UiValuesTest, TransitionsShowOnTheTargetLabelAndAnimation) {
  auto obj = add(*canvas, "Btn", {0.0f, 0.0f}, {100.0f, 40.0f});
  add(*obj, "Bg", {0.0f, 0.0f}, {100.0f, 40.0f});
  auto label = add(*obj, "Text", {0.0f, 0.0f}, {80.0f, 30.0f});
  auto* text = attach<text_component>(*label, "TextComponent");
  auto* anim = attach<animation_component>(*objects["Bg"], "AnimationComponent");
  auto* b = attach<ui_button_component>(*obj, "UiButtonComponent");
  (*b)["target"_key] = std::string{"Bg"};
  (*b)["transition"_key] = "ColorTint"_key;
  (*b)["fade_time"_key] = 0.0f;
  (*b)["label_colors"_key] = true;
  (*b)["state_animations"_key] = true;
  (*b)["interactable"_key] = false;
  frame();
  EXPECT_NEAR(mesh_of("Bg")->color().a, 0.5f, 1e-4f) << "Disabled tint on the target";
  EXPECT_NEAR(mesh_of("Btn")->color().a, 1.0f, 1e-4f) << "not on the widget's own mesh";
  EXPECT_NEAR(text->color().a, 0.5f, 1e-4f) << "and on the label";
  auto requests = anim->take_requests();
  ASSERT_FALSE(requests.empty());
  EXPECT_EQ(requests.back().name, "disabled");
}
