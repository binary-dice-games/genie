// MIT License © 2026 Binary Dice Games
/// @file test_frame_counts.cpp
/// @brief Counts of an idle frame must not grow with the number of idle
///        objects (spec/66_performance_and_cleanup_review WP2). Counts, unlike
///        times, are deterministic, so this runs with the unit tests.
#include "src/assets/asset_manager.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <gtest/gtest.h>
#include <imgui.h>

#include <atomic>
#include <cstdlib>
#include <new>
#include <string>

namespace {

std::atomic<size_t> g_allocations{0};

} // namespace

void* operator new(std::size_t size) {
  g_allocations.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(size ? size : 1))
    return p;
  throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
  return ::operator new(size);
}
void operator delete(void* p) noexcept {
  std::free(p);
}
void operator delete[](void* p) noexcept {
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
  std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
  std::free(p);
}

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bdg::genie::test::mock_deferred_renderer;

namespace {

/// What one frame of an idle scene did.
struct frame_counts {
  size_t draws = 0;
  size_t passes = 0;
  size_t synced = 0;
  uint64_t index_rebuilds = 0;
  size_t allocations = 0;
  size_t batches = 0;    ///< draw_quads() calls
  size_t uploads = 0;    ///< upload_geometry() calls
  int pipelines = 0;     ///< create_gpu_pipeline() calls
};

/// A scene with a light and @p idle sprites far outside the view.
frame_counts idle_frame(int idle) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context& gs = *sa.ctx;
  auto sc = gs.scene_manager->create("Idle"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  const auto add = [&](const std::string& name, float x, const char* class_name, dynamic_ptr comp) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, 0.0f);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    obj->set_component(bdg::bison::key_t{class_name}, comp);
    lyr->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  };
  add("light", 0.0f, "LightComponent",
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key))});
  for (int i = 0; i < idle; ++i)
    add("s" + std::to_string(i), 100000.0f + static_cast<float>(i), "SpriteComponent",
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key))});

  auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  (*vp)["width"_key] = 200;
  (*vp)["height"_key] = 200;
  (*vp)["scene"_key] = std::string{"Idle"};
  mock_deferred_renderer renderer;
  frame_counts counts;
  const auto frame = [&] {
    renderer.draws.clear();
    renderer.batches.clear();
    renderer.uploads.clear();
    renderer.pass_descs.clear();
    ImGui::NewFrame();
    ImGui::Begin("TestWindow");
    const size_t before = g_allocations.load();
    counts.synced = genie::sync_changed_image_pivots(*sc, *gs.asset_manager, nullptr);
    sc->ensure_object_index();
    gs.ui_manager->update_bindings(*sc, 1.0f / 60.0f);
    genie::render_viewport(renderer, *vp, gs);
    counts.allocations = g_allocations.load() - before;
    ImGui::End();
    ImGui::EndFrame();
  };
  for (int i = 0; i < 3; ++i)
    frame();
  const uint64_t rebuilds = sc->debug_index_rebuilds();
  const int pipelines = renderer.pipeline_requests;
  frame();
  counts.batches = renderer.batches.size();
  counts.uploads = renderer.uploads.size();
  counts.pipelines = renderer.pipeline_requests - pipelines;
  counts.draws = renderer.draws.size();
  counts.passes = renderer.pass_descs.size();
  counts.index_rebuilds = sc->debug_index_rebuilds() - rebuilds;
  sa.stop();
  return counts;
}

} // namespace

TEST(FrameCountTest, IdleObjectsAddNothingToAFrame) {
  genie::register_engine_classes();
  ImGuiContext* ctx = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(800.0f, 600.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.Fonts->AddFontDefault();
  unsigned char* pixels;
  int width, height;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
  io.Fonts->SetTexID(ImTextureID{1});

  const frame_counts few = idle_frame(500);
  const frame_counts many = idle_frame(5000);
  ImGui::DestroyContext(ctx);

  EXPECT_EQ(many.draws, few.draws);
  EXPECT_EQ(many.passes, few.passes);
  EXPECT_EQ(few.synced, 0u);
  EXPECT_EQ(many.synced, 0u);
  EXPECT_EQ(many.index_rebuilds, 0u);
  // Geometry is uploaded in one piece and pipelines are looked up once
  // (spec/66 GPU-1, GPU-2).
  EXPECT_EQ(many.batches, few.batches);
  EXPECT_LE(many.uploads, 2u);
  EXPECT_EQ(many.pipelines, 0);
  // A few more for the culling tree's depth, none per object.
  EXPECT_LE(many.allocations, few.allocations + 50) << few.allocations << " -> " << many.allocations;
}
