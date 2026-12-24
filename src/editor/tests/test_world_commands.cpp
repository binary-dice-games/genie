// MIT License © 2026 Binary Dice Games
/// @file test_world_commands.cpp
/// @brief Editing `.world` assets and finding a scene's world (docs/worlds.md).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/world_commands.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <fstream>
#include <iterator>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bdg::genie::rect;
using bdg::genie::vec2;

namespace {

genie::world_scene entry(const std::string& scene, vec2 position, vec2 size, vec2 origin = {}) {
  genie::world_scene s;
  s.scene = scene;
  s.position = position;
  s.size = size;
  s.origin = origin;
  return s;
}

genie::world_definition world_of(std::vector<genie::world_scene> scenes) {
  genie::world_definition w;
  w.scenes = std::move(scenes);
  return w;
}

class WorldCommandsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    host_.start();
    gs_ = host_.ctx;
    ASSERT_NE(gs_, nullptr);
    source_ = gs_->resource_dir / "source";
    gs_->asset_manager->set_source_dir(source_);
  }

  void TearDown() override { host_.stop(); }

  static std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  std::filesystem::path source_;
};

} // namespace

// ── The command ──────────────────────────────────────────────────────────────

TEST_F(WorldCommandsTest, EditRewritesTheSourceRebakesAndUndoes) {
  const auto before = world_of({}), after = world_of({entry("a.scene", {32.0f, 0.0f}, {64.0f, 64.0f})});
  ASSERT_TRUE(genie::save_world(*gs_, "worlds/w.world", before));
  auto asset = genie::load_world(*gs_, "worlds/w.world");
  ASSERT_TRUE(asset);

  auto& em = *gs_->editor_manager;
  em.execute(*gs_, std::make_unique<genie::edit_world_command>("worlds/w.world", before, after, "Add"));
  EXPECT_EQ(*asset->data(), after);
  EXPECT_EQ(text_of(source_ / "worlds/w.world"), genie::world_to_json(after));
  EXPECT_TRUE(std::filesystem::exists(source_ / "worlds/w.meta"));
  const std::string baked = text_of(gs_->resource_dir / "worlds/w.world");
  EXPECT_EQ(genie::decode_world(reinterpret_cast<const uint8_t*>(baked.data()), baked.size()), after);

  em.undo(*gs_);
  EXPECT_EQ(*asset->data(), before);
  EXPECT_EQ(text_of(source_ / "worlds/w.world"), genie::world_to_json(before));
}

TEST_F(WorldCommandsTest, WorldEditsLeaveTheSceneSaved) {
  ASSERT_TRUE(genie::save_world(*gs_, "w.world", {}));
  auto& em = *gs_->editor_manager;
  em.mark_saved("Demo"_key, "demo.scene");
  em.execute(*gs_, std::make_unique<genie::edit_world_command>(
      "w.world", world_of({}), world_of({entry("a.scene", {}, {8.0f, 8.0f})}), "Add"));
  EXPECT_TRUE(em.is_saved("Demo"_key, "demo.scene"));
  em.mark_saved("Demo"_key, "demo.scene");
  em.undo(*gs_);
  EXPECT_TRUE(em.is_saved("Demo"_key, "demo.scene")) << "undoing one either";
}

TEST_F(WorldCommandsTest, NewWorldsAreNumberedAndLoaded) {
  EXPECT_EQ(genie::create_world(*gs_), "worlds/new_world.world");
  EXPECT_EQ(genie::create_world(*gs_), "worlds/new_world_2.world");
  EXPECT_TRUE(genie::load_world(*gs_, "worlds/new_world_2.world"));
  EXPECT_FALSE(genie::load_world(*gs_, "worlds/none.world"));
}

TEST_F(WorldCommandsTest, TheWorldFollowsTheScene) {
  auto& em = *gs_->editor_manager;
  genie::follow_world(*gs_, "b.scene");
  EXPECT_EQ(em.world_path(), "");
  ASSERT_TRUE(genie::save_world(*gs_, "one.world", world_of({entry("a.scene", {}, {8.0f, 8.0f})})));
  ASSERT_TRUE(genie::save_world(*gs_, "two.world", world_of({entry("b.scene", {}, {8.0f, 8.0f})})));
  genie::follow_world(*gs_, "b.scene");
  EXPECT_EQ(em.world_path(), "two.world");
  genie::follow_world(*gs_, "unplaced.scene");
  EXPECT_EQ(em.world_path(), "two.world") << "no other world is better";
  genie::follow_world(*gs_, "a.scene");
  EXPECT_EQ(em.world_path(), "one.world");
}

// ── Layout ───────────────────────────────────────────────────────────────────

TEST(WorldLayout, DrawnBoundsSnapAndAreNeverEmpty) {
  const auto s = genie::world_scene_between({100.0f, 70.0f}, {10.0f, 5.0f}, 32.0f);
  EXPECT_EQ(s.position, (vec2{0.0f, 0.0f}));
  EXPECT_EQ(s.size, (vec2{96.0f, 64.0f}));
  EXPECT_EQ(genie::world_scene_between({5.0f, 5.0f}, {6.0f, 6.0f}, 32.0f).size, (vec2{32.0f, 32.0f}));
}

TEST(WorldLayout, ResizingAnEdgeKeepsTheContentInPlace) {
  auto s = entry("a.scene", {100.0f, 100.0f}, {200.0f, 100.0f}, {10.0f, 20.0f});
  const vec2 player{50.0f, 50.0f}, at = s.to_world(player);
  genie::resize_world_scene(s, genie::world_edge_left | genie::world_edge_top, {60.0f, 90.0f});
  EXPECT_EQ(s.position, (vec2{60.0f, 90.0f}));
  EXPECT_EQ(s.size, (vec2{240.0f, 110.0f}));
  EXPECT_EQ(s.to_world(player), at);
  genie::resize_world_scene(s, genie::world_edge_right, {-500.0f, 0.0f});
  EXPECT_EQ(s.size.x, genie::kMinWorldSceneSize) << "an edge stops at the other one";
  EXPECT_EQ(s.to_world(player), at);
}

TEST(WorldLayout, FittingGrowsToTheGridAroundTheContent) {
  auto s = entry("a.scene", {0.0f, 0.0f}, {8.0f, 8.0f});
  const vec2 at = s.to_world({5.0f, 5.0f});
  genie::fit_world_scene(s, rect{{-10.0f, 3.0f}, {70.0f, 40.0f}}, 32.0f);
  EXPECT_EQ(s.origin, (vec2{-32.0f, 0.0f}));
  EXPECT_EQ(s.size, (vec2{128.0f, 64.0f}));
  EXPECT_EQ(s.to_world({5.0f, 5.0f}), at);
}

TEST(WorldLayout, ASceneHasOnePlace) {
  auto w = world_of({entry("a.scene", {}, {8.0f, 8.0f}), entry("b.scene", {8.0f, 0.0f}, {8.0f, 8.0f})});
  genie::assign_world_scene(w, 1, "a.scene");
  EXPECT_EQ(w.scenes[0].scene, "");
  EXPECT_EQ(w.scenes[1].scene, "a.scene");
  EXPECT_EQ(genie::free_world_position(w), (vec2{16.0f, 0.0f}));
}
