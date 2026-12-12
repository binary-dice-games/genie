// MIT License © 2026 Binary Dice Games
/// @file test_timeline_renderer.cpp
/// @brief Mouse gestures on the Animation panel's Timeline element
///        (spec/37_animation_system section 7).
#include <gtest/gtest.h>

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/imgui/timeline_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

using namespace genie::timeline_metrics;

// Row centres at the default zoom: ruler, "Summary", the group, its track.
constexpr float kRulerY = 8.0f;
constexpr float kSummaryY = kRulerHeight + kRowHeight * 0.5f;
constexpr float kTrackY = kSummaryY + kRowHeight * 2.0f;

class TimelineTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});

    asset_ = dynamic::create_instance("genie"_key, "AnimationAsset"_key);
    genie::animation_data data;
    data.add_clip("move");
    genie::anim_key key;
    key.frame = 10;
    key.value = std::vector<float>{1.0f, 0.0f};
    data.set_key("move", {}, "PoseComponent", "position", genie::anim_type::Vector, key);
    static_cast<genie::animation_asset&>(*asset_).set_data(data);
    ctx_->asset_manager->add("hero.anim", std::static_pointer_cast<genie::asset>(asset_));

    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto hero = genie::object::create("hero");
    hero->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
    (*comp)["asset"_key] = std::string{"hero.anim"};
    hero->set_component("AnimationComponent"_key, comp);
    lyr->add_object("hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hero)});
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    ctx_->scene_manager->add("Demo"_key, sc);
    ASSERT_TRUE(session().set_target(*ctx_, {"Demo"_key, hero->id()}));
    node_ = dynamic::instantiate<wish::ui_element>("wish"_key, "Timeline"_key);
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
  }

  genie::animation_session& session() {
    return *ctx_->animation_session;
  }

  void frame(float x, float y, bool down) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(origin_.x + x, origin_.y + y);
    io.MouseDown[ImGuiMouseButton_Left] = down;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({800.0f, 600.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    origin_ = ImGui::GetCursorScreenPos();
    genie::render_timeline(renderer_, *node_, *ctx_);
    ImGui::End();
    ImGui::EndFrame();
  }

  void drag(float x0, float x1, float y) {
    frame(-1.0f, -1.0f, false);
    frame(x0, y, false);
    frame(x0, y, true);
    frame(x1, y, true);
    frame(x1, y, false);
  }

  static float x_of(int f) {
    return kTreeWidth + kFrameZeroInset + static_cast<float>(f) * kDefaultFrameWidth;
  }

  std::vector<int32_t> key_frames() {
    std::vector<int32_t> out;
    for (const auto& key : session().data(*ctx_)->clips[0].groups[0].tracks[0].keys)
      out.push_back(key.frame);
    return out;
  }

  ImGuiContext* imgui_ = nullptr;
  wish::imgui_renderer renderer_;
  std::shared_ptr<wish::ui_element> node_;
  dynamic_ptr asset_{nullptr};
  ImVec2 origin_{};
};

} // namespace

TEST_F(TimelineTest, DraggingTheRulerScrubs) {
  drag(x_of(3), x_of(7), kRulerY);
  EXPECT_EQ(session().frame(), 7);
}

TEST_F(TimelineTest, DraggingAKeyRetimesItAsOneUndoStep) {
  drag(x_of(10), x_of(15), kTrackY);
  EXPECT_EQ(key_frames(), (std::vector<int32_t>{15}));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(key_frames(), (std::vector<int32_t>{10}));
}

TEST_F(TimelineTest, ClickingAKeySelectsIt) {
  drag(x_of(10), x_of(10), kTrackY);
  ASSERT_EQ(session().selected_keys().size(), 1u);
  EXPECT_EQ(session().selected_keys().begin()->frame, 10);
}

TEST_F(TimelineTest, ASummaryKeyDragsEveryKeyOfItsFrame) {
  genie::anim_key key;
  key.frame = 10;
  key.value = 1.0f;
  ASSERT_TRUE(session().edit(*ctx_, "Add Key", [&](genie::animation_data& data) {
    data.set_key("move", {}, "PoseComponent", "rotation", genie::anim_type::Float, key);
    return true;
  }));
  drag(x_of(10), x_of(12), kSummaryY);
  for (const auto& track : session().data(*ctx_)->clips[0].groups[0].tracks)
    EXPECT_EQ(track.keys.front().frame, 12) << track.field;
}

TEST_F(TimelineTest, TheTrackTrashButtonDeletesTheTrack) {
  // The window pads 8px a side; the trash sits 40px into the action column.
  const float trash_x = 800.0f - 16.0f - kActionsWidth + 40.0f;
  drag(trash_x, trash_x, kTrackY);
  const auto content = session().data(*ctx_);
  EXPECT_TRUE(content->clips[0].groups.empty() || content->clips[0].groups[0].tracks.empty());
}
