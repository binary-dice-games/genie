// MIT License © 2026 Binary Dice Games
/**
 * @file bench_sprites.cpp
 * @brief Times what finding the shown atlas image costs per frame: still and
 *        animated sprites, animated tiles and animated particles, over the
 *        mock renderer (spec/64_directional_sprites/DESIGN.md section 5).
 */
#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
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
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr int kSprites = 10000;
constexpr int kCharacters = 20;
constexpr int kFrames = 8;
/// The animations of each character: one per direction.
constexpr const char* kDirections[] = {
    "down", "down-right", "right", "up-right", "up", "up-left", "left", "down-left"};

/// The median time of @p runs calls of @p fn, in milliseconds.
double median_ms(int runs, const std::function<void()>& fn) {
  std::vector<double> times;
  for (int i = 0; i < runs; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

class bench {
 public:
  bench() : host_(std::make_unique<wish::null_renderer>()) {
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});
    host_.start();
    write_assets();
  }
  ~bench() {
    host_.stop();
    ImGui::DestroyContext(imgui_);
  }

  genie::context& gs() { return *host_.ctx; }

  /// A fresh active scene with one layer.
  void scene(const std::string& name) {
    name_ = name;
    scene_ = gs().scene_manager->create(bdg::bison::key_t{name});
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    gs().scene_manager->set_active(bdg::bison::key_t{name});
  }

  std::shared_ptr<genie::object> add(int i) {
    const std::string name = "O" + std::to_string(i);
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(static_cast<float>(i % 100) * 1.8f - 90.0f, static_cast<float>(i / 100) * 1.8f - 90.0f);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    layer_->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  }

  /// @p animation empty: a still sprite.
  void add_sprites(const std::string& image, const std::string& animation) {
    for (int i = 0; i < kSprites; ++i) {
      auto obj = add(i);
      const std::string who = "character" + std::to_string(i % kCharacters);
      auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
      (*mesh)["pivot_source"_key] = "Image"_key;
      if (animation.empty())
        mesh->set_image("textures/bench.atlas#" + who + image);
      obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
      if (animation.empty())
        continue;
      auto anim = dynamic::instantiate<genie::animated_sprite_component>("genie"_key, "AnimatedSpriteComponent"_key);
      (*anim)["image"_key] = "textures/bench.atlas#" + who;
      (*anim)["animation"_key] = animation;
      (*anim)["frame_rate"_key] = 10.0f;
      obj->set_component("AnimatedSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(anim)});
    }
  }

  void report(const char* what) {
    genie::scene& sc = *scene_;
    for (int i = 0; i < 3; ++i) { // resolve everything
      gs().animation_manager->debug_step(sc, 0.016f);
      genie::sync_image_pivots(sc, *gs().asset_manager);
      render();
    }
    const double tick = median_ms(30, [&] { gs().animation_manager->debug_step(sc, 0.016f); });
    const double sync = median_ms(30, [&] { genie::sync_image_pivots(sc, *gs().asset_manager); });
    const double view = median_ms(30, [&] { render(); });
    std::printf("%-28s animation tick %7.3f ms   image sync %7.3f ms   view %7.3f ms   total %7.3f ms\n", what, tick,
        sync, view, tick + sync + view);
    std::fflush(stdout);
  }

  void particles() {
    auto obj = add(5050);
    auto emitter =
        dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    (*emitter)["image"_key] = std::string{"textures/bench.atlas#character0"};
    (*emitter)["sprite_animation"_key] = std::string{"walk-down"};
    (*emitter)["spawn_rate"_key] = 1e6f;
    (*emitter)["max_particles"_key] = kSprites;
    (*emitter)["life"_key] = std::vector<float>{1e6f, 1e6f};
    (*emitter)["initial_speed"_key] = std::vector<float>{0.0f, 0.0f};
    obj->set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter)});
    for (int i = 0; i < 5; ++i)
      gs().particle_manager->debug_step(*scene_, 0.016f);
    const double tick = median_ms(30, [&] { gs().particle_manager->debug_step(*scene_, 0.0001f); });
    const double view = median_ms(30, [&] { render(); });
    std::printf("%-28s particle tick  %7.3f ms   %24s view %7.3f ms   total %7.3f ms\n",
        (std::to_string(gs().particle_manager->live_particle_total()) + " particles").c_str(), tick, "", view,
        tick + view);
  }

  void tiles() {
    auto obj = genie::object::create("Map");
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    map->set_tileset("tilesets/bench.tileset");
    std::vector<genie::tile_coord> cells;
    std::vector<int32_t> ids;
    for (int i = 0; i < kSprites; ++i) {
      cells.push_back({i % 100 - 50, i / 100 - 50});
      ids.push_back(1 + i % kCharacters);
    }
    map->set_tiles(cells, ids);
    (*map)["cell_size"_key] = std::vector<float>{2.0f, 2.0f};
    obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    (*scene_)["cell_size"_key] = 2.0f;
    layer_->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    report("10000 animated tiles");
  }

 private:
  void write(const std::string& rel, const std::string& bytes) {
    const auto full = gs().resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary | std::ios::trunc) << bytes;
  }

  void write_assets() {
    std::string images;
    std::string tiles;
    int n = 0;
    auto image = [&](const std::string& name, const std::string& anim, int frame) {
      images += (images.empty() ? "" : ",") + std::string{R"({"name": ")"} + name + R"(", "page": 0, "x": )" +
          std::to_string(n % 64 * 16) + R"(, "y": )" + std::to_string(n / 64 * 16) + R"(, "w": 16, "h": 16)" +
          (anim.empty() ? "" : R"(, "anim": ")" + anim + R"(", "frame": )" + std::to_string(frame)) + "}";
      ++n;
    };
    for (int c = 0; c < kCharacters; ++c) {
      const std::string who = "character" + std::to_string(c);
      for (const char* dir : kDirections) {
        image(who + "-" + dir, "", -1);
        for (int f = 0; f < kFrames; ++f)
          image(who + "_walk-" + dir + "_0" + std::to_string(f), who + "_walk-" + dir, f);
      }
      tiles += (c ? "," : "") + std::string{R"({"id": )"} + std::to_string(c + 1) + R"(, "image": ")" + who +
          R"(-down", "animation": ")" + who + R"(_walk-down", "frame_rate": 10})";
    }
    write("textures/bench.atlas",
        genie::test::baked_atlas(R"({"page_size": 1024, "channels": {"albedo": 1}, "images": [)" + images + "]}"));
    write("tilesets/bench.tileset",
        genie::test::baked_tileset(R"({"atlas": "textures/bench.atlas", "grid": {"tile_size": [16, 16]}, "tiles": [)" +
            tiles + R"(], "next_tile_id": 100})"));
    gs().asset_manager->load("textures/bench.atlas", "AtlasAsset"_key);
    gs().asset_manager->load("tilesets/bench.tileset", "TilesetAsset"_key);
    while (gs().asset_manager->loading_count() > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  void render() {
    auto viewport = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*viewport)["width"_key] = 200;
    (*viewport)["height"_key] = 200;
    (*viewport)["scene"_key] = name_;
    ImGui::NewFrame();
    ImGui::Begin("w");
    genie::render_viewport(gpu_, *viewport, gs());
    ImGui::End();
    ImGui::EndFrame();
    gpu_.draws.clear();
    gpu_.pass_descs.clear();
  }

  genie::test::session_host host_;
  genie::test::mock_deferred_renderer gpu_;
  ImGuiContext* imgui_ = nullptr;
  std::string name_;
  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
};

} // namespace

int main() {
  genie::register_engine_classes();
  bench b;
  b.scene("Still");
  b.add_sprites("-down", "");
  b.report("10000 still sprites");
  b.scene("Animated");
  b.add_sprites("", "walk-down");
  b.report("10000 animated sprites");
  // Direction sets (spec/64_directional_sprites): the view picks the image.
  b.scene("StillSets");
  b.add_sprites("", "");
  b.report("10000 directional sprites");
  b.scene("AnimatedSets");
  b.add_sprites("", "walk");
  b.report("10000 directional animated");
  b.scene("Tiles");
  b.tiles();
  b.scene("Particles");
  b.particles();
}
