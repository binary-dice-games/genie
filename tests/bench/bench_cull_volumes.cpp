// MIT License © 2026 Binary Dice Games
/**
 * @file bench_cull_volumes.cpp
 * @brief Times a game view of a large map of several levels with no cull
 *        volume, one that hides half of it and ten small ones, over the mock
 *        renderer (spec/67_cull_volumes/PLAN.md step 4).
 */
#include "src/assets/asset_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/cull_volume_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "tests/bake_fixture.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr float kCell = 16.0f;
constexpr int32_t kCells = 256;
constexpr int32_t kLevels = 4;

class bench {
 public:
  bench() : host_(std::make_unique<wish::null_renderer>()) {
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1400.0f, 1400.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});
    host_.start();
    write("textures/b.atlas", bdg::genie::test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1},
        "images": [{"name": "floor", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
                   {"name": "wall", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16}]})"));
    write("tilesets/b.tileset", bdg::genie::test::baked_tileset(R"({"atlas": "textures/b.atlas",
        "grid": {"tile_size": [16, 16]}, "next_tile_id": 3,
        "tiles": [{"id": 1, "image": "floor"}, {"id": 2, "image": "wall"}]})"));
    load("textures/b.atlas", "AtlasAsset"_key);
    load("tilesets/b.tileset", "TilesetAsset"_key);
  }
  ~bench() {
    host_.stop();
    ImGui::DestroyContext(imgui_);
  }

  /// Floors on every level, and walls all over the levels.
  void scene() {
    scene_ = host_.ctx->scene_manager->create("Bench"_key);
    (*scene_)["cell_size"_key] = kCell;
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*layer_)["sort_mode"_key] = "YSort"_key;
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    host_.ctx->scene_manager->set_active("Bench"_key);
    const float middle = kCells * kCell * 0.5f;
    // The view holds the whole map.
    (*add<genie::camera_component>("Camera", "CameraComponent", middle, middle))["orthographic_size"_key] = middle;
    auto map = add<genie::tilemap_component>("Map", "TilemapComponent", 0.0f, 0.0f);
    map->set_tileset("tilesets/b.tileset");
    std::vector<genie::tile_coord> all, some;
    for (int32_t y = 0; y < kCells; ++y)
      for (int32_t x = 0; x < kCells; ++x) {
        all.push_back({x, y});
        if (y % 4 == 0)
          some.push_back({x, y});
      }
    for (int32_t level = 0; level < kLevels; ++level) {
      map->set_tiles(all, std::vector<int32_t>(all.size(), 1), std::nullopt, {genie::tile_face::floor, level});
      map->set_tiles(some, std::vector<int32_t>(some.size(), 2), std::nullopt, {genie::tile_face::south, level});
    }
  }

  std::shared_ptr<genie::cull_volume_component> add_volume(
      const std::string& name, float x, float y, float size, float height) {
    auto v = add<genie::cull_volume_component>(name, "CullVolumeComponent", x * kCell, y * kCell);
    (*v)["size"_key] = std::vector<float>{size * kCell, size * kCell, height * kCell};
    return v;
  }

  /// The median time of a frame's render_viewport(), and what it draws.
  void report(const char* what) {
    std::vector<double> times;
    size_t quads = 0;
    for (int i = 0; i < 33; ++i) {
      bdg::genie::test::mock_deferred_renderer renderer;
      auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
      (*vp)["width"_key] = int32_t{1200};
      (*vp)["height"_key] = int32_t{1200};
      (*vp)["scene"_key] = std::string{"Bench"};
      (*vp)["game_view"_key] = true;
      ImGui::NewFrame();
      ImGui::Begin("W");
      const auto t0 = std::chrono::steady_clock::now();
      genie::render_viewport(renderer, *vp, *host_.ctx);
      if (i > 2) // the first ones resolve everything
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      ImGui::End();
      ImGui::EndFrame();
      quads = 0;
      for (const auto& batch : renderer.batches)
        quads += batch.quad_count;
    }
    std::sort(times.begin(), times.end());
    std::printf("%-34s view %8.3f ms   %7zu quads\n", what, times[times.size() / 2], quads);
    std::fflush(stdout);
  }

 private:
  void write(const std::string& rel, const std::string& text) {
    const auto full = host_.ctx->resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary) << text;
  }
  void load(const std::string& path, bdg::bison::key_t klass) {
    auto a = host_.ctx->asset_manager->load(path, klass);
    while (a->state() == "loading"_key)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  template <class T>
  std::shared_ptr<T> add(const std::string& name, const char* klass, float x, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto c = dynamic::instantiate<T>("genie"_key, bdg::bison::key_t{klass});
    obj->set_component(bdg::bison::key_t{klass}, dynamic_ptr{std::static_pointer_cast<dynamic>(c)});
    layer_->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return c;
  }

  genie::test::session_host host_;
  ImGuiContext* imgui_ = nullptr;
  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
};

} // namespace

int main() {
  genie::register_engine_classes();
  bench b;
  b.scene();
  b.report("no volume");
  auto half = b.add_volume("Half", 64.0f, 128.0f, 256.0f, 64.0f); // reaches past the map's west edge
  b.report("one hiding half the map");
  half->fade().seen = true;
  half->fade().weight = 0.5f;
  b.report("the same, half faded");
  (*half)["enabled"_key] = false;
  half->fade().weight = 0.0f;
  for (int i = 0; i < 10; ++i)
    b.add_volume("Small" + std::to_string(i), 20.0f + 24.0f * static_cast<float>(i), 100.0f, 12.0f, 2.0f);
  b.report("ten small ones");
  return 0;
}
