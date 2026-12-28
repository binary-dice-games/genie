// MIT License © 2026 Binary Dice Games
/// @file test_sprite_items.cpp
/// @brief The sprites a layer keeps between frames
///        (spec/66_performance_and_cleanup_review REN-3): after every way to
///        change one, the kept item equals one read anew.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/rmi/shared/constants.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr const char* kManifest = R"({
  "page_size": 256,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "crate", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32},
    {"name": "tree", "page": 0, "x": 64, "y": 0, "w": 32, "h": 64, "pivot": [0.5, 0.9375]}
  ]
})";

class SpriteItemsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    checked_ = genie::checks_sprite_items();
    genie::set_checks_sprite_items(true);
    genie::register_engine_classes();
    session_ = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::rmi::shared::generate_id()));
    const std::filesystem::path dir = wish::context_wlock{*session_}->resource_dir;
    assets_ = genie::asset_manager::instantiate(dir, session_);
    std::filesystem::create_directories(dir / "textures");
    std::ofstream(dir / "textures/demo.atlas", std::ios::binary) << genie::test::baked_atlas(kManifest);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*layer_)["sort_mode"_key] = "YSort"_key;
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    parent_ = genie::object::create("Parent");
    add_pose(*parent_);
    layer_->add_object("Parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_)});
    sprite_object_ = genie::object::create("Sprite");
    add_pose(*sprite_object_);
    add_sprite(*sprite_object_);
    parent_->add_child("Sprite"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite_object_)});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!item().surface.shown.entry && std::chrono::steady_clock::now() < deadline) {
      genie::sync_changed_image_pivots(*scene_, *assets_, nullptr);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ASSERT_NE(item().surface.shown.entry, nullptr);
  }
  void TearDown() override { genie::set_checks_sprite_items(checked_); }

  static void add_pose(genie::object& obj) {
    obj.set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(
        dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  }
  static void add_sprite(genie::object& obj) {
    auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*sprite)["width"_key] = 32.0f;
    (*sprite)["height"_key] = 32.0f;
    sprite->set_image("textures/demo.atlas#crate");
    obj.set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  }

  genie::sprite_component& sprite() { return *sprite_object_->component_as<genie::sprite_component>(); }

  /// The kept sprite as drawing gets it; throws when it is out of date.
  genie::sprite_item item() {
    const auto cells = layer_->query({{-1e5f, -1e5f}, {1e5f, 1e5f}});
    EXPECT_EQ(cells.size(), 1u);
    return layer_->surfaced_item(cells.at(0).item, *assets_, genie::view_2d{});
  }

  bool checked_ = false;
  wish::sync_context_ptr session_;
  genie::asset_manager_ptr assets_;
  genie::scene_ptr scene_;
  std::shared_ptr<genie::layer> layer_;
  std::shared_ptr<genie::object> parent_, sprite_object_;
};

} // namespace

