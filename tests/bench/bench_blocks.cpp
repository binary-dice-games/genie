// MIT License © 2026 Binary Dice Games
/**
 * @file bench_blocks.cpp
 * @brief Times a game view of 500 blocks of each shape against 500 cubes, and
 *        against tiles alone, over the mock renderer
 *        (spec/71_block_shapes/PLAN.md step 3).
 */
#include "src/assets/asset_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/camera_component.hpp"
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
constexpr int32_t kColumns = 25, kRows = 20;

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

  /// One view of the whole map, on an angle.
  void scene() {
    scene_ = host_.ctx->scene_manager->create("Bench"_key);
    (*scene_)["cell_size"_key] = kCell;
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*layer_)["sort_mode"_key] = "YSort"_key;
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    host_.ctx->scene_manager->set_active("Bench"_key);
    auto camera = add<genie::camera_component>(
        "Camera", "CameraComponent", kColumns * kCell * 0.5f, kRows * kCell * 0.5f);
    (*camera)["orthographic_size"_key] = kColumns * kCell;
    (*camera)["view_pitch"_key] = "Isometric"_key;
    map_ = add<genie::tilemap_component>("Map", "TilemapComponent", 0.0f, 0.0f);
    map_->set_tileset("tilesets/b.tileset");
    for (int32_t y = 0; y < kRows; ++y)
      for (int32_t x = 0; x < kColumns; ++x)
        cells_.push_back({x, y});
  }

  /// Tiles on the top and the four sides of every cell.
  void paint() {
    using genie::tile_face;
    const std::vector<int32_t> floor(cells_.size(), 1), wall(cells_.size(), 2);
    map_->set_tiles(cells_, floor, std::nullopt, {tile_face::floor, 1});
    for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      map_->set_tiles(cells_, wall, std::nullopt, {side, 0});
  }

  void fill(uint16_t shape) { map_->set_blocks(cells_, 0, genie::block_ref{shape, 0, false, {}, 1}); }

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
    std::printf("%-14s view %8.3f ms   %7zu quads\n", what, times[times.size() / 2], quads);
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
  std::shared_ptr<genie::tilemap_component> map_;
  std::vector<genie::tile_coord> cells_;
};

} // namespace

int main() {
  genie::register_engine_classes();
  bench b;
  b.scene();
  b.paint();
  b.report("tiles alone");
  for (const auto& shape : genie::block_shape_catalogue())
    if (shape.id >= genie::kFirstBlockShape) {
      b.fill(shape.id);
      b.report(shape.name);
    }
  return 0;
}
