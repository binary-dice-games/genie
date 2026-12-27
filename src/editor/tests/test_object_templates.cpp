// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/object_templates.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

using namespace bdg::bison;
namespace genie = bdg::genie;

// ── Parsing ──────────────────────────────────────────────────────────────────

TEST(ObjectTemplatesParse, BuiltInSetHasTheCommonObjects) {
  auto templates = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto has = [&](const char* name) {
    return std::any_of(templates.begin(), templates.end(), [&](const auto& t) { return t.name == name; });
  };
  for (const char* name : {"Empty", "Sprite", "Text", "Point Light", "Viewer", "Sound Emitter", "Camera"})
    EXPECT_TRUE(has(name)) << name;
}

TEST(ObjectTemplatesParse, SpriteTemplateIsAPoseAndAMesh) {
  // The sprite's image is a field of its SpriteComponent (spec/42_sprite_surface).
  const std::string json = genie::builtin_object_templates_json();
  auto sprite = json.find("\"Sprite\"");
  ASSERT_NE(sprite, std::string::npos);
  const std::string entry = json.substr(sprite, json.find("\"Text\"", sprite) - sprite);
  EXPECT_NE(entry.find("SpriteComponent"), std::string::npos);
  EXPECT_NE(entry.find("PoseComponent"), std::string::npos);
}

TEST(ObjectTemplatesParse, MalformedJsonYieldsNothing) {
  EXPECT_TRUE(genie::parse_object_templates("{ not json").empty());
  EXPECT_TRUE(genie::parse_object_templates("{\"templates\": 3}").empty());
}

TEST(ObjectTemplatesParse, EntriesWithoutANameAreSkipped) {
  auto t = genie::parse_object_templates(R"({"templates":[{"category":"X"},{"name":"Ok"}]})");
  ASSERT_EQ(t.size(), 1u);
  EXPECT_EQ(t[0].name, "Ok");
  EXPECT_EQ(t[0].category, "General");
}

TEST(ObjectTemplatesParse, AFileInTheProjectDirReplacesTheBuiltIns) {
  auto dir = std::filesystem::temp_directory_path() / "genie_templates_test";
  std::filesystem::create_directories(dir / "editor");
  {
    std::ofstream out(dir / "editor" / "object_templates.json");
    out << R"({"templates":[{"name":"Custom Thing","category":"Mine"}]})";
  }
  auto templates = genie::load_object_templates(dir);
  ASSERT_EQ(templates.size(), 1u);
  EXPECT_EQ(templates[0].name, "Custom Thing");
  std::filesystem::remove_all(dir);

  EXPECT_GT(genie::load_object_templates(dir).size(), 1u); // file gone: built-ins
}

TEST(ObjectTemplatesParse, NoProjectUsesTheBuiltIns) {
  EXPECT_EQ(genie::load_object_templates({}).size(),
      genie::parse_object_templates(genie::builtin_object_templates_json()).size());
}

// ── Instantiation ────────────────────────────────────────────────────────────

class ObjectTemplatesTest : public genie::test::GenieSessionTest {
 protected:
  void SetUp() override {
    genie::test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }

  const genie::object_template& find(const std::vector<genie::object_template>& all, const char* name) {
    return *std::find_if(all.begin(), all.end(), [&](const auto& t) { return t.name == name; });
  }
};

TEST_F(ObjectTemplatesTest, TextTemplateCreatesAnObjectWithConfiguredComponents) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto ref = genie::instantiate_object_template(
      *ctx_, find(all, "Text"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  auto* obj = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "Text");
  auto* text = dynamic_cast<genie::text_component*>(obj->find_component("TextComponent"_key));
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(text->text(), "Text");
  EXPECT_FLOAT_EQ(text->font_size(), 24.0f);
  EXPECT_NE(obj->find_component("PoseComponent"_key), nullptr);
}

TEST_F(ObjectTemplatesTest, EnumAndColorFieldsConvert) {
  auto templates = genie::parse_object_templates(
      R"({"templates":[{"name":"Red Cam","components":[
          {"class":"CameraComponent","fields":{"priority":3,"background_color":"#FF0000","clear_flags":"DontClear"}}]}]})");
  ASSERT_EQ(templates.size(), 1u);
  auto ref = genie::instantiate_object_template(*ctx_, templates[0], "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  auto* cam = dynamic_cast<genie::camera_component*>(
      genie::resolve_object(*ctx_, *ref)->find_component("CameraComponent"_key));
  ASSERT_NE(cam, nullptr);
  EXPECT_EQ(cam->priority(), 3);
  EXPECT_FALSE(cam->clears());
  EXPECT_FLOAT_EQ(cam->background_color().r, 1.0f);
}

TEST_F(ObjectTemplatesTest, UnknownComponentsAndFieldsAreSkippedNotFatal) {
  auto templates = genie::parse_object_templates(
      R"({"templates":[{"name":"Odd","components":[{"class":"NopeComponent"},
          {"class":"TextComponent","fields":{"no_such_field":1,"text":"hi"}}]}]})");
  auto ref = genie::instantiate_object_template(*ctx_, templates[0], "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  auto* text = dynamic_cast<genie::text_component*>(
      genie::resolve_object(*ctx_, *ref)->find_component("TextComponent"_key));
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(text->text(), "hi");
}

