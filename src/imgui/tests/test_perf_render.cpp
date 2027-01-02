// MIT License © 2026 Binary Dice Games
/**
 * @file test_perf_render.cpp
 * @brief System timings and counters measured over a real scene with the
 *        mock renderer (spec/38_performance_panel PLAN steps 2 and 3).
 */
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/config/config.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/perf/perf_stats.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace perf = bdg::genie::perf;
using genie::test::mock_deferred_renderer;

namespace {

class PerfRenderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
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
    host_ = std::make_unique<genie::test::session_host>(std::make_unique<wish::null_renderer>());
    host_->start();
    ASSERT_NE(host_->ctx, nullptr);
    perf::monitor::instance().acquire();
  }

  void TearDown() override {
    perf::monitor::instance().release();
    host_.reset();
    ImGui::DestroyContext(imgui_);
  }

  genie::context& gs() { return *host_->ctx; }

  void write(const std::string& rel, const std::string& text) {
    const auto full = gs().resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary | std::ios::trunc) << text;
  }

  /// The image of a one-image atlas of its own.
  std::string atlas_image(const std::string& name) {
    write("textures/" + name + ".atlas",
        genie::test::baked_atlas(
            R"({"page_size": 64, "filter": "linear", "channels": {"albedo": 1, "normal": 0, "depth": 0},)"
            R"( "images": [{"name": "i", "page": 0, "x": 0, "y": 0, "w": 64, "h": 64}]})"));
    gs().asset_manager->load("textures/" + name + ".atlas", "AtlasAsset"_key);
    for (int i = 0; i < 400 && gs().asset_manager->loading_count() > 0; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return "textures/" + name + ".atlas#i";
  }

  std::shared_ptr<genie::object> add(const std::string& name, float x) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, 0.0f);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    layer_->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  }

  void add_sprite(const std::string& name, float x, float size, const std::string& image) {
    auto obj = add(name, x);
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = size;
    (*mesh)["height"_key] = size;
    (*mesh)["size_mode"_key] = "Manual"_key;
    mesh->set_image(image);
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  }

  void make_scene() {
    auto scene = gs().scene_manager->create("Perf"_key);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    gs().scene_manager->set_active("Perf"_key);
  }

  /// One whole measured frame: simulation tick plus one 200x200 Viewport.
  void frame() {
    perf::monitor& m = perf::monitor::instance();
    m.begin_frame();
    genie::update_session(gpu_, gs());
    auto viewport = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*viewport)["width"_key] = 200;
    (*viewport)["height"_key] = 200;
    (*viewport)["scene"_key] = std::string{"Perf"};
    ImGui::NewFrame();
    ImGui::Begin("w");
    genie::render_viewport(gpu_, *viewport, gs());
    ImGui::End();
    ImGui::EndFrame();
    m.end_frame();
  }

  perf::summary latest() { return perf::summarize(perf::monitor::instance().take_snapshot(1), 16.7); }

  ImGuiContext* imgui_ = nullptr;
  std::unique_ptr<genie::test::session_host> host_;
  mock_deferred_renderer gpu_;
  std::shared_ptr<genie::layer> layer_;
};

TEST_F(PerfRenderTest, CountsObjectsDrawCallsBreaksAndOverdraw) {
  make_scene();
  const std::string a = atlas_image("a");
  const std::string b = atlas_image("b");
  add_sprite("Full1", 0.0f, 200.0f, a);
  add_sprite("Full2", 0.0f, 200.0f, b);
  add_sprite("Away", 5000.0f, 10.0f, a);
  frame();
  const perf::summary s = latest();
  using perf::counter_id;
  EXPECT_EQ(s.counter(counter_id::objects_total), 3);
  EXPECT_EQ(s.counter(counter_id::objects_drawable), 3);
  EXPECT_EQ(s.counter(counter_id::objects_visible), 2);
  // Both images share one batch (spec/66 REN-1).
  EXPECT_EQ(s.counter(counter_id::breaks_texture), 0);
  EXPECT_EQ(s.counter(counter_id::breaks_shader), 0);
  EXPECT_EQ(s.counter(counter_id::draw_calls), 2); // one run + lighting
  EXPECT_EQ(s.counter(counter_id::render_passes), 2);
  EXPECT_EQ(s.counter(counter_id::triangles), 4);
  EXPECT_NEAR(s.counter(counter_id::overdraw), 2.0, 1e-3);
  ASSERT_EQ(s.layers.size(), 1u);
  EXPECT_EQ(s.layers[0].total, 3);
  EXPECT_EQ(s.layers[0].visible, 2);
  EXPECT_GT(s.system(perf::system_id::geometry_build).last, 0.0);
  EXPECT_GT(s.system(perf::system_id::cull_sort).last, 0.0);
}