TEST_F(SpriteItemsTest, EveryReportedChangeReachesTheKeptSprite) {
  genie::pose_component& pose = *sprite_object_->pose();
  genie::pose_component& parent = *parent_->pose();
  const auto write = [this](genie::component& target, bdg::bison::key_t key, auto value) {
    target[key] = value; // as scripts and replication do
    target.note_field_write(key);
  };
  const std::vector<std::pair<const char*, std::function<void()>>> changes{
      {"position", [&] { pose.set_position(5.0f, 6.0f, 7.0f); }},
      {"z", [&] { pose.set_z(9.0f); }},
      {"rotation", [&] { pose.set_rotation(1.0f); }},
      {"scale", [&] { pose.set_scale(2.0f, 3.0f); }},
      {"draw offset", [&] { pose.set_draw_offset({1.0f, 1.0f}); }},
      {"sort_offset", [&] { write(pose, "sort_offset"_key, std::vector<float>{0.0f, 4.0f}); }},
      {"parent position", [&] { parent.set_position(50.0f, 60.0f, 1.0f); }},
      {"parent sort_order", [&] { write(parent, "sort_order"_key, int32_t{3}); }},
      {"parent sort_offset", [&] { write(parent, "sort_offset"_key, std::vector<float>{1.0f, 2.0f}); }},
      {"color", [&] { sprite().set_color({1.0f, 0.5f, 0.25f, 0.5f}); }},
      {"color by a script", [&] { write(sprite(), "color"_key, std::vector<float>{0.0f, 0.0f, 1.0f, 1.0f}); }},
      {"emissive", [&] { write(sprite(), "emissive"_key, 0.5f); }},
      {"cast_shadows", [&] { write(sprite(), "cast_shadows"_key, true); }},
      {"receive_shadows", [&] { write(sprite(), "receive_shadows"_key, false); }},
      {"ground_orientation", [&] { write(sprite(), "ground_orientation"_key, "Flat"_key); }},
      {"width", [&] { write(sprite(), "width"_key, 48.0f); }},
      {"pivot", [&] { write(sprite(), "pivot"_key, std::vector<float>{0.0f, 1.0f}); }},
      {"box", [&] { sprite().set_box(20.0f, 10.0f, {0.5f, 0.5f}); }},
      {"image", [&] { sprite().set_image("textures/demo.atlas#tree"); }},
      {"animation frame", [&] { sprite().set_frame_image("textures/demo.atlas#crate"); }},
      {"no animation frame", [&] { sprite().clear_frame_image(); }},
      {"image pivot", [&] { write(sprite(), "pivot_source"_key, "Image"_key); }},
      {"remote set", [&] {
         dynamic patch;
         patch["emissive"_key] = 1.0f;
         const dynamic applied = sprite().call(bdg::bison::rmi::shared::constants::HOOK_SETTER, patch);
         applied.forEach([&](bdg::bison::key_t k, const field& f) { sprite()[k] = f; });
       }},
      {"another sprite", [&] { add_sprite(*sprite_object_); }},
  };
  for (const auto& [name, change] : changes) {
    SCOPED_TRACE(name);
    ASSERT_NO_THROW(item());
    change();
    EXPECT_NO_THROW(item());
    genie::sync_changed_image_pivots(*scene_, *assets_, nullptr);
    EXPECT_NO_THROW(item());
  }
}

TEST_F(SpriteItemsTest, AnUnreportedWriteFailsTheCheck) {
  item();
  sprite()["emissive"_key] = 0.75f;
  EXPECT_THROW(item(), std::logic_error);
  sprite().note_field_write("emissive"_key);
  EXPECT_FLOAT_EQ(item().surface.emissive, 0.75f);
}

TEST_F(SpriteItemsTest, AnAtlasReloadedWhileDrawingReachesTheKeptSprite) {
  genie::atlas_asset& atlas = *item().surface.shown.atlas;
  std::vector<genie::baked::atlas_data> manifests;
  for (const char* width : {"\"w\": 32", "\"w\": 48"}) {
    std::string json = kManifest;
    json.replace(json.find("\"w\": 32"), 7, width);
    manifests.push_back(genie::baked::atlas_from_json(json));
  }
  std::atomic<bool> done{false};
  std::thread loader([&] {
    for (int i = 0; i < 3000; ++i) {
      const auto lock = atlas.write_lock();
      atlas.apply(manifests[i % 2]);
    }
    done = true;
  });
  std::string error;
  while (!done && error.empty()) {
    try {
      item();
    } catch (const std::logic_error& e) {
      error = e.what();
    }
  }
  loader.join();
  EXPECT_EQ(error, "") << "a load between two reads is not a forgotten write";
  ASSERT_NO_THROW(item());
  EXPECT_FLOAT_EQ(item().surface.shown.entry->pixel_size.x, 48.0f) << "the last load's image";
}

TEST_F(SpriteItemsTest, AnUnchangedSpriteIsNotReadAgain) {
  genie::set_checks_sprite_items(false);
  item();
  sprite()["emissive"_key] = 0.75f; // not reported, so drawing does not see it
  EXPECT_FLOAT_EQ(item().surface.emissive, 0.0f);
}

TEST_F(SpriteItemsTest, ARemovedSpriteIsNotDrawnFromItsItem) {
  item();
  sprite_object_->remove_component("SpriteComponent"_key);
  EXPECT_TRUE(layer_->query({{-1e5f, -1e5f}, {1e5f, 1e5f}}).empty());
}

TEST_F(SpriteItemsTest, ItemsAreUsedAgainAfterObjectsLeave) {
  const auto index = layer_->query({{-1e5f, -1e5f}, {1e5f, 1e5f}}).at(0).item;
  layer_->remove_subtree(*sprite_object_);
  layer_->mark_dirty(*sprite_object_);
  EXPECT_EQ(layer_->query({{-1e5f, -1e5f}, {1e5f, 1e5f}}).at(0).item, index);
  EXPECT_NO_THROW(item());
}
