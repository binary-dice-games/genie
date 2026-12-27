// MIT License © 2026 Binary Dice Games
/// @file test_image_pivot_sync.cpp
/// @brief sync_image_pivots() (spec/27_sprite_sorting step 4).
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/rmi/shared/constants.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <chrono>
#include <fstream>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

// Frame 01 is centre-less with a feet pivot, frame 02 a different pivot;
// "tree" is a plain image with a feet pivot.
constexpr const char* kManifest = R"({
  "page_size": 256,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "hero_walk_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "hero_walk", "frame": 1, "pivot": [0.5, 0.875]},
    {"name": "hero_walk_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "hero_walk", "frame": 2, "pivot": [0.5, 0.75]},
    {"name": "tree", "page": 0, "x": 64, "y": 0, "w": 32, "h": 64, "pivot": [0.5, 0.9375]}
  ]
})";

struct ImagePivotSyncTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::animation_manager_ptr anim_mgr;
  std::filesystem::path resource_dir;
  genie::scene_ptr sc;
  std::shared_ptr<genie::layer> lyr;

  void SetUp() override {
    genie::register_engine_classes();
    // A unique id per process: resource_dir is /tmp/wish_<id>, and ctest
    // runs every test case as its own process in parallel.
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::rmi::shared::generate_id()));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    events = genie::event_manager::instantiate();
    anim_mgr = genie::animation_manager::instantiate(events, assets);
    write("textures/demo.atlas", genie::test::baked_atlas(kManifest));

    lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  }

  void write(const std::string& rel, const std::string& text) {
    auto full = resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary | std::ios::trunc);
    out << text;
  }

  /// @brief An object with a 32x32 image-pivoted mesh, added to the layer.
  std::shared_ptr<genie::object> add_object(const std::string& name, bool image_source = true) {
    auto obj = genie::object::create(name);
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 32.0f;
    (*mesh)["height"_key] = 32.0f;
    if (image_source)
      (*mesh)["pivot_source"_key] = "Image"_key;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    return obj;
  }

  void add_anim(genie::object& obj, const std::string& animation) {
    auto comp = dynamic::instantiate<genie::animated_sprite_component>("genie"_key, "AnimatedSpriteComponent"_key);
    comp->set_image("textures/demo.atlas#hero", *assets);
    (*comp)["animation"_key] = animation;
    (*comp)["frame_rate"_key] = 1.0f;
    obj.set_component("AnimatedSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  }

  void add_tree_image(genie::object& obj) {
    mesh_of(obj).set_image("textures/demo.atlas#tree");
  }

  void link(const std::shared_ptr<genie::object>& obj, const std::string& name) {
    lyr->add_object(bdg::bison::key_t{name.c_str()}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }

  static genie::sprite_component& mesh_of(genie::object& obj) {
    return *dynamic_cast<genie::sprite_component*>(obj.find_component("SpriteComponent"_key));
  }

  /// @brief Runs sync_image_pivots() until @p obj's mesh has an image pivot
  ///        (assets load asynchronously), bounded by a timeout.
  bool sync_until_resolved(genie::object& obj) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      genie::sync_image_pivots(*sc, *assets);
      if (mesh_of(obj).image_pivot())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }
};

} // namespace

TEST_F(ImagePivotSyncTest, MeshImagePivotReachesMesh) {
  auto obj = add_object("Tree");
  mesh_of(*obj).set_image("textures/demo.atlas#tree");
  link(obj, "Tree");
  ASSERT_TRUE(sync_until_resolved(*obj));
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
}

TEST_F(ImagePivotSyncTest, MeshFrameImageOverridesThePivot) {
  auto obj = add_object("Hero");
  mesh_of(*obj).set_image("textures/demo.atlas#tree");
  mesh_of(*obj).set_frame_image("textures/demo.atlas#hero_walk_02");
  link(obj, "Hero");
  ASSERT_TRUE(sync_until_resolved(*obj));
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.75f);
}

