// MIT License © 2026 Binary Dice Games
/**
 * @file bench_blocks.cpp
 * @brief Times the block render path (spec/72_block_shapes_performance): any shape, view, sort mode,
 *        light and map size, over a renderer that records nothing.
 *
 * Usage: genie_bench_blocks [key=value...], values with commas are swept.
 *   shape=cube,dome   "tiles" for painted tiles alone, "mix" for every shape
 *   view=iso|top|3d|side   sort=YSort|Index   light=none|sun|lamp   suns=1
 *   size=25x20  levels=1  paint=1  receive=1  ao=0  sink=null|mock|hash
 *   frames=31 (upper limit) ms=1500 (time limit per row)  phases=0|1
 */
#include "src/assets/asset_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/perf/perf_stats.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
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
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <new>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace perf = bdg::genie::perf;

// Allocations on every thread, for allocations per frame.
static std::atomic<uint64_t> g_allocs{0};
void* operator new(std::size_t n) {
  g_allocs.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(n ? n : 1))
    return p;
  throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
  std::free(p);
}

namespace {

constexpr float kCell = 16.0f;

/// Takes the same calls as a GPU backend and keeps only counts.
class null_sink : public genie::test::mock_deferred_renderer {
 public:
  bool record = false, hashing = false;
  size_t hash = 0;
  size_t bytes = 0, quads = 0, calls = 0;
  bdg::genie::geometry_buffer upload_geometry(std::span<const std::byte> v) override {
    bytes += v.size();
    if (hashing) // of each 256 bytes (a shadow quad), summed: the order within a frame does not matter
      for (size_t at = 0; at < v.size(); at += 256)
        hash += std::hash<std::string_view>{}(
            {reinterpret_cast<const char*>(v.data()) + at, std::min<size_t>(256, v.size() - at)});
    return record ? mock_deferred_renderer::upload_geometry(v) : bdg::genie::geometry_buffer{v.empty() ? 0u : 1u, 0};
  }
  void draw_quads(const bdg::genie::quad_batch& b) override {
    ++calls;
    quads += b.quad_count;
    if (record)
      mock_deferred_renderer::draw_quads(b);
  }
  void draw_gpu(
      bdg::genie::gpu_pipeline_id p,
      const void* v,
      int vc,
      const uint16_t* i,
      int ic,
      const std::vector<ImTextureID>& t,
      const void* u,
      size_t ub) override {
    if (record)
      mock_deferred_renderer::draw_gpu(p, v, vc, i, ic, t, u, ub);
  }
  void start() {
    bytes = quads = calls = hash = 0;
    draws.clear(), uploads.clear(), batches.clear(), pass_descs.clear();
  }
};

using options = std::map<std::string, std::string>;

std::vector<std::string> split(const std::string& s, char c) {
  std::vector<std::string> out;
  std::stringstream in(s);
  for (std::string part; std::getline(in, part, c);)
    out.push_back(part);
  return out;
}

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