TEST_F(PerfRenderTest, CountsABreakWhenTheTextureSlotsRunOut) {
  const auto config_path = std::filesystem::temp_directory_path() / "genie_perf_render_slots.json";
  std::ofstream(config_path) << R"({"render": {"batch_textures": 1}})";
  genie::config::load(config_path.string());
  make_scene();
  add_sprite("Full1", 0.0f, 200.0f, atlas_image("a"));
  add_sprite("Full2", 0.0f, 200.0f, atlas_image("b"));
  frame();
  std::filesystem::remove(config_path);
  genie::config::load(config_path.string()); // missing: back to the defaults
  const perf::summary s = latest();
  using perf::counter_id;
  EXPECT_EQ(s.counter(counter_id::breaks_texture), 1);
  EXPECT_EQ(s.counter(counter_id::draw_calls), 3); // two runs + lighting
}

TEST_F(PerfRenderTest, CountsLightsAndDroppedShadowLights) {
  make_scene();
  for (int i = 0; i < 6; ++i) {
    auto obj = add("Light" + std::to_string(i), i == 5 ? 100000.0f : 0.0f);
    auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
    (*light)["cast_shadows"_key] = true;
    (*light)["range"_key] = 50.0f;
    obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  }
  frame();
  const perf::summary s = latest();
  using perf::counter_id;
  EXPECT_EQ(s.counter(counter_id::lights_total), 6);
  EXPECT_EQ(s.counter(counter_id::lights_in_view), 5);
  EXPECT_EQ(s.counter(counter_id::shadow_lights), 4);
  EXPECT_EQ(s.counter(counter_id::shadow_lights_dropped), 2);
}

TEST_F(PerfRenderTest, PlayAndStopClearTheHistory) {
  make_scene();
  using state = genie::context::simulation_state;
  gs().simulation = static_cast<int32_t>(state::stopped);
  for (int i = 0; i < 3; ++i)
    frame();
  gs().simulation = static_cast<int32_t>(state::running);
  frame();
  EXPECT_LT(perf::monitor::instance().take_snapshot(10).frames.size(), 3u);
}

TEST_F(PerfRenderTest, AttributesScriptTimeToTheAsset) {
  make_scene();
  write("scripts/busy.py", R"(
from genie import Behaviour
class Busy(Behaviour):
    def on_tick(self, dt):
        self.n = sum(range(200))
)");
  auto obj = add("Worker", 0.0f);
  auto scripts = dynamic::instantiate<genie::script_component>("genie"_key, "ScriptComponent"_key);
  scripts->add_slot("scripts/busy.py");
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(scripts)});
  gs().scene_manager->find("Perf"_key)->reindex_objects();
  // The asset decodes on a worker; scripts start once it has.
  perf::summary s;
  const auto credited = [&s] {
    return std::any_of(s.attributions.begin(), s.attributions.end(), [](const perf::attribution_summary& a) {
      return a.kind == perf::attribution_kind::script && a.name == "scripts/busy.py";
    });
  };
  for (int i = 0; i < 200; ++i) {
    frame();
    s = latest();
    if (credited())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(credited());
  EXPECT_GT(s.system(perf::system_id::scripts).last, 0.0);
  EXPECT_EQ(s.counter(perf::counter_id::script_instances), 1);
}

} // namespace
