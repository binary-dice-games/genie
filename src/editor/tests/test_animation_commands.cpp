// MIT License © 2026 Binary Dice Games
/// @file test_animation_commands.cpp
/// @brief Undoable animation-asset edits and the preview session
///        (spec/37_animation_system step 6).
#include <gtest/gtest.h>

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <fstream>
#include <iterator>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

genie::animation_data with_x(float x) {
  genie::animation_data data;
  data.add_clip("move");
  genie::anim_key k;
  k.value = std::vector<float>{x, 0.0f};
  data.set_key("move", {}, "PoseComponent", "position", genie::anim_type::Vector, k);
  return data;
}

class AnimationCommandsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    host_.start();
    gs_ = host_.ctx;
    ASSERT_NE(gs_, nullptr);
    source_ = gs_->resource_dir / "source";
    gs_->asset_manager->set_source_dir(source_);
    asset_ = dynamic::create_instance("genie"_key, "AnimationAsset"_key);
    gs_->asset_manager->add("hero.anim", std::static_pointer_cast<genie::asset>(asset_));

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto hero = genie::object::create("hero");
    hero->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
    lyr->add_object("hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hero)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    gs_->scene_manager->add("Demo"_key, sc);
    hero_ = genie::object_ref{"Demo"_key, hero->id()};
  }

  void TearDown() override {
    host_.stop();
  }

  std::string source_text() {
    std::ifstream in(source_ / "hero.animation", std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  const genie::animation_asset& loaded() {
    return static_cast<genie::animation_asset&>(*asset_);
  }

  float hero_x() {
    auto* pose = genie::resolve_object(*gs_, hero_)->find_component("PoseComponent"_key);
    return pose->get_as<std::vector<float>>("position"_key, {0.0f, 0.0f})[0];
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  std::filesystem::path source_;
  dynamic_ptr asset_{nullptr};
  genie::object_ref hero_{};
};

TEST_F(AnimationCommandsTest, EditRewritesTheSourceRebakesAndUndoes) {
  gs_->editor_manager->execute(*gs_,
      std::make_unique<genie::edit_animation_command>("hero.anim", with_x(1.0f), with_x(2.0f), "Set Key"));
  EXPECT_EQ(source_text(), genie::animation_to_json(with_x(2.0f)));
  EXPECT_TRUE(std::filesystem::exists(source_ / "hero.meta"));
  EXPECT_TRUE(std::filesystem::exists(gs_->resource_dir / "hero.anim"));
  EXPECT_EQ(*loaded().data(), with_x(2.0f));

  gs_->editor_manager->undo(*gs_);
  EXPECT_EQ(source_text(), genie::animation_to_json(with_x(1.0f)));
  EXPECT_EQ(*loaded().data(), with_x(1.0f));
}

TEST_F(AnimationCommandsTest, EditsOfOneGestureMergeIntoOneStep) {
  for (float x : {2.0f, 3.0f})
    gs_->editor_manager->execute(*gs_,
        std::make_unique<genie::edit_animation_command>("hero.anim", with_x(x - 1.0f), with_x(x), "Move Key"),
        /*merge_id=*/7);
  gs_->editor_manager->undo(*gs_);
  EXPECT_EQ(*loaded().data(), with_x(1.0f));
}

TEST_F(AnimationCommandsTest, PreviewWritesWithoutHistoryAndRestores) {
  genie::animation_preview preview;
  const auto data = with_x(25.0f);
  preview.apply(*gs_, hero_, data.clips[0], 0.0f);
  EXPECT_FLOAT_EQ(hero_x(), 25.0f);
  // A second frame must not replace the remembered original.
  const auto other = with_x(40.0f);
  preview.apply(*gs_, hero_, other.clips[0], 0.0f);
  EXPECT_TRUE(preview.active());
  EXPECT_EQ(gs_->editor_manager->undo_depth(), 0u);

  preview.restore(*gs_);
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
  EXPECT_FALSE(preview.active());
}

class AnimationRecordTest : public AnimationCommandsTest {
 protected:
  void SetUp() override {
    AnimationCommandsTest::SetUp();
    auto* data = dynamic_cast<genie::animation_asset*>(asset_.get());
    genie::animation_data empty;
    empty.add_clip("move");
    data->set_data(empty);
    auto* hero = genie::resolve_object(*gs_, hero_);
    auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
    (*comp)["asset"_key] = std::string{"hero.anim"};
    hero->set_component("AnimationComponent"_key, comp);
    session_ = gs_->animation_session.get();
    ASSERT_TRUE(session_->set_target(*gs_, hero_));
  }

  void move_to(float x, uint64_t merge_id = 0) {
    dynamic value;
    value["position"_key] = std::vector<float>{x, 0.0f};
    gs_->editor_manager->execute(*gs_,
        std::make_unique<genie::set_field_command>(hero_, "position"_key, std::move(value), "PoseComponent"_key),
        merge_id);
  }

  size_t key_count() {
    const auto data = loaded().data();
    const auto& groups = data->clips[0].groups;
    return groups.empty() ? 0 : groups[0].tracks[0].keys.size();
  }

  genie::animation_session* session_ = nullptr;
};

TEST_F(AnimationRecordTest, EditsBecomeKeysAndStopRestores) {
  ASSERT_TRUE(session_->set_recording(*gs_, true));
  session_->set_frame(*gs_, 10);
  move_to(5.0f);
  EXPECT_FLOAT_EQ(hero_x(), 5.0f);
  EXPECT_EQ(key_count(), 2u) << "frame 0 keeps the starting value";
  EXPECT_EQ(gs_->editor_manager->undo_depth(), 1u);

  session_->set_frame(*gs_, 5);
  EXPECT_FLOAT_EQ(hero_x(), 2.5f);

  session_->stop(*gs_);
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
  EXPECT_EQ(key_count(), 2u);
}

TEST_F(AnimationRecordTest, UndoRemovesTheKeyAndTheScreenValue) {
  session_->set_recording(*gs_, true);
  move_to(5.0f);
  gs_->editor_manager->undo(*gs_);
  session_->refresh(*gs_);
  EXPECT_EQ(key_count(), 0u);
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
}

TEST_F(AnimationRecordTest, WithoutRecordingEditsAreOrdinary) {
  move_to(5.0f);
  EXPECT_EQ(key_count(), 0u);
  EXPECT_FLOAT_EQ(hero_x(), 5.0f);
}

TEST_F(AnimationRecordTest, GizmoStyleSetterCallsAndGroupsAreKeyed) {
  session_->set_recording(*gs_, true);
  dynamic redo;
  redo["radians"_key] = 1.0f;
  dynamic undo;
  undo["radians"_key] = 0.0f;
  gs_->editor_manager->begin_group("Rotate", std::nullopt);
  gs_->editor_manager->execute(*gs_,
      std::make_unique<genie::call_method_command>(
          hero_, "set_rotation"_key, redo, "set_rotation"_key, undo, "PoseComponent"_key));
  gs_->editor_manager->end_group();
  const auto data = loaded().data();
  ASSERT_EQ(data->clips[0].groups.size(), 1u);
  EXPECT_EQ(data->clips[0].groups[0].tracks[0].field, "rotation");
}

TEST_F(AnimationRecordTest, ADragAlreadyAppliedRestoresTheValueFromBeforeIt) {
  session_->set_recording(*gs_, true);
  auto* pose = genie::resolve_object(*gs_, hero_)->find_component("PoseComponent"_key);
  (*pose)["position"_key] = std::vector<float>{8.0f, 0.0f}; // the live drag
  dynamic redo;
  redo["x"_key] = 8.0f;
  redo["y"_key] = 0.0f;
  dynamic undo;
  undo["x"_key] = 0.0f;
  undo["y"_key] = 0.0f;
  gs_->editor_manager->execute(*gs_,
      std::make_unique<genie::call_method_command>(
          hero_, "set_position"_key, redo, "set_position"_key, undo, "PoseComponent"_key));
  EXPECT_FLOAT_EQ(hero_x(), 8.0f);
  session_->stop(*gs_);
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
}

TEST_F(AnimationRecordTest, SelectedKeysMoveCopyPasteInterpolateAndDelete) {
  session_->set_recording(*gs_, true);
  session_->set_frame(*gs_, 10);
  move_to(5.0f);
  const genie::key_ref last{{}, "PoseComponent", "position", 10};
  auto frames = [&] {
    std::vector<int32_t> out;
    for (const auto& key : loaded().data()->clips[0].groups[0].tracks[0].keys)
      out.push_back(key.frame);
    return out;
  };

  session_->select_keys({last});
  ASSERT_TRUE(session_->move_selected(*gs_, 5));
  EXPECT_EQ(frames(), (std::vector<int32_t>{0, 15}));
  ASSERT_TRUE(session_->set_selected_interp(*gs_, genie::anim_interp::Step));
  session_->copy_selected(*gs_);
  session_->set_frame(*gs_, 20);
  ASSERT_TRUE(session_->paste(*gs_));
  EXPECT_EQ(frames(), (std::vector<int32_t>{0, 15, 20}));
  EXPECT_EQ(loaded().data()->clips[0].groups[0].tracks[0].keys[2].interp, genie::anim_interp::Step);
  ASSERT_TRUE(session_->delete_selected(*gs_));
  EXPECT_EQ(frames(), (std::vector<int32_t>{0, 20}));
}

TEST_F(AnimationRecordTest, TracksCanBeAddedByHand) {
  ASSERT_TRUE(session_->add_track(*gs_, hero_.object_id, "PoseComponent"_key, "rotation"_key));
  EXPECT_EQ(loaded().data()->clips[0].groups[0].tracks[0].field, "rotation");
}

TEST_F(AnimationRecordTest, RemovingTheComponentEndsTheSession) {
  session_->set_recording(*gs_, true);
  session_->set_frame(*gs_, 3);
  move_to(5.0f);
  gs_->editor_manager->execute(
      *gs_, std::make_unique<genie::remove_component_command>(hero_, "AnimationComponent"_key));
  session_->refresh(*gs_);
  EXPECT_FALSE(session_->active());
  EXPECT_FLOAT_EQ(hero_x(), 0.0f);
}

} // namespace