  void run(options o) {
    const auto size = split(o["size"], 'x');
    const int columns = std::stoi(size[0]), rows = std::stoi(size[1]), levels = std::stoi(o["levels"]);
    const std::string name = "Bench" + std::to_string(++scenes_);
    auto scene = host_.ctx->scene_manager->create(bdg::bison::key_t{name});
    (*scene)["cell_size"_key] = kCell;
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*layer_)["sort_mode"_key] = bdg::bison::key_t{o["sort"]};
    scene->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    host_.ctx->scene_manager->set_active(bdg::bison::key_t{name});
    const float cx = columns * kCell * 0.5f, cy = rows * kCell * 0.5f;
    auto camera = add<genie::camera_component>("Camera", "CameraComponent", cx, cy);
    (*camera)["orthographic_size"_key] = std::max(columns, rows) * kCell;
    if (o["view"] == "iso")
      (*camera)["view_pitch"_key] = "Isometric"_key;
    if (o["view"] == "side")
      (*camera)["view_pitch"_key] = "Side"_key;
    if (o["view"] == "3d")
      (*camera)["perspective"_key] = 0.3f;
    auto map = add<genie::tilemap_component>("Map", "TilemapComponent", 0.0f, 0.0f);
    map->set_tileset("tilesets/b.tileset");
    (*map)["cast_shadows"_key] = o["light"] != "none";
    (*map)["receive_shadows"_key] = o["receive"] == "1";
    (*map)["ambient_occlusion"_key] = o["ao"] == "1";
    if (o["light"] != "none")
      for (int i = 0; i < std::stoi(o["suns"]); ++i) {
        auto l = add<genie::light_component>("Light" + std::to_string(i), "LightComponent", cx + 40.0f * i, cy);
        (*l)["cast_shadows"_key] = true;
        (*l)["range"_key] = 2000.0f;
        if (o["light"] == "sun")
          (*l)["light_type"_key] = "Directional"_key;
      }
    std::vector<genie::tile_coord> cells;
    for (int32_t y = 0; y < rows; ++y)
      for (int32_t x = 0; x < columns; ++x)
        cells.push_back({x, y});
    using genie::tile_face;
    for (int32_t level = 0; level < levels; ++level) {
      if (o["paint"] == "1" || o["shape"] == "tiles") {
        const std::vector<int32_t> floor(cells.size(), 1), wall(cells.size(), 2);
        map->set_tiles(cells, floor, std::nullopt, {tile_face::floor, level + 1});
        for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
          map->set_tiles(cells, wall, std::nullopt, {side, level});
      }
      if (o["shape"] == "mix") {
        const auto& all = genie::block_shape_catalogue();
        for (size_t i = 0; i < all.size(); ++i) {
          std::vector<genie::tile_coord> some;
          for (size_t c = i; c < cells.size(); c += all.size())
            some.push_back(cells[c]);
          map->set_blocks(some, level, genie::block_ref{all[i].id, static_cast<uint8_t>(i % 4), false, {}, 1});
        }
      } else if (o["shape"] == "thin") {
        map->set_blocks(cells, level, genie::block_ref{15, 0, false, {}, 1});
      } else if (o["shape"] != "tiles") {
        map->set_blocks(cells, level, genie::block_ref{*genie::parse_block_shape(o["shape"]), 0, false, {}, 1});
      }
    }
    frames(o, name);
    host_.ctx->scene_manager->unload(bdg::bison::key_t{name});
  }

 private:
  void frames(options& o, const std::string& scene) {
    using clock = std::chrono::steady_clock;
    const bool phases = o["phases"] == "1";
    renderer_.record = o["sink"] == "mock";
    renderer_.hashing = o["sink"] == "hash";
    std::vector<double> times;
    std::map<perf::system_id, std::vector<double>> parts;
    uint64_t allocs = 0;
    auto& monitor = perf::monitor::instance();
    if (phases)
      monitor.acquire();
    const auto begin = clock::now();
    const int limit = std::stoi(o["frames"]);
    const double budget = std::stod(o["ms"]);
    for (int i = 0; i < limit + 3; ++i) {
      renderer_.start();
      auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
      (*vp)["width"_key] = int32_t{1200};
      (*vp)["height"_key] = int32_t{1200};
      (*vp)["scene"_key] = scene;
      (*vp)["game_view"_key] = true;
      if (phases)
        monitor.begin_frame();
      ImGui::NewFrame();
      ImGui::Begin("W");
      const uint64_t before = g_allocs.load();
      const auto t0 = clock::now();
      genie::render_viewport(renderer_, *vp, *host_.ctx);
      const double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
      allocs = g_allocs.load() - before;
      ImGui::End();
      ImGui::EndFrame();
      if (phases)
        monitor.end_frame();
      if (i > 2) { // the first ones resolve everything
        times.push_back(ms);
        if (phases) {
          const auto snap = monitor.take_snapshot(1);
          if (!snap.frames.empty())
            for (const auto id : kPhases)
              parts[id].push_back(snap.frames.back().systems[static_cast<size_t>(id)]);
        }
      }
      if (times.size() >= 5 && std::chrono::duration<double, std::milli>(clock::now() - begin).count() > budget)
        break;
    }
    if (phases)
      monitor.release();
    std::printf(
        "%-13s %-4s %-5s %-4s %-7s L%-2s %8.2f ms  quads %7zu calls %5zu  upload %8zu B  allocs %7llu  n=%zu",
        o["shape"].c_str(),
        o["view"].c_str(),
        o["sort"].c_str(),
        o["light"].c_str(),
        o["size"].c_str(),
        o["levels"].c_str(),
        median(times),
        renderer_.quads,
        renderer_.calls,
        renderer_.bytes,
        static_cast<unsigned long long>(allocs),
        times.size());
    if (renderer_.hashing)
      std::printf("  hash %016zx", renderer_.hash);
    if (phases)
      std::printf(
          "  | sort %.2f build %.2f pass %.2f shadow %.2f light %.2f",
          median(parts[kPhases[0]]),
          median(parts[kPhases[1]]),
          median(parts[kPhases[2]]),
          median(parts[kPhases[3]]),
          median(parts[kPhases[4]]));
    std::printf("\n");
    std::fflush(stdout);
  }

  static constexpr perf::system_id kPhases[] = {
      perf::system_id::cull_sort,
      perf::system_id::geometry_build,
      perf::system_id::geometry_pass,
      perf::system_id::shadows,
      perf::system_id::lighting};

  static double median(std::vector<double> v) {
    if (v.empty())
      return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  }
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
  null_sink renderer_;
  std::shared_ptr<genie::layer> layer_;
  int scenes_ = 0;
};

void sweep(bench& b, options& o, options::iterator at) {
  if (at == o.end()) {
    b.run(o);
    return;
  }
  const std::string key = at->first;
  for (const std::string& value : split(at->second, ',')) {
    options one = o;
    one[key] = value;
    sweep(b, one, std::next(one.find(key)));
  }
}

} // namespace

int main(int argc, char** argv) {
  options o{
      {"shape", "cube"},
      {"view", "iso"},
      {"sort", "YSort"},
      {"light", "none"},
      {"suns", "1"},
      {"size", "25x20"},
      {"levels", "1"},
      {"paint", "1"},
      {"receive", "1"},
      {"ao", "0"},
      {"sink", "null"},
      {"frames", "31"},
      {"ms", "1500"},
      {"phases", "0"}};
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    const size_t eq = arg.find('=');
    if (eq == std::string::npos || !o.count(arg.substr(0, eq))) {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 1;
    }
    o[arg.substr(0, eq)] = arg.substr(eq + 1);
  }
  genie::register_engine_classes();
  bench b;
  sweep(b, o, o.begin());
  return 0;
}