TEST_F(ObjectTemplatesTest, CreatingFromATemplateIsOneUndoStep) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto ref = genie::instantiate_object_template(*ctx_, find(all, "Point Light"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  ASSERT_NE(genie::resolve_object(*ctx_, *ref), nullptr);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, *ref), nullptr); // object, components and fields gone together
  EXPECT_FALSE(ctx_->editor_manager->undo(*ctx_));        // nothing else was pushed
}

// ── Camera component ─────────────────────────────────────────────────────────

TEST_F(ObjectTemplatesTest, CameraTemplateRegistersWithUnityStyleDefaults) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto ref = genie::instantiate_object_template(*ctx_, find(all, "Camera"), "Demo"_key, "L"_key, std::nullopt);
  auto* cam = dynamic_cast<genie::camera_component*>(
      genie::resolve_object(*ctx_, *ref)->find_component("CameraComponent"_key));
  ASSERT_NE(cam, nullptr);
  EXPECT_TRUE(cam->enabled());
  EXPECT_EQ(cam->priority(), 0);
  EXPECT_FLOAT_EQ(cam->orthographic_size(), 360.0f);
  EXPECT_TRUE(cam->clears());
  EXPECT_FLOAT_EQ(cam->gamma(), 1.0f);
  EXPECT_FLOAT_EQ(cam->exposure(), 1.0f);
}

// ── GameShell ────────────────────────────────────────────────────────────────

#include "src/editor/game_shell.hpp"

#include <ui/ui_element.hpp>

TEST_F(ObjectTemplatesTest, GameShellShowsOnlyAGameViewport) {
  auto proxy = client_->instantiate("genie"_key, "GameShell"_key).get();
  dynamic params;
  params["scene"_key] = std::string{"Demo"};
  proxy.set(std::move(params)).get();

  int viewports = 0;
  for (const auto& [path, elem] : ctx_->ui_objects) {
    if (!elem)
      continue;
    const auto cls = elem->class_key();
    if (cls == "Viewport"_key) {
      ++viewports;
      EXPECT_TRUE(elem->get_as<bool>("game_view"_key, false));
      EXPECT_EQ(elem->get_as<std::string>("scene"_key, ""), "*"); // the active scene
    }
    // The only menu bar is the player overlay's (F12), hidden at the start.
    if (cls == "MenuBar"_key) {
      const std::string window = path.substr(0, path.rfind('.'));
      auto it = ctx_->ui_objects.find(window);
      ASSERT_TRUE(it != ctx_->ui_objects.end() && it->second) << path;
      EXPECT_EQ(it->second->get_as<std::string>("title"_key, ""), "Overlay");
      EXPECT_FALSE(it->second->get_as<bool>("visible"_key, true));
    }
  }
  EXPECT_EQ(viewports, 1);
}

TEST(ObjectTemplatesParse, BuiltInSetHasATilemap) {
  // spec/30_tilemaps step 15: Create > 2D > Tilemap.
  auto templates = genie::parse_object_templates(genie::builtin_object_templates_json());
  // One tilemap model (spec/57_one_tilemap_model): no separate volume map.
  EXPECT_EQ(std::find_if(templates.begin(), templates.end(), [](const auto& t) { return t.name == "Volume Tilemap"; }),
      templates.end());
  auto it = std::find_if(templates.begin(), templates.end(), [](const auto& t) { return t.name == "Tilemap"; });
  ASSERT_NE(it, templates.end());
  EXPECT_EQ(it->category, "2D");
  EXPECT_NE(genie::builtin_object_templates_json().find("TilemapComponent"), std::string::npos);
}

TEST_F(ObjectTemplatesTest, CullVolumeTemplateMakesAVolume) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  EXPECT_EQ(find(all, "Cull Volume").category, "Rendering");
  auto ref = genie::instantiate_object_template(*ctx_, find(all, "Cull Volume"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  auto* obj = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(obj->find_component("CullVolumeComponent"_key), nullptr);
  EXPECT_NE(obj->find_component("PoseComponent"_key), nullptr);
}

// ── Create > UI (spec/44_game_ui step 12) ───────────────────────────────────

namespace {

const genie::object_template& ui_choice(const std::string& name) {
  static std::vector<std::pair<std::string, std::vector<genie::create_choice>>> all =
      genie::object_create_choices({}, {});
  for (auto& [category, list] : all)
    if (category == "UI")
      for (auto& c : list)
        if (c.label == name)
          return c.tmpl;
  throw std::runtime_error("no UI choice " + name);
}

genie::layer* layer_named(genie::scene& sc, const std::string& name) {
  genie::layer* found = nullptr;
  sc.for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) {
    if (l.get_as<std::string>("name"_key, "") == name || k.id == bdg::bison::key_t{name}.id)
      found = &l;
  });
  return found;
}