TEST_F(ImagePivotSyncTest, AnimationFramePivotChangesWithFrame) {
  auto obj = add_object("Hero");
  add_anim(*obj, "walk");
  link(obj, "Hero");
  ASSERT_TRUE(sync_until_resolved(*obj));
  anim_mgr->debug_step(*sc, 0.0f); // frame 01
  genie::sync_image_pivots(*sc, *assets);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.875f);

  anim_mgr->debug_step(*sc, 1.0f); // frame 02 at 1 fps
  ASSERT_EQ(anim_mgr->current_frame_image_name(obj->id()), "hero_walk_02");
  genie::sync_image_pivots(*sc, *assets);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.75f);
}

TEST_F(ImagePivotSyncTest, EditModeUsesFirstFrame) {
  auto obj = add_object("Hero");
  add_anim(*obj, "walk");
  link(obj, "Hero");
  // The animation manager never ticked: the first frame's pivot is used.
  ASSERT_TRUE(sync_until_resolved(*obj));
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.875f);
}

TEST_F(ImagePivotSyncTest, MeshSourceIsLeftAlone) {
  auto obj = add_object("Tree", /*image_source=*/false);
  add_tree_image(*obj);
  link(obj, "Tree");
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  while (std::chrono::steady_clock::now() < deadline) {
    genie::sync_image_pivots(*sc, *assets);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_FALSE(mesh_of(*obj).image_pivot().has_value());
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.5f);
}

TEST_F(ImagePivotSyncTest, UnresolvedImageKeepsLastPivot) {
  auto obj = add_object("Tree");
  add_tree_image(*obj);
  link(obj, "Tree");
  ASSERT_TRUE(sync_until_resolved(*obj));
  // Point the mesh at an image the atlas doesn't have: the pivot stays.
  mesh_of(*obj).set_image("textures/demo.atlas#missing");
  genie::sync_image_pivots(*sc, *assets);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
}

TEST_F(ImagePivotSyncTest, RawFieldWritesChangeTheShownImage) {
  auto obj = add_object("Hero");
  auto& mesh = mesh_of(*obj);
  mesh.set_image("textures/demo.atlas#tree");
  link(obj, "Hero");
  ASSERT_TRUE(sync_until_resolved(*obj));
  ASSERT_TRUE(genie::shown_image(*obj, mesh, assets.get()));
  EXPECT_EQ(genie::shown_image(*obj, mesh, assets.get()).entry->name, "tree");

  mesh["image"_key] = std::string{"textures/demo.atlas#hero_walk_02"};
  EXPECT_EQ(genie::shown_image(*obj, mesh, assets.get()).entry->name, "hero_walk_02");
  mesh.set_localized_image(std::string{"textures/demo.atlas#tree"});
  EXPECT_EQ(genie::shown_image(*obj, mesh, assets.get()).entry->name, "tree");
  mesh["image"_key] = std::string{};
  EXPECT_FALSE(genie::shown_image(*obj, mesh, assets.get()));
}

TEST_F(ImagePivotSyncTest, EditModeFollowsTheAnimationField) {
  auto obj = add_object("Hero");
  add_anim(*obj, "walk");
  mesh_of(*obj).set_image("textures/demo.atlas#tree");
  link(obj, "Hero");
  ASSERT_TRUE(sync_until_resolved(*obj));
  EXPECT_EQ(genie::shown_image(*obj, mesh_of(*obj), assets.get()).entry->name, "hero_walk_01");

  auto& anim = *obj->find_component("AnimatedSpriteComponent"_key);
  anim["animation"_key] = std::string{};
  genie::sync_image_pivots(*sc, *assets);
  EXPECT_EQ(genie::shown_image(*obj, mesh_of(*obj), assets.get()).entry->name, "tree");
}

