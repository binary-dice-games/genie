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
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

namespace {

std::atomic<size_t> g_allocations{0};
std::atomic<size_t> g_live_bytes{0}; ///< Allocated and not freed, with the allocator's rounding.

size_t block_size(void* p) {
#if defined(_WIN32)
  return _msize(p);
#elif defined(__APPLE__)
  return malloc_size(p);
#else
  return malloc_usable_size(p);
#endif
}

void release(void* p) noexcept {
  if (p)
    g_live_bytes.fetch_sub(block_size(p), std::memory_order_relaxed);
  std::free(p);
}

} // namespace

void* operator new(std::size_t size) {
  g_allocations.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(size ? size : 1)) {
    g_live_bytes.fetch_add(block_size(p), std::memory_order_relaxed);
    return p;
  }
  throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
  return ::operator new(size);
}
void operator delete(void* p) noexcept {
  release(p);
}
void operator delete[](void* p) noexcept {
  release(p);
}
void operator delete(void* p, std::size_t) noexcept {
  release(p);
}
void operator delete[](void* p, std::size_t) noexcept {
  release(p);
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

// The number spec/66 CPU-6 tracks: what one object with a pose and a sprite
// takes, its place in its layer included.
TEST(MemoryPerObjectTest, AnObjectWithAPoseAndASpriteStaysWithinItsBudget) {
  genie::register_engine_classes();
  constexpr int kObjects = 10000;
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  const size_t before = g_live_bytes.load();
  for (int i = 0; i < kObjects; ++i) {
    const std::string name = "s" + std::to_string(i);
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(static_cast<float>(i % 100) * 16.0f, static_cast<float>(i / 100) * 16.0f);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    obj->set_component("SpriteComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key))});
    lyr->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }
  (void)lyr->query(genie::rect{{0.0f, 0.0f}, {10.0f, 10.0f}}); // indexed for culling
  const size_t each = (g_live_bytes.load() - before) / kObjects;
  RecordProperty("bytes_per_object", static_cast<int>(each));
  RecordProperty("sizeof_sprite_component", static_cast<int>(sizeof(genie::sprite_component)));
  std::printf("%zu bytes per object; sprite_component %zu, pose_component %zu\n", each,
      sizeof(genie::sprite_component), sizeof(genie::pose_component));
#if defined(__GLIBCXX__) && !defined(_GLIBCXX_DEBUG) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
  EXPECT_LE(each, size_t{8000}); // 7,864 with this standard library; others differ
  EXPECT_LE(sizeof(genie::sprite_component), size_t{600});
#endif
}
