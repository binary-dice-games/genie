// MIT License © 2026 Binary Dice Games
//
// UI value bindings (spec/44_game_ui/DESIGN.md section 8.2).
#include <gtest/gtest.h>

#include "src/game_ui/ui_bindings.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <map>
#include <memory>
#include <string>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

std::shared_ptr<object> make(const std::string& name) {
  auto obj = object::create(name);
  obj->set_component("PoseComponent"_key,
      as_ptr(dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)));
  return obj;
}

text_component* add_text(object& obj) {
  auto tc = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  obj.set_component("TextComponent"_key, as_ptr(tc));
  return tc.get();
}

/// Layer "UI": Canvas > {Label (text), Button (button), Other (text)}.
class UiBindingsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    auto canvas = make("Canvas");
    canvas->set_component("UiCanvasComponent"_key,
        as_ptr(dynamic::instantiate<ui_canvas_component>("genie"_key, "UiCanvasComponent"_key)));
    auto label_obj = make("Label");
    label = add_text(*label_obj);
    auto other_obj = make("Other");
    other = add_text(*other_obj);
    auto button_obj = make("Button");
    auto bc = dynamic::instantiate<ui_button_component>("genie"_key, "UiButtonComponent"_key);
    button = bc.get();
    button_obj->set_component("UiButtonComponent"_key, as_ptr(bc));
    canvas->add_child("Label"_key, as_ptr(label_obj));
    canvas->add_child("Other"_key, as_ptr(other_obj));
    canvas->add_child("Button"_key, as_ptr(button_obj));
    lyr->add_object("Canvas"_key, as_ptr(canvas));
    sc->add_layer("UI"_key, as_ptr(lyr));

    global = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto glyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    auto stats = make("Stats");
    stats_text = add_text(*stats);
    glyr->add_object("Stats"_key, as_ptr(stats));
    global->add_layer("G"_key, as_ptr(glyr));

    settings = settings_store::instantiate({});
    ui_binding_services svc;
    svc.settings = settings;
    svc.storage = [this](const std::string& key) -> std::optional<field> {
      auto it = storage.find(key);
      if (it == storage.end())
        return std::nullopt;
      return std::optional<field>{std::in_place, it->second};
    };
    svc.global_scene = [this] { return global.get(); };
    svc.loading_progress = [this] { return progress; };
    svc.engine = [](const std::string& name) -> std::optional<field> {
      if (name == "language")
        return field{std::string{"es"}};
      return std::nullopt;
    };
    mgr = ui_manager::instantiate();
    mgr->set_binding_services(svc);
  }

  int frame(float dt = 0.02f) {
    return mgr->update_bindings(*sc, dt);
  }

  std::string text_of(const text_component* t) const {
    return t->get_as<std::string>("text"_key, "");
  }

  scene_ptr sc;
  scene_ptr global;
  text_component* label = nullptr;
  text_component* other = nullptr;
  text_component* stats_text = nullptr;
  ui_button_component* button = nullptr;
  settings_store_ptr settings;
  std::map<std::string, field> storage;
  std::optional<float> progress;
  ui_manager_ptr mgr;
};

} // namespace

TEST(UiBindingParse, SourcesAndObjectPaths) {
  auto s = parse_ui_binding("{{ settings:audio.music_volume }}");
  ASSERT_TRUE(s);
  EXPECT_EQ(s->type, ui_binding_source::kind::settings);
  EXPECT_EQ(s->key, "audio.music_volume");
  EXPECT_TRUE(s->two_way());
  auto o = parse_ui_binding("scene:/World/Boss.HealthComponent.hp");
  ASSERT_TRUE(o);
  EXPECT_EQ(o->path, "/World/Boss");
  EXPECT_EQ(o->component, "HealthComponent");
  EXPECT_EQ(o->field, "hp");
  EXPECT_FALSE(parse_ui_binding("storage:best")->two_way());
  EXPECT_FALSE(parse_ui_binding("scene:World/Boss.HealthComponent.hp")) << "scene paths are absolute";
  EXPECT_TRUE(parse_ui_binding("self:../Slider.UiSliderComponent.value"));
  EXPECT_FALSE(parse_ui_binding("self:Slider.value"));
  EXPECT_FALSE(parse_ui_binding("weather:rain"));
  EXPECT_FALSE(parse_ui_binding("no colon"));
}

TEST_F(UiBindingsTest, SettingsBindIntoBothDirections) {
  settings->set("player.name", field{std::string{"Ada"}});
  (*label)["text_binding"_key] = std::string{"{{settings:player.name}}"};
  EXPECT_EQ(frame(), 1);
  EXPECT_EQ(text_of(label), "Ada");
  EXPECT_EQ(frame(), 0) << "nothing changed: no writes";

  (*label)["text"_key] = std::string{"Grace"}; // the player edits the widget
  EXPECT_EQ(frame(), 1);
  EXPECT_EQ(settings->get("player.name")->get_as<std::string>(), "Grace");

  settings->set("player.name", field{std::string{"Linus"}}); // the source changes
  frame();
  EXPECT_EQ(text_of(label), "Linus");
}

