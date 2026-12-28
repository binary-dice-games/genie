// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include <algorithm>

#include "src/editor/editor_icons.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

// Registers two test classes once: a component with its own icon/category,
// and a subclass of it with neither (so it inherits the parent's icon).
void register_icon_test_classes() {
  static bool done = [] {
    auto proto = dynamic_ptr{"IconTestComponent"_rkey, {}};
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Icon Test"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Category>("ZZZ Icons"));
    (*proto)[dynamic::CLASS].addAttribute(attr<genie::EditorIcon>(genie::genie_icon("light"), 1000));
    dynamic::addClass(
        "genie"_key,
        std::move(proto),
        "Component"_key,
        dynamic::make_factory<genie::component>("genie"_key, "IconTestComponent"_key));
    auto sub = dynamic_ptr{"IconTestSubComponent"_rkey, {}};
    dynamic::addClass(
        "genie"_key,
        std::move(sub),
        "IconTestComponent"_key,
        dynamic::make_factory<genie::component>("genie"_key, "IconTestSubComponent"_key));
    return true;
  }();
  (void)done;
}

class EditorIconsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    register_icon_test_classes();
  }
};

} // namespace

TEST_F(EditorIconsTest, InstallWritesEveryIconReadOnly) {
  auto dir = std::filesystem::temp_directory_path() /
             ("genie_icons_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::remove_all(dir);
  genie::install_editor_icons(dir);
  auto light = dir / "genie" / "icons" / "light.png";
  ASSERT_TRUE(std::filesystem::exists(light));
  EXPECT_GT(std::filesystem::file_size(light), 0u);
  // Idempotent: a second install over existing read-only files is harmless.
  genie::install_editor_icons(dir);
  EXPECT_TRUE(std::filesystem::exists(light));
  // An icon left by an earlier build is replaced.
  const auto size = std::filesystem::file_size(light);
  std::filesystem::permissions(light, std::filesystem::perms::owner_all);
  std::ofstream(light, std::ios::binary) << "old";
  std::filesystem::permissions(light, std::filesystem::perms::owner_read);
  genie::install_editor_icons(dir);
  EXPECT_EQ(std::filesystem::file_size(light), size);
  std::filesystem::permissions(dir / "genie" / "icons", std::filesystem::perms::owner_all);
  for (auto& e : std::filesystem::directory_iterator(dir / "genie" / "icons"))
    std::filesystem::permissions(e.path(), std::filesystem::perms::owner_all);
  std::filesystem::remove_all(dir);
}

TEST_F(EditorIconsTest, ClassIconIsOwnInheritedOrFallback) {
  EXPECT_EQ(genie::class_icon("genie"_key, "IconTestComponent"_key), genie::genie_icon("light"));
  EXPECT_EQ(genie::class_icon("genie"_key, "IconTestSubComponent"_key), genie::genie_icon("light"));
  EXPECT_EQ(genie::class_icon("genie"_key, "NoSuchClass"_key, "x.png"), "x.png");
  EXPECT_EQ(genie::class_icon("genie"_key, "LightComponent"_key), genie::genie_icon("light"));
}

TEST_F(EditorIconsTest, ClassesByCategoryGroupsComponents) {
  auto groups = genie::classes_by_category("genie"_key, "Component"_key, false);
  bool found = false;
  for (auto& [cat, list] : groups) {
    for (auto& c : list) {
      EXPECT_NE(c.klass, "Component"_key);
      if (c.klass == "IconTestComponent"_key) {
        found = true;
        EXPECT_EQ(cat, "ZZZ Icons");
        EXPECT_EQ(c.label, "Icon Test");
      }
    }
  }
  EXPECT_TRUE(found);
  EXPECT_EQ(genie::class_category("genie"_key, "LightComponent"_key), "Rendering");
}

TEST_F(EditorIconsTest, ViewportIconCategoriesComeFromComponentAttributes) {
  auto categories = genie::viewport_icon_categories();
  for (const char* expected : {"Lights", "Audio", "Triggers", "Particles", "Navigation"})
    EXPECT_NE(std::find(categories.begin(), categories.end(), expected), categories.end()) << expected;
  EXPECT_TRUE(std::is_sorted(categories.begin(), categories.end()));
}

TEST_F(EditorIconsTest, ObjectIconFollowsHighestPriorityComponent) {
  auto obj = genie::object::create("o");
  EXPECT_EQ(genie::object_icon(*obj), genie::genie_icon("object"));
  obj->set_component(
      "SpriteComponent"_key, dynamic::create_instance("genie"_key, "SpriteComponent"_key));
  EXPECT_EQ(genie::object_icon(*obj), genie::genie_icon("sprite"));
  obj->set_component(
      "IconTestComponent"_key, dynamic::create_instance("genie"_key, "IconTestComponent"_key));
  EXPECT_EQ(genie::object_icon(*obj), genie::genie_icon("light"));
}

TEST(EditorIconsSessionTest, SessionSandboxHasGenieIcons) {
  test::session_host host{std::make_unique<bdg::wish::null_renderer>()};
  host.start();
  ASSERT_NE(host.ctx, nullptr);
  EXPECT_TRUE(std::filesystem::exists(host.ctx->resource_dir / "genie" / "icons" / "light.png"));
  host.stop();
}