genie::object* parent_object(genie::object& obj) {
  auto ud = std::dynamic_pointer_cast<genie::object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

} // namespace

TEST_F(ObjectTemplatesTest, UiCategoryListsEveryBuiltInWidget) {
  for (const char* name : {"Canvas", "Button", "Toggle", "Slider", "Dropdown", "Scroll View", "Text Input",
           "Tooltip", "Modal Dialog"})
    EXPECT_EQ(ui_choice(name).ui_widget, name);
}

TEST_F(ObjectTemplatesTest, EveryUiWidgetHasItsOwnEmbeddedIcon) {
  const auto dir = std::filesystem::temp_directory_path() / "genie_ui_widget_icons";
  std::filesystem::remove_all(dir);
  genie::install_editor_icons(dir);
  int widgets = 0;
  std::set<std::string> icons;
  for (const auto& [category, list] : genie::object_create_choices({}, {})) {
    if (category != "UI")
      continue;
    for (const auto& c : list) {
      ++widgets;
      icons.insert(c.icon);
      EXPECT_NE(c.icon, genie::genie_icon("object")) << c.label;
      EXPECT_TRUE(std::filesystem::exists(dir / c.icon)) << c.label << ": " << c.icon;
    }
  }
  EXPECT_GT(widgets, 0);
  EXPECT_EQ(icons.size(), static_cast<size_t>(widgets)) << "two widgets share an icon";
}

TEST_F(ObjectTemplatesTest, AUiWidgetOutsideACanvasCreatesTheUiLayerAndCanvasInOneUndoStep) {
  auto sc = ctx_->scene_manager->find("Demo"_key);
  auto ref = genie::instantiate_object_template(*ctx_, ui_choice("Button"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  genie::layer* ui = layer_named(*sc, "UI");
  ASSERT_NE(ui, nullptr) << "a world layer got a new screen-space UI layer";
  EXPECT_TRUE(ui->get_as<bool>("screen_space"_key, false));
  auto* button = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(button, nullptr);
  EXPECT_NE(button->find_component("UiButtonComponent"_key), nullptr);
  genie::object* canvas = parent_object(*button);
  ASSERT_NE(canvas, nullptr);
  EXPECT_NE(canvas->find_component("UiCanvasComponent"_key), nullptr);

  // A second widget joins the same canvas, even when a world layer is given.
  auto second = genie::instantiate_object_template(*ctx_, ui_choice("Slider"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(parent_object(*genie::resolve_object(*ctx_, *second)), canvas);
  // A widget created with a widget selected nests under it.
  auto nested = genie::instantiate_object_template(*ctx_, ui_choice("Text"), "Demo"_key, "UI"_key, *ref);
  ASSERT_TRUE(nested.has_value());
  EXPECT_EQ(parent_object(*genie::resolve_object(*ctx_, *nested)), button);

  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(layer_named(*sc, "UI"), nullptr) << "layer, canvas and button undone together";
  EXPECT_FALSE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(ctx_->editor_manager->redo(*ctx_));
  ASSERT_NE(genie::resolve_object(*ctx_, *ref), nullptr) << "redo restores the same button";
  EXPECT_NE(layer_named(*sc, "UI"), nullptr);
}

TEST_F(ObjectTemplatesTest, ACanvasGoesIntoAScreenSpaceLayerAsIs) {
  auto sc = ctx_->scene_manager->find("Demo"_key);
  (*layer_named(*sc, "L"))["screen_space"_key] = true;
  auto ref = genie::instantiate_object_template(*ctx_, ui_choice("Canvas"), "Demo"_key, "L"_key, std::nullopt);
  ASSERT_TRUE(ref.has_value());
  EXPECT_EQ(layer_named(*sc, "UI"), nullptr) << "no extra layer";
  auto* canvas = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(canvas, nullptr);
  EXPECT_EQ(parent_object(*canvas), nullptr) << "a top-level object";
  EXPECT_NE(canvas->find_component("UiCanvasComponent"_key), nullptr);
}

// ── Create under the selection ───────────────────────────────────────────────

TEST_F(ObjectTemplatesTest, CreateUnderSelectionMakesAChildOfTheSelectedObject) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto first = genie::create_under_selection(*ctx_, "Demo"_key, find(all, "Text"));
  ASSERT_TRUE(first.has_value());
  // Creating selects, so the second object goes under the first.
  auto second = genie::create_under_selection(*ctx_, "Demo"_key, find(all, "Text"));
  ASSERT_TRUE(second.has_value());
  auto loc = genie::locate_object(*ctx_, *second);
  ASSERT_TRUE(loc && loc->parent_object);
  EXPECT_EQ(*loc->parent_object, *first);
}

TEST_F(ObjectTemplatesTest, CreateUnderSelectionWithNothingSelectedUsesALayer) {
  auto all = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto ref = genie::create_under_selection(*ctx_, "Demo"_key, find(all, "Text"));
  ASSERT_TRUE(ref.has_value());
  auto loc = genie::locate_object(*ctx_, *ref);
  ASSERT_TRUE(loc.has_value());
  EXPECT_FALSE(loc->parent_object.has_value());
}
