// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/object_templates.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;

// ── Parsing ──────────────────────────────────────────────────────────────────

TEST(ObjectTemplatesParse, BuiltInSetHasTheCommonObjects) {
  auto templates = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto has = [&](const char* name) {
    return std::any_of(templates.begin(), templates.end(), [&](const auto& t) { return t.name == name; });
  };
  for (const char* name : {"Empty", "Sprite", "Text", "Point Light", "Sound Emitter", "Camera"})
    EXPECT_TRUE(has(name)) << name;
}

TEST(ObjectTemplatesParse, SpriteTemplateIsAMeshWithoutAMaterial) {
  // The sprite's image lives on its MeshComponent (spec/42_sprite_surface).
  const std::string json = genie::builtin_object_templates_json();
  auto sprite = json.find("\"Sprite\"");
  ASSERT_NE(sprite, std::string::npos);
  const std::string entry = json.substr(sprite, json.find("\"Text\"", sprite) - sprite);
  EXPECT_NE(entry.find("MeshComponent"), std::string::npos);
  EXPECT_EQ(json.find("MaterialComponent"), std::string::npos);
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

TEST_F(ObjectTemplatesTest, GameShellBuildsOnlyAGameViewport) {
  auto proxy = client_->instantiate("genie"_key, "GameShell"_key).get();
  dynamic params;
  params["scene"_key] = std::string{"Demo"};
  proxy.set(std::move(params)).get();

  int viewports = 0, menu_bars = 0;
  for (const auto& [path, elem] : ctx_->ui_objects) {
    if (!elem)
      continue;
    const auto cls = elem->class_key();
    if (cls == "Viewport"_key) {
      ++viewports;
      EXPECT_TRUE(elem->get_as<bool>("game_view"_key, false));
      EXPECT_EQ(elem->get_as<std::string>("scene"_key, ""), "*"); // the active scene
    }
    if (cls == "MenuBar"_key)
      ++menu_bars;
  }
  EXPECT_EQ(viewports, 1);
  EXPECT_EQ(menu_bars, 0); // no editor chrome
}

TEST(ObjectTemplatesParse, BuiltInSetHasATilemap) {
  // spec/30_tilemaps step 15: Create > 2D > Tilemap.
  auto templates = genie::parse_object_templates(genie::builtin_object_templates_json());
  auto it = std::find_if(templates.begin(), templates.end(), [](const auto& t) { return t.name == "Tilemap"; });
  ASSERT_NE(it, templates.end());
  EXPECT_EQ(it->category, "2D");
  EXPECT_NE(genie::builtin_object_templates_json().find("TilemapComponent"), std::string::npos);
}