TEST_F(ImagePivotSyncTest, AReloadedAtlasShowsTheSameNames) {
  auto obj = add_object("Hero");
  add_anim(*obj, "walk");
  link(obj, "Hero");
  ASSERT_TRUE(sync_until_resolved(*obj));
  anim_mgr->debug_step(*sc, 0.0f);
  anim_mgr->debug_step(*sc, 1.0f); // frame 02 at 1 fps
  auto& mesh = mesh_of(*obj);
  ASSERT_EQ(genie::shown_image(*obj, mesh, assets.get()).entry->name, "hero_walk_02");

  // Rebaked with another image first, so every image number moves.
  auto* atlas = mesh.resolved_atlas(*assets);
  write("textures/demo.atlas", genie::test::baked_atlas(R"({
    "page_size": 256, "channels": {"albedo": 1}, "images": [
    {"name": "a", "page": 0, "x": 0, "y": 32, "w": 8, "h": 8},
    {"name": "hero_walk_02", "page": 0, "x": 32, "y": 0, "w": 16, "h": 32, "anim": "hero_walk", "frame": 2},
    {"name": "hero_walk_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "hero_walk", "frame": 1}
  ]})"));
  ASSERT_TRUE(atlas->load_contents(resource_dir / "textures/demo.atlas"));
  const auto shown = genie::shown_image(*obj, mesh, assets.get());
  ASSERT_TRUE(shown);
  EXPECT_EQ(shown.entry->name, "hero_walk_02");
  EXPECT_FLOAT_EQ(shown.entry->pixel_size.x, 16.0f);
}

// ── sync_changed_image_pivots() (spec/66 CPU-2) ─────────────────────────────

namespace {

struct ChangedPivotSyncTest : public ImagePivotSyncTest {
  size_t sync_changed() {
    return genie::sync_changed_image_pivots(*sc, *assets, nullptr);
  }

  /// Syncs until a pass has nothing left to do (assets load asynchronously).
  bool settle() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      if (sync_changed() == 0)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }

  std::shared_ptr<genie::object> add_tree(const std::string& name) {
    auto obj = add_object(name);
    add_tree_image(*obj);
    link(obj, name);
    return obj;
  }
};

} // namespace

TEST_F(ChangedPivotSyncTest, AnIdleSceneSynchronizesNothing) {
  auto obj = add_tree("Tree");
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
  EXPECT_EQ(sync_changed(), 0u);
}

TEST_F(ChangedPivotSyncTest, AChangedImageSynchronizesOnlyThatSprite) {
  auto obj = add_tree("Tree");
  add_tree("Other");
  ASSERT_TRUE(settle());
  mesh_of(*obj).set_image("textures/demo.atlas#hero_walk_02");
  EXPECT_EQ(sync_changed(), 1u);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.75f);
  ASSERT_TRUE(settle());
}

TEST_F(ChangedPivotSyncTest, AComponentAddedLaterIsSynchronized) {
  auto obj = add_object("Hero");
  link(obj, "Hero");
  ASSERT_TRUE(settle());
  add_anim(*obj, "walk");
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.875f);
}

TEST_F(ChangedPivotSyncTest, AChildAddedLaterIsSynchronized) {
  auto parent = add_tree("Parent");
  ASSERT_TRUE(settle());
  auto child = add_object("Child");
  add_tree_image(*child);
  parent->add_child("Child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh_of(*child).pivot().y, 0.9375f);
}

TEST_F(ChangedPivotSyncTest, ARawWriteReportedToTheLayerIsSynchronized) {
  auto obj = add_tree("Tree");
  ASSERT_TRUE(settle());
  mesh_of(*obj)["image"_key] = std::string{"textures/demo.atlas#hero_walk_02"};
  lyr->mark_dirty(*obj);
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.75f);
}

TEST_F(ChangedPivotSyncTest, ARemoteSetIsSynchronized) {
  auto obj = add_tree("Tree");
  ASSERT_TRUE(settle());
  dynamic patch;
  patch["image"_key] = std::string{"textures/demo.atlas#hero_walk_02"};
  auto& mesh = mesh_of(*obj);
  // What an RMI server does with a "set" (bison's __setter hook).
  const dynamic applied = mesh.call(bdg::bison::rmi::shared::constants::HOOK_SETTER, patch);
  mesh["image"_key] = applied["image"_key];
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh.pivot().y, 0.75f);
}

TEST_F(ChangedPivotSyncTest, AHiddenLayerIsSynchronizedWhenShown) {
  auto obj = add_tree("Tree");
  (*lyr)["visible"_key] = false;
  EXPECT_EQ(sync_changed(), 0u);
  (*lyr)["visible"_key] = true;
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
}

TEST_F(ChangedPivotSyncTest, ARemovedObjectLeavesTheQueue) {
  auto obj = add_tree("Tree");
  lyr->remove_subtree(*obj);
  genie::remove_collection_entry(*lyr, "objects"_key, "Tree"_key);
  obj.reset();
  EXPECT_EQ(sync_changed(), 0u);
}
