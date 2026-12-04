// MIT License © 2026 Binary Dice Games
// Tests for genie::animated_mesh_component (spec/14_animation/DESIGN.md's
// "`animated_mesh_component`" section). Mirrors test_atlas_asset.cpp's
// MaterialAtlasResolutionTest fixture shape -- a real wish::context (sandboxed
// resource_dir) + asset_manager, so resolved_atlas() exercises its real
// asset_manager::load() path.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr const char* kAnimatedManifest = R"({
  "page_size": 4096,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "enemy_attack_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 1},
    {"name": "enemy_attack_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 2}
  ]
})";

struct AnimatedMeshComponentTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    manager = genie::asset_manager::instantiate(resource_dir, sync_sess);
  }

  void write_atlas(const std::string& rel_path, const std::string& contents) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::trunc);
    out << bdg::genie::test::baked_atlas(contents);
  }

  genie::atlas_asset* wait_for_loaded_atlas(genie::animated_mesh_component& comp) {
    genie::atlas_asset* resolved = nullptr;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      resolved = comp.resolved_atlas(*manager);
      if (resolved && resolved->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id == "loaded"_key.id)
        return resolved;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return resolved;
  }
};

} // namespace

TEST_F(AnimatedMeshComponentTest, DefaultsAreSensible) {
  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  EXPECT_EQ(comp->get_as<std::string>("image"_key, "not-empty"), "");
  EXPECT_EQ(comp->get_as<std::string>("animation"_key, "not-empty"), "");
  EXPECT_FLOAT_EQ(comp->get_as<float>("frame_rate"_key, -1.0f), 5.0f);
  EXPECT_TRUE(comp->get_as<bool>("loop"_key, false));
  EXPECT_EQ(comp->get_as<int32_t>("iterations"_key, -1), 1);
  EXPECT_TRUE(comp->get_as<bool>("playing"_key, false));
  genie::color4 tint = static_cast<genie::color4>(genie::color4_field_view((*comp)["color"_key]));
  EXPECT_FLOAT_EQ(tint.r, 1.0f);
  EXPECT_FLOAT_EQ(tint.a, 1.0f);

  EXPECT_EQ(comp->animation(), "");
  EXPECT_FLOAT_EQ(comp->frame_rate(), 5.0f);
  EXPECT_TRUE(comp->loop());
  EXPECT_EQ(comp->iterations(), 1);
  EXPECT_TRUE(comp->playing());
  EXPECT_FLOAT_EQ(comp->color().r, 1.0f);
  EXPECT_FLOAT_EQ(comp->color().a, 1.0f);
}

TEST_F(AnimatedMeshComponentTest, CachedAccessorsSurviveWritesAfterFirstRead) {
  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  // Warm every cached field* before writing through it.
  EXPECT_EQ(comp->animation(), "");
  EXPECT_FLOAT_EQ(comp->frame_rate(), 5.0f);
  EXPECT_TRUE(comp->loop());
  EXPECT_EQ(comp->iterations(), 1);
  EXPECT_TRUE(comp->playing());
  (void)comp->color();

  (*comp)["animation"_key] = std::string{"attack"};
  (*comp)["frame_rate"_key] = 12.0f;
  (*comp)["loop"_key] = false;
  (*comp)["iterations"_key] = int32_t{3};
  (*comp)["playing"_key] = false;
  (*comp)["color"_key] = std::vector<float>{0.25f, 0.5f, 0.75f, 1.0f};

  EXPECT_EQ(comp->animation(), "attack");
  EXPECT_FLOAT_EQ(comp->frame_rate(), 12.0f);
  EXPECT_FALSE(comp->loop());
  EXPECT_EQ(comp->iterations(), 3);
  EXPECT_FALSE(comp->playing());
  EXPECT_FLOAT_EQ(comp->color().r, 0.25f);
  EXPECT_FLOAT_EQ(comp->color().g, 0.5f);
  EXPECT_FLOAT_EQ(comp->color().b, 0.75f);
}

TEST_F(AnimatedMeshComponentTest, BaseNameAndAtlasPathSplitImageReference) {
  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  (*comp)["image"_key] = std::string{"textures/demo.atlas#enemy"};
  EXPECT_EQ(comp->atlas_path(), "textures/demo.atlas");
  EXPECT_EQ(comp->base_name(), "enemy");
}

TEST_F(AnimatedMeshComponentTest, BaseNameEmptyWhenImageUnset) {
  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  EXPECT_EQ(comp->base_name(), "");
  EXPECT_EQ(comp->atlas_path(), "");
}

TEST_F(AnimatedMeshComponentTest, ResolvedAtlasLoadsAndCachesReferencedAtlas) {
  write_atlas("textures/demo.atlas", kAnimatedManifest);
  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  comp->set_image("textures/demo.atlas#enemy", *manager);

  genie::atlas_asset* resolved = wait_for_loaded_atlas(*comp);
  ASSERT_NE(resolved, nullptr);
  EXPECT_EQ(resolved->animation_names("enemy"), (std::vector<std::string>{"attack"}));
}

TEST_F(AnimatedMeshComponentTest, SetImageInvalidatesPreviouslyResolvedAtlas) {
  write_atlas("textures/a.atlas", kAnimatedManifest);
  write_atlas("textures/b.atlas", kAnimatedManifest);

  auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
  comp->set_image("textures/a.atlas#enemy", *manager);
  genie::atlas_asset* first = wait_for_loaded_atlas(*comp);
  ASSERT_NE(first, nullptr);

  comp->set_image("textures/b.atlas#enemy", *manager);
  genie::atlas_asset* second = wait_for_loaded_atlas(*comp);
  ASSERT_NE(second, nullptr);

  EXPECT_NE(first, second);
}