TEST_F(UiBindingsTest, AnUnsetSettingKeepsTheWidgetValueUntilItChanges) {
  (*label)["text"_key] = std::string{"Player"}; // the authored default
  (*label)["text_binding"_key] = std::string{"{{settings:player.name}}"};
  EXPECT_EQ(frame(), 0);
  EXPECT_EQ(text_of(label), "Player");
  EXPECT_FALSE(settings->get("player.name")) << "not seeded by the default";

  (*label)["text"_key] = std::string{"Ada"}; // the player edits the widget
  EXPECT_EQ(frame(), 1);
  ASSERT_TRUE(settings->get("player.name"));
  EXPECT_EQ(settings->get("player.name")->get_as<std::string>(), "Ada");
  EXPECT_EQ(frame(), 0) << "now an ordinary two-way binding";
  EXPECT_EQ(text_of(label), "Ada");
}

TEST_F(UiBindingsTest, ValuesConvertToTheFieldType) {
  settings->set("ui.hold", field{int32_t{2}});
  (*button)["hold_time_binding"_key] = std::string{"settings:ui.hold"};
  frame();
  EXPECT_FLOAT_EQ(button->hold_time(), 2.0f);
}

TEST_F(UiBindingsTest, GlobalBindsBothWaysAndStorageOnlyReads) {
  (*stats_text)["text"_key] = std::string{"10"};
  (*label)["text_binding"_key] = std::string{"global:/G/Stats.TextComponent.text"};
  storage["best_time"] = field{std::string{"1:23"}};
  (*other)["text_binding"_key] = std::string{"storage:best_time"};
  frame();
  EXPECT_EQ(text_of(label), "10");
  EXPECT_EQ(text_of(other), "1:23");

  (*label)["text"_key] = std::string{"11"};
  (*other)["text"_key] = std::string{"0:00"};
  frame();
  EXPECT_EQ(text_of(stats_text), "11") << "global: two-way";
  EXPECT_EQ(storage["best_time"].get_as<std::string>(), "1:23") << "storage: read only";

  storage["best_time"] = field{std::string{"1:10"}};
  frame();
  EXPECT_EQ(text_of(other), "1:10");
}

TEST_F(UiBindingsTest, SelfLoadingAndEngineSources) {
  (*other)["text"_key] = std::string{"mirror me"};
  (*label)["text_binding"_key] = std::string{"self:../Other.TextComponent.text"};
  (*button)["hold_time_binding"_key] = std::string{"loading:progress"};
  (*other)["font_size_binding"_key] = std::string{"engine:fps"};
  frame(0.02f);
  EXPECT_EQ(text_of(label), "mirror me");
  EXPECT_FLOAT_EQ(button->hold_time(), 0.0f) << "idle loader: 0";
  EXPECT_NEAR(other->get_as<float>("font_size"_key, 0.0f), 50.0f, 0.01f);
  progress = 0.5f;
  frame();
  EXPECT_FLOAT_EQ(button->hold_time(), 0.5f);
}

TEST_F(UiBindingsTest, BrokenBindingsKeepTheLiteral) {
  (*label)["text"_key] = std::string{"literal"};
  (*label)["text_binding"_key] = std::string{"settings:unset.key"};
  (*other)["text"_key] = std::string{"kept"};
  (*other)["text_binding"_key] = std::string{"weather:rain"};
  EXPECT_EQ(frame(), 0);
  EXPECT_EQ(text_of(label), "literal");
  EXPECT_EQ(text_of(other), "kept");
}

TEST_F(UiBindingsTest, BindingWritesRunNoActions) {
  ui_action_services actions;
  actions.settings = settings;
  mgr->set_action_services(actions);
  auto act = std::make_shared<dynamic>(dynamic::instantiate("genie"_key, "UiAction"_key));
  (*act)["kind"_key] = field{std::string{"SetSetting"}};
  (*act)["key"_key] = field{std::string{"clicked"}};
  (*act)["value"_key] = field{true};
  auto list = std::make_shared<dynamic>();
  (*list)[std::size_t{0}] = dynamic_ptr{act};
  (*button)["on_click"_key] = dynamic_ptr{list};
  settings->set("ui.hold", field{1.0f});
  (*button)["hold_time_binding"_key] = std::string{"settings:ui.hold"};
  frame();
  EXPECT_FLOAT_EQ(button->hold_time(), 1.0f);
  EXPECT_FALSE(settings->get("clicked").has_value()) << "a source change is not a click";
}
