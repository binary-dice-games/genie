// MIT License © 2026 Binary Dice Games
/// @file test_image_pivot_sync.cpp
/// @brief sync_image_pivots() (spec/27_sprite_sorting step 4).
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/events/event_manager.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/rmi/shared/ids.hpp"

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
    write("materials/tree.mat", genie::test::baked_material(R"({"image": "textures/demo.atlas#tree"})"));

    lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  }

  void write(const std::string& rel, const std::string& text) {
    auto full = resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::trunc);
    out << text;
  }

  /// @brief An object with a 32x32 image-pivoted mesh, added to the layer.
  std::shared_ptr<genie::object> add_object(const std::string& name, bool image_source = true) {
    auto obj = genie::object::create(name);
    auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = 32.0f;
    (*mesh)["height"_key] = 32.0f;
    if (image_source)
      (*mesh)["pivot_source"_key] = "Image"_key;
    obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    return obj;
  }

  void add_anim(genie::object& obj, const std::string& animation) {
    auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
    comp->set_image("textures/demo.atlas#hero", *assets);
    (*comp)["animation"_key] = animation;
    (*comp)["frame_rate"_key] = 1.0f;
    obj.set_component("AnimatedMeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  }

  void add_material(genie::object& obj) {
    auto comp = dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
    comp->set_material_name("materials/tree.mat");
    obj.set_component("MaterialComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  }

  void link(const std::shared_ptr<genie::object>& obj, const std::string& name) {
    lyr->add_object(bdg::bison::key_t{name.c_str()}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }

  static genie::mesh_component& mesh_of(genie::object& obj) {
    return *dynamic_cast<genie::mesh_component*>(obj.find_component("MeshComponent"_key));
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

TEST_F(ImagePivotSyncTest, MaterialImagePivotReachesMesh) {
  auto obj = add_object("Tree");
  add_material(*obj);
  link(obj, "Tree");
  ASSERT_TRUE(sync_until_resolved(*obj));
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().x, 0.5f);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
}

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
  add_material(*obj);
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
  add_material(*obj);
  link(obj, "Tree");
  ASSERT_TRUE(sync_until_resolved(*obj));
  // Point the material at an image the atlas doesn't have: the pivot stays.
  auto* mat_comp = dynamic_cast<genie::material_component*>(obj->find_component("MaterialComponent"_key));
  genie::material_asset* mat = mat_comp->resolved_material(*assets);
  ASSERT_NE(mat, nullptr);
  mat->set_image("textures/demo.atlas#missing", *assets);
  genie::sync_image_pivots(*sc, *assets);
  EXPECT_FLOAT_EQ(mesh_of(*obj).pivot().y, 0.9375f);
}
