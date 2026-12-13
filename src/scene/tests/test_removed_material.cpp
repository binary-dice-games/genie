// MIT License © 2026 Binary Dice Games
/// @file test_removed_material.cpp
/// @brief Content saved before spec/42_sprite_surface removed
///        `MaterialComponent` still loads (DESIGN D4), and the removed
///        material classes stay gone from `src/`. Only this file and the
///        registry's key-name entry (D4) may name them.
#include <gtest/gtest.h>

#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

class RemovedMaterialTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    genie::log_clear();
    dir_ = std::filesystem::temp_directory_path() /
        (std::string{"genie_removed_material_"} + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::remove_all(dir_);
    std::filesystem::create_directories(dir_);
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  /// @brief Warnings logged so far that name `MaterialComponent`.
  static size_t material_warnings() {
    genie::log_filter f;
    f.min_level = genie::log_level::warning;
    f.text = "MaterialComponent";
    return genie::log_snapshot(f).size();
  }

  std::filesystem::path dir_;
};

} // namespace

TEST_F(RemovedMaterialTest, AnOldSceneLoadsWithAWarningAndKeepsItsOtherComponents) {
  // A scene as an older build saved it: a mesh plus a MaterialComponent.
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Hero");
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 16.0f;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto old = dynamic_ptr{bdg::bison::key_t{"MaterialComponent"}, {}};
  (*old)["material_name"_key] = std::string{"materials/hero.mat"};
  obj->set_component(bdg::bison::key_t{"MaterialComponent"}, old);
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("old.scene", dir_);

  genie::log_clear();
  auto loaded = genie::scene::load("old.scene", dir_);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(material_warnings(), 1u);

  genie::object* hero = nullptr;
  loaded->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object& o) { hero = &o; });
  });
  ASSERT_NE(hero, nullptr);
  auto* loaded_mesh = dynamic_cast<genie::sprite_component*>(hero->find_component("SpriteComponent"_key));
  ASSERT_NE(loaded_mesh, nullptr);
  EXPECT_FLOAT_EQ((*loaded_mesh)["width"_key].as<float>(), 16.0f);
  // Kept as inactive data, not as a component.
  EXPECT_EQ(hero->find_component(bdg::bison::key_t{"MaterialComponent"}), nullptr);
}

TEST_F(RemovedMaterialTest, AnOldPrefabSkipsTheMaterialWithAWarning) {
  const auto root = genie::from_prefab_text(R"({"genie_prefab": 1, "root": {"class": "Object",
      "fields": {"name": "Crate"},
      "components": [{"class": "MaterialComponent", "fields": {"material_name": "materials/crate.mat"}},
                     {"class": "SpriteComponent", "fields": {"width": 8}}],
      "children": []}})");
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(material_warnings(), 1u);
  ASSERT_NE(root->find_component("SpriteComponent"_key), nullptr);
  EXPECT_EQ(root->find_component(bdg::bison::key_t{"MaterialComponent"}), nullptr);
}

TEST(RemovedMaterialSources, NoSourceFileNamesTheMaterialClasses) {
  namespace fs = std::filesystem;
  const fs::path src = fs::path{GENIE_SOURCE_DIR} / "src";
  ASSERT_TRUE(fs::is_directory(src));
  // Built from pieces so this file does not match itself.
  const std::vector<std::string> needles = {std::string{"material"} + "_asset",
      std::string{"Material"} + "Component", std::string{"material"} + "_component",
      std::string{"Material"} + "Asset"};
  for (const auto& entry : fs::recursive_directory_iterator(src)) {
    if (!entry.is_regular_file())
      continue;
    const auto ext = entry.path().extension().string();
    if (ext != ".cpp" && ext != ".hpp" && ext != ".h" && ext != ".py" && ext != ".txt")
      continue;
    // This test, and the registry keeping the class's name for the warning.
    const auto name = entry.path().filename();
    if (name == "test_removed_material.cpp" || name == "genie_registry.cpp")
      continue;
    std::ifstream in(entry.path(), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (const auto& needle : needles)
      EXPECT_EQ(text.find(needle), std::string::npos) << entry.path() << " names " << needle;
  }
}
