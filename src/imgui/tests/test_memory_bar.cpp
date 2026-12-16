// MIT License © 2026 Binary Dice Games
/// @file test_memory_bar.cpp
/// @brief Clicks on the performance panel's MemoryBar element
///        (spec/38_performance_panel section 8).
#include <gtest/gtest.h>

#include "src/imgui/memory_bar.hpp"
#include "src/perf/memory_report.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>

#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

class MemoryBarTest : public test::GenieSessionTest {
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

    node_ = dynamic::instantiate<wish::ui_element>("wish"_key, "MemoryBar"_key);
    // Textures three quarters, audio one quarter.
    std::vector<float> values(genie::perf::kMemoryCategories, 0.0f);
    values[static_cast<size_t>(genie::perf::memory_category::textures)] = 3000.0f;
    values[static_cast<size_t>(genie::perf::memory_category::audio)] = 1000.0f;
    (*node_)["values"_key] = values;
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
  }

  void frame(float x, float y, bool down) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(x, y);
    io.MouseDown[ImGuiMouseButton_Left] = down;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({800.0f, 600.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    origin_ = ImGui::GetCursorScreenPos();
    width_ = ImGui::GetContentRegionAvail().x;
    bar_y_ = origin_.y + ImGui::GetTextLineHeight() + 12.0f;
    genie::render_memory_bar(renderer_, *node_, *ctx_);
    ImGui::End();
    ImGui::EndFrame();
  }

  /// The categories clicking at @p share of the bar's width reported.
  std::vector<int32_t> click(float share) {
    frame(-1.0f, -1.0f, false);
    const float x = origin_.x + width_ * share;
    ctx_->pending_events.clear();
    frame(x, bar_y_, false);
    frame(x, bar_y_, true);
    frame(x, bar_y_, false);
    std::vector<int32_t> clicked;
    for (const auto& event : ctx_->pending_events)
      clicked.push_back(event.payload.get_as<int32_t>("value"_key, -1));
    return clicked;
  }

  ImGuiContext* imgui_ = nullptr;
  wish::imgui_renderer renderer_;
  std::shared_ptr<wish::ui_element> node_;
  ImVec2 origin_{};
  float width_ = 0.0f;
  float bar_y_ = 0.0f;
};

} // namespace

TEST_F(MemoryBarTest, ClickingASegmentReportsItsCategory) {
  EXPECT_EQ(click(0.4f), (std::vector<int32_t>{static_cast<int32_t>(genie::perf::memory_category::textures)}));
  EXPECT_EQ(click(0.9f), (std::vector<int32_t>{static_cast<int32_t>(genie::perf::memory_category::audio)}));
}

TEST_F(MemoryBarTest, ABudgetLeavesTheRestOfTheBarFree) {
  (*node_)["capacity"_key] = 8000.0f;
  EXPECT_TRUE(click(0.9f).empty());
}
