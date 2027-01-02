// MIT License © 2026 Binary Dice Games
//
// Post-processing chain rendered on the real backends (spec/34_post_processing
// PLAN step 5): sdl3_gl on llvmpipe and sdl3_gpu on lavapipe, through
// render_scene_offscreen() with the scene's camera. The scene is empty, so
// the camera background (painted by the chain's compose pass) is a
// deterministic input every effect transforms. Effects are baked by the real
// postfx toolchain (glslc) into the session's resource dir; tests skip when
// glslc or the backend is unavailable.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/config/config.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/postfx_toolchain.hpp"

#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif

#include <server/renderer.hpp>

#include <stb_image_write.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <thread>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace toolchains = bdg::genie::toolchains;
namespace test = bdg::genie::test;

namespace {

bool have_glslc() {
#ifdef _WIN32
  return std::system("glslc --version >NUL 2>&1") == 0;
#else
  return std::system("glslc --version >/dev/null 2>&1") == 0;
#endif
}

/// @brief One test effect: GLSL body plus its declaration (without sources).
struct effect_source {
  std::string name;
  std::string declaration; ///< .meta fields after "sources", e.g. "\"stage\": \"Scene\", ..."
  std::string body;
};

const std::vector<effect_source>& test_effects() {
  static const std::vector<effect_source> effects = {
      {"passthrough", R"("passes": [{"name": "main"}])", "void main() { pp_finish(texture(source, v_uv)); }\n"},
      {"invert", R"("passes": [{"name": "main"}])",
          "void main() { vec4 c = texture(source, v_uv); pp_finish(vec4(1.0 - c.rgb, c.a)); }\n"},
      {"scale", R"("stage": "Scene", "params": [{"name": "factor", "default_value": [4]}],
                   "passes": [{"name": "main"}])",
          "void main() { vec4 c = texture(source, v_uv); pp_finish(vec4(c.rgb * factor, c.a)); }\n"},
      {"history", R"("history": 1, "passes": [{"name": "main", "inputs": ["history0"]}])",
          "void main() { pp_finish(texture(history0, v_uv)); }\n"},
      {"accumulate", R"("feedback": true, "passes": [{"name": "main", "inputs": ["feedback"]}])",
          "void main() { vec4 f = texture(feedback, v_uv); pp_finish(vec4(f.r + 0.1, 0.0, 0.0, 1.0)); }\n"},
      {"trail", R"("feedback": true, "passes": [{"name": "main", "inputs": ["source", "feedback"]}])",
          "void main() {\n"
          "  float t = fract(pp_time.x + pp_time.w * 0.13 + pp_seed) + pp_pointer.x;\n"
          "  pp_finish(vec4(texture(source, v_uv).rgb * t * 0.3 + texture(feedback, v_uv).rgb * 0.7, 1.0));\n"
          "}\n"},
      {"checker", R"("passes": [{"name": "main"}])",
          "void main() {\n"
          "  vec2 cell = floor(v_uv * pp_output_size.xy);\n"
          "  float c = mod(cell.x + cell.y, 2.0);\n"
          "  pp_finish(vec4(c, c, c, 1.0));\n"
          "}\n"},
      {"show_mask", R"("passes": [{"name": "main", "inputs": ["mask"]}])",
          "void main() { pp_finish(vec4(genie_mask(v_uv), 1.0)); }\n"},
      {"show_depth", R"("stage": "Scene", "passes": [{"name": "main", "inputs": ["depth"]}])",
          "void main() { pp_finish(vec4(vec3(genie_distance(v_uv)), 1.0)); }\n"},
      {"show_motion", R"("passes": [{"name": "main", "inputs": ["motion"]}])",
          "void main() { pp_finish(vec4(genie_velocity(v_uv) / 64.0 * 0.5 + 0.5, 0.0, 1.0)); }\n"},
      {"show_light", R"("stage": "Scene", "passes": [{"name": "main", "inputs": ["light"]}])",
          "void main() { pp_finish(vec4(genie_light(v_uv), 1.0)); }\n"},
      {"twopass", R"("passes": [{"name": "half", "scale": 0.5, "inputs": ["source"]}, {"name": "main", "inputs": ["pass:half"]}])",
          ""}, // bodies per pass below
  };
  return effects;
}

/// @brief Bakes every test effect into @p resource_dir/postfx.
bool bake_effects(const std::filesystem::path& resource_dir, std::string& error) {
  const auto src = resource_dir / "postfx_src";
  const auto out = resource_dir / "postfx";
  std::filesystem::create_directories(src);
  std::filesystem::create_directories(out);
  toolchains::postfx_toolchain toolchain{"glslc"};
  for (const effect_source& fx : test_effects()) {
    std::string sources;
    if (fx.name == "twopass") {
      std::ofstream(src / "twopass_half.post.glsl")
          << "void main() { pp_finish(texture(source, v_uv) * 0.5); }\n";
      std::ofstream(src / "twopass_main.post.glsl") << "void main() { pp_finish(texture(pass_half, v_uv) * 2.0); }\n";
      sources = R"([{"role": "half", "path": "twopass_half.post.glsl"}, {"role": "main", "path": "twopass_main.post.glsl"}])";
    } else {
      std::ofstream(src / (fx.name + ".post.glsl")) << fx.body;
      sources = R"([{"role": "main", "path": ")" + fx.name + R"(.post.glsl"}])";
    }
    const auto meta_path = src / (fx.name + ".meta");
    std::ofstream(meta_path) << R"({"toolchain": "postfx", "sources": )" << sources << ", " << fx.declaration << "}";
    std::string parse_error;
    auto meta = toolchains::parse_asset_meta(meta_path, parse_error);
    if (!meta) {
      error = parse_error;
      return false;
    }
    std::unordered_map<std::string, std::filesystem::path> resolved;
    for (const auto& s : meta->sources)
      resolved[s.role] = src / s.relative_path;
    std::vector<std::filesystem::path> outputs;
    toolchains::toolchain_input input{meta->output_name, meta->raw, resolved, out, false, meta_path};
    if (!toolchain.process(input, outputs, error))
      return false;
  }
  return true;
}

const std::array<float, 4> kBackground{0.2f, 0.4f, 0.6f, 1.0f};

/// @brief Saves and loads "PostScene": an empty layer plus a camera object.
void make_scene(genie::context& gs) {
  auto cam_obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  cam_obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  (*cam)["background_color"_key] = std::vector<float>(kBackground.begin(), kBackground.end());
  cam_obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam_obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("post_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("post_scene.bin", "PostScene"_key), nullptr);
}

/// @brief A white 64x64 atlas page and a 10x10 sprite showing it
///        at the origin of a new layer "Sprites" in "PostScene" (returned).
genie::object* add_sprite(genie::context& gs, float camera_distance = 1.0f) {
  const auto dir = gs.resource_dir / "textures";
  std::filesystem::create_directories(dir);
  std::vector<uint8_t> white(64 * 64 * 4, 255);
  stbi_write_png((dir / "white.albedo.0.png").string().c_str(), 64, 64, 4, white.data(), 64 * 4);
  genie::test::write_baked_atlas(dir / "white.atlas",
      R"({"page_size": 64, "filter": "nearest", "channels": {"albedo": 1, "normal": 0, "depth": 0}, )"
      R"("images": [{"name": "w", "page": 0, "x": 0, "y": 0, "w": 64, "h": 64}]})");
  auto atlas = gs.asset_manager->load("textures/white.atlas", "AtlasAsset"_key);
  for (int i = 0; i < 400 && atlas->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 10.0f;
  mesh->set_image("textures/white.atlas#w");
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["camera_distance"_key] = camera_distance;
  lyr->add_object("Sprite"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  gs.scene_manager->find("PostScene"_key)->add_layer("Sprites"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  return obj.get();
}

/// @brief A "MMMM" label (font size @p size, colour @p color) at the origin,
///        on a new layer @p layer_name with draw order @p order.
genie::text_component* add_label(genie::context& gs, const std::string& layer_name, int32_t order,
    std::array<float, 4> color, bool lit = false, float size = 12.0f) {
  std::filesystem::create_directories(gs.resource_dir / "fonts");
  std::filesystem::copy_file(GENIE_TEST_FONT, gs.resource_dir / "fonts" / "test.ttf",
      std::filesystem::copy_options::overwrite_existing);
  auto font = gs.asset_manager->load("fonts/test.ttf", "FontAsset"_key);
  for (int i = 0; i < 400 && font->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 16.0f;
  (*text)["height"_key] = 16.0f;
  (*text)["text"_key] = std::string{"MM\nMM"};
  (*text)["font_size"_key] = size;
  (*text)["color"_key] = std::vector<float>(color.begin(), color.end());
  (*text)["lit"_key] = lit;
  text->set_font_name("fonts/test.ttf");
  obj->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["order"_key] = order;
  lyr->add_object("Label"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  gs.scene_manager->find("PostScene"_key)
      ->add_layer(bdg::bison::key_t{layer_name}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  return text.get();
}

genie::camera_component* scene_camera(genie::context& gs) {
  genie::camera_component* found = nullptr;
  gs.scene_manager->find("PostScene"_key)
      ->for_each_component<genie::camera_component>("CameraComponent"_key,
          [&](genie::layer&, genie::object&, genie::camera_component& c) { found = &c; });
  return found;
}

/// @brief Requests @p path and waits until it settles.
bool wait_loaded(genie::asset_manager& am, const std::string& path) {
  auto a = am.load(path, "PostEffectAsset"_key);
  for (int i = 0; i < 400 && a && a->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return a && a->state().id == "loaded"_key.id;
}

std::string fx(const std::string& name) {
  return "postfx/" + name + ".postfx";
}

enum class backend { gl, gpu };

class PostProcessingRenderTest : public ::testing::TestWithParam<backend> {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    if (!have_glslc())
      GTEST_SKIP() << "glslc not on PATH";
    const backend kind = GetParam();
#ifdef GENIE_SDL3_GL_ENABLED
    if (kind == backend::gl)
      renderer_ = std::make_unique<genie::sdl3_gl_renderer>("post test", 64, 64, 16);
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
    if (kind == backend::gpu)
      renderer_ = std::make_unique<genie::sdl3_gpu_renderer>("post test", 64, 64, 16);
#endif
    if (!renderer_)
      GTEST_SKIP() << "backend not compiled in";
    try {
      renderer_->setup();
    } catch (const std::exception& e) {
      renderer_.reset();
      GTEST_SKIP() << "backend unavailable: " << e.what();
    }
    gpu_ = dynamic_cast<genie::deferred_capable_renderer*>(renderer_.get());
    host_.start();
    gs_ = host_.ctx;
    std::string error;
    ASSERT_TRUE(bake_effects(gs_->resource_dir, error)) << error;
    for (const effect_source& e : test_effects())
      ASSERT_TRUE(wait_loaded(*gs_->asset_manager, fx(e.name))) << e.name;
    make_scene(*gs_);
    cam_ = scene_camera(*gs_);
    ASSERT_NE(cam_, nullptr);
  }

  void TearDown() override {
    host_.stop();
    if (renderer_)
      renderer_->teardown();
  }

  /// @brief One frame; returns the offscreen image's pixel (@p x, @p y).
  std::array<int, 4> frame(int size = 16, int x = 8, int y = 8) {
    std::vector<uint8_t> rgba;
    genie::offscreen_view view;
    view.use_scene_camera = true;
    renderer_->begin_frame();
    ImGui::Begin("post test");
    const bool ok = genie::render_scene_offscreen(*renderer_, *gs_, "PostScene", size, view, rgba);
    ImGui::End();
    renderer_->end_frame();
    last_ = rgba;
    last_size_ = size;
    EXPECT_TRUE(ok);
    if (!ok || rgba.size() < static_cast<size_t>(size * size * 4))
      return {-1, -1, -1, -1};
    const uint8_t* p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
    return {p[0], p[1], p[2], p[3]};
  }

  /// @brief One frame of the scene as @p view says; returns its pixels.
  std::vector<uint8_t> offscreen(genie::offscreen_view view, int size = 16) {
    std::vector<uint8_t> rgba;
    view.use_scene_camera = true;
    in_frame([&] { EXPECT_TRUE(genie::render_scene_offscreen(*renderer_, *gs_, "PostScene", size, view, rgba)); });
    return rgba;
  }

  template <typename Fn>
  void in_frame(Fn&& fn) {
    renderer_->begin_frame();
    ImGui::Begin("post test");
    fn();
    ImGui::End();
    renderer_->end_frame();
  }

  /// @brief Pixels of the last frame within @p tol of (@p r, @p g, @p b).
  int count_color(float r, float g, float b, int tol = 40) const {
    int n = 0;
    for (size_t i = 0; i + 3 < last_.size(); i += 4) {
      if (std::abs(last_[i] - r * 255.0f) <= tol && std::abs(last_[i + 1] - g * 255.0f) <= tol &&
          std::abs(last_[i + 2] - b * 255.0f) <= tol)
        ++n;
    }
    return n;
  }

  static void expect_near(const std::array<int, 4>& px, float r, float g, float b, int tolerance = 3) {
    EXPECT_NEAR(px[0], r * 255.0f, tolerance);
    EXPECT_NEAR(px[1], g * 255.0f, tolerance);
    EXPECT_NEAR(px[2], b * 255.0f, tolerance);
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  std::unique_ptr<wish::imgui_renderer> renderer_;
  genie::deferred_capable_renderer* gpu_ = nullptr;
  genie::camera_component* cam_ = nullptr;
  std::vector<uint8_t> last_;
  int last_size_ = 0;
};

} // namespace

TEST_P(PostProcessingRenderTest, NoSlotsKeepsTheLitTarget) {
  // Goal 3: no chain -- the readback is the lit target (nothing drawn: clear).
  const auto px = frame();
  EXPECT_EQ(px[3], 0);
}

TEST_P(PostProcessingRenderTest, PassthroughShowsTheBackground) {
  cam_->add_effect(fx("passthrough"));
  const auto px = frame();
  expect_near(px, kBackground[0], kBackground[1], kBackground[2]);
  EXPECT_EQ(px[3], 255);
}

TEST_P(PostProcessingRenderTest, InvertAndWeight) {
  cam_->add_effect(fx("invert"));
  expect_near(frame(), 1.0f - kBackground[0], 1.0f - kBackground[1], 1.0f - kBackground[2]);
  cam_->set_effect_weight(0, 0.5f);
  expect_near(frame(), 0.5f, 0.5f, 0.5f);
  cam_->set_effect_enabled(0, false);
  EXPECT_EQ(frame()[3], 0); // disabled: no chain at all
}

TEST_P(PostProcessingRenderTest, TheConfigurationCanTurnEffectsOff) {
  cam_->add_effect(fx("invert"));
  genie::config::load_layers({extensions::from_json(R"({"render": {"post_processing": false}})")});
  EXPECT_EQ(frame()[3], 0); // no chain at all
  genie::config::load_layers({});
  expect_near(frame(), 1.0f - kBackground[0], 1.0f - kBackground[1], 1.0f - kBackground[2]);
}

TEST_P(PostProcessingRenderTest, ParamOverrideAndResolveTint) {
  cam_->add_effect(fx("scale"));          // Scene stage, x4 by default
  cam_->set_effect_param(0, "factor", {0.5f});
  expect_near(frame(), kBackground[0] * 0.5f, kBackground[1] * 0.5f, kBackground[2] * 0.5f);
  cam_->set_effect_param(0, "factor", {1.0f});
  (*cam_)["exposure"_key] = 0.5f;          // the resolve's exposure
  expect_near(frame(), kBackground[0] * 0.5f, kBackground[1] * 0.5f, kBackground[2] * 0.5f);
  (*cam_)["exposure"_key] = 1.0f;
  (*cam_)["color_filter"_key] = std::vector<float>{1.0f, 0.0f, 1.0f};
  expect_near(frame(), kBackground[0], 0.0f, kBackground[2]);
}

TEST_P(PostProcessingRenderTest, HdrKeepsValuesAboveOneAndFallsBackToClamping) {
  if (!gpu_->supports_target_format(genie::gpu_target_format::RGBA16F))
    GTEST_SKIP() << "no RGBA16F targets";
  // Scene stage: x4 then x0.25 -- exact with HDR, clamped without.
  cam_->add_effect(fx("scale"));
  cam_->add_effect(fx("scale"));
  cam_->set_effect_param(1, "factor", {0.25f});
  (*cam_)["hdr"_key] = true;
  expect_near(frame(), kBackground[0], kBackground[1], kBackground[2]);
  gpu_->force_rgba8_targets(true);
  expect_near(frame(), 0.25f * std::min(1.0f, 4 * kBackground[0]), 0.25f, 0.25f);
  gpu_->force_rgba8_targets(false);
}

TEST_P(PostProcessingRenderTest, HistoryIsThePreviousFinalFrameAndResetsOnACut) {
  cam_->add_effect(fx("history"));
  // Frame 1: no history yet -> the current scene.
  expect_near(frame(), kBackground[0], kBackground[1], kBackground[2]);
  // Frame 2 with a new background: history0 is frame 1's output.
  (*cam_)["background_color"_key] = std::vector<float>{1.0f, 0.0f, 0.0f, 1.0f};
  expect_near(frame(), kBackground[0], kBackground[1], kBackground[2]);
  // A cut: history is the current scene again.
  cam_->reset_history();
  expect_near(frame(), 1.0f, 0.0f, 0.0f);
}

TEST_P(PostProcessingRenderTest, FeedbackAccumulatesAcrossFrames) {
  cam_->add_effect(fx("accumulate"));
  EXPECT_NEAR(frame()[0], (kBackground[0] + 0.1f) * 255.0f, 3); // no feedback yet: the input
  EXPECT_NEAR(frame()[0], (kBackground[0] + 0.2f) * 255.0f, 3);
  EXPECT_NEAR(frame()[0], (kBackground[0] + 0.3f) * 255.0f, 3);
}

// ── Repeatable renders (spec/63_shader_thumbnails/DESIGN.md section 5.1) ────

TEST_P(PostProcessingRenderTest, FixedInputsRepeatExactly) {
  cam_->add_effect(fx("trail"));
  constexpr uint64_t kKey = 4242;
  const auto run = [&](bool other_views) {
    in_frame([&] { genie::release_post_state(*gpu_, kKey); });
    std::vector<uint8_t> last;
    for (uint64_t i = 0; i < 4; ++i) {
      genie::offscreen_view view;
      view.fixed_inputs = genie::offscreen_inputs{1.0 + static_cast<double>(i) / 60.0, i, {}};
      view.state_key = kKey;
      last = offscreen(view);
      if (other_views)
        frame(24);
    }
    return last;
  };
  const auto first = run(false);
  // Long after, and with another viewport's chain in between: neither the
  // frame counter nor the other chain's expiry reaches this one.
  for (int i = 0; i < 150; ++i)
    in_frame([] {});
  EXPECT_EQ(run(true), first);
  genie::offscreen_view later;
  later.fixed_inputs = genie::offscreen_inputs{1.3, 9, {}};
  later.state_key = kKey;
  EXPECT_NE(offscreen(later), first);
}

TEST_P(PostProcessingRenderTest, TheReportSaysWhatRan) {
  genie::offscreen_report report;
  genie::offscreen_view view;
  view.report = &report;
  view.readback = false;
  cam_->add_effect(fx("invert"));
  EXPECT_TRUE(offscreen(view).empty()) << "nothing is read back";
  EXPECT_EQ(report.effects_run, 1);
  EXPECT_EQ(report.effects_failed, 0);
  if (GetParam() == backend::gpu)
    return; // invalid SPIR-V is undefined behaviour for the Vulkan driver
  const auto dir = gs_->resource_dir / "postfx";
  std::filesystem::copy_file(dir / "passthrough.postfx", dir / "broken.postfx");
  std::ofstream(dir / "passthrough.main.frag.glsl", std::ios::trunc) << "#version 330 core\nnonsense\n";
  ASSERT_TRUE(wait_loaded(*gs_->asset_manager, fx("broken")));
  cam_->add_effect(fx("broken"));
  offscreen(view);
  EXPECT_EQ(report.effects_run, 1);
  EXPECT_EQ(report.effects_failed, 1);
  EXPECT_FALSE(report.error.empty());
}

TEST_P(PostProcessingRenderTest, AnOutputTargetKeepsItsPicture) {
  cam_->add_effect(fx("passthrough"));
  std::vector<uint8_t> kept, other;
  in_frame([&] {
    genie::offscreen_report report;
    genie::offscreen_view view;
    view.use_scene_camera = true;
    view.readback = false;
    view.output_id = 99;
    view.report = &report;
    EXPECT_TRUE(genie::render_scene_offscreen(*renderer_, *gs_, "PostScene", 16, view, kept));
    ASSERT_TRUE(report.texture);
    // Another view of the same size, in another colour.
    (*cam_)["background_color"_key] = std::vector<float>{1.0f, 0.0f, 0.0f, 1.0f};
    genie::offscreen_view second;
    second.use_scene_camera = true;
    second.slot = 1;
    EXPECT_TRUE(genie::render_scene_offscreen(*renderer_, *gs_, "PostScene", 16, second, other));
    EXPECT_TRUE(gpu_->read_gpu_target(genie::copy_to_target(*gpu_, report.texture, 98, 16, 16), 0, kept));
  });
  ASSERT_EQ(kept.size(), other.size());
  EXPECT_NEAR(kept[0], kBackground[0] * 255.0f, 3);
  EXPECT_NEAR(other[0], 255, 3);
}

TEST_P(PostProcessingRenderTest, InternalResolutionUpscalesWithHardTexelEdges) {
  cam_->add_effect(fx("checker"));
  (*cam_)["internal_resolution"_key] = std::vector<float>{4.0f, 4.0f};
  frame(16);
  ASSERT_EQ(last_.size(), 16u * 16u * 4u);
  auto px = [&](int x, int y) { return last_[(static_cast<size_t>(y) * 16 + x) * 4]; };
  // Each internal texel covers a 4x4 block of one value.
  for (int by = 0; by < 4; ++by)
    for (int bx = 0; bx < 4; ++bx) {
      const uint8_t expected = ((bx + by) % 2) ? 255 : 0;
      for (int y = by * 4; y < by * 4 + 4; ++y)
        for (int x = bx * 4; x < bx * 4 + 4; ++x)
          ASSERT_EQ(px(x, y), expected) << x << "," << y;
    }
}

TEST_P(PostProcessingRenderTest, AResolutionLimitKeepsTheFrameOfTheView) {
  const auto limited = [](int pixels) {
    genie::config::load_layers(
        {extensions::from_json(R"({"render": {"max_resolution": )" + std::to_string(pixels) + "}}")});
  };
  add_sprite(*gs_);
  cam_->add_effect(fx("passthrough")); // a readback without a chain has no background
  (*cam_)["orthographic_size"_key] = 64.0f; // 1 unit per pixel at 128 px
  frame(128);
  const std::vector<uint8_t> full = last_;
  limited(128);
  frame(128);
  EXPECT_EQ(last_, full) << "the view is no larger than that";
  limited(64);
  frame(128);
  ASSERT_EQ(last_.size(), full.size());
  EXPECT_NE(last_, full);
  // The same picture, but for pixels at the sprite's edge.
  size_t different = 0;
  for (size_t i = 0; i < full.size(); ++i)
    different += std::abs(int{last_[i]} - int{full[i]}) > 8 ? 1 : 0;
  EXPECT_LT(different, full.size() / 50);
  const size_t middle = (64 * 128 + 64) * 4;
  EXPECT_NEAR(last_[middle], full[middle], 4);
  genie::config::load_layers({});
}

TEST_P(PostProcessingRenderTest, MultiPassEffectSamplesItsEarlierPass) {
  cam_->add_effect(fx("twopass")); // half-size pass x0.5, then x2
  expect_near(frame(), kBackground[0], kBackground[1], kBackground[2], 4);
}

TEST_P(PostProcessingRenderTest, AMissingEffectIsSkipped) {
  cam_->add_effect(fx("no_such_effect"));
  cam_->add_effect(fx("invert"));
  expect_near(frame(), 1.0f - kBackground[0], 1.0f - kBackground[1], 1.0f - kBackground[2]);
}

// ── Optional inputs (PLAN step 6) ──────────────────────────────────────────

TEST_P(PostProcessingRenderTest, MaskInputCarriesTheSpritesPostMask) {
  genie::object* sprite = add_sprite(*gs_);
  (*sprite->find_component("SpriteComponent"_key))["post_mask"_key] = std::vector<float>{1.0f, 0.0f, 1.0f};
  (*cam_)["orthographic_size"_key] = 8.0f; // 1 world unit per pixel at 16 px
  cam_->add_effect(fx("show_mask"));
  expect_near(frame(16, 8, 8), 1.0f, 0.0f, 1.0f);
  expect_near(frame(16, 0, 0), 0.0f, 0.0f, 0.0f); // outside the 10x10 sprite
}

TEST_P(PostProcessingRenderTest, DepthInputIsTheLayerDistanceInTheCameraRange) {
  add_sprite(*gs_, 2.0f);
  (*cam_)["orthographic_size"_key] = 4.0f; // the sprite (scaled by 1/2) still covers the centre
  cam_->add_effect(fx("show_depth"));
  const float expected = (2.0f - 0.5f) / (4.0f - 0.5f);
  expect_near(frame(16, 8, 8), expected, expected, expected);
  expect_near(frame(16, 0, 0), 1.0f, 1.0f, 1.0f); // nothing drawn: far
}

TEST_P(PostProcessingRenderTest, MotionInputHasCameraAndObjectVelocity) {
  genie::object* sprite = add_sprite(*gs_);
  (*cam_)["orthographic_size"_key] = 8.0f; // 1 px per world unit
  cam_->add_effect(fx("show_motion"));
  auto encoded = [](float px) { return (px / 64.0f * 0.5f + 0.5f); };
  {
    SCOPED_TRACE("first frame");
    expect_near(frame(16, 8, 8), 0.5f, 0.5f, 0.0f, 3); // first frame: no history
  }
  // The sprite moves 3 px right: positive x velocity.
  auto* pose = dynamic_cast<genie::pose_component*>(sprite->find_component("PoseComponent"_key));
  pose->set_position(3.0f, 0.0f);
  {
    SCOPED_TRACE("sprite moved");
    expect_near(frame(16, 8, 8), encoded(3.0f), 0.5f, 0.0f, 3);
  }
  {
    SCOPED_TRACE("static");
    // Nothing moves: zero.
    expect_near(frame(16, 8, 8), 0.5f, 0.5f, 0.0f, 3);
  }
  // The camera moves 2 px down: the static sprite moves up on screen.
  genie::object* cam_obj = nullptr;
  gs_->scene_manager->find("PostScene"_key)
      ->for_each_component<genie::camera_component>("CameraComponent"_key,
          [&](genie::layer&, genie::object& o, genie::camera_component&) { cam_obj = &o; });
  ASSERT_NE(cam_obj, nullptr);
  dynamic_cast<genie::pose_component*>(cam_obj->find_component("PoseComponent"_key))->set_position(0.0f, 2.0f);
  {
    SCOPED_TRACE("camera moved");
    expect_near(frame(16, 8, 8), encoded(0.0f), encoded(-2.0f), 0.0f, 3);
  }
}

TEST_P(PostProcessingRenderTest, LightInputIsTheIlluminationOnly) {
  add_sprite(*gs_);
  auto light_obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["light_type"_key] = "Ambient"_key;
  (*light)["color"_key] = std::vector<float>{0.5f, 0.25f, 0.0f};
  (*light)["intensity"_key] = 1.0f;
  light_obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  light_obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto lights = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lights->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light_obj)});
  gs_->scene_manager->find("PostScene"_key)->add_layer("Lights"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lights)});
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("show_light"));
  expect_near(frame(16, 8, 8), 0.5f, 0.25f, 0.0f);
}

// ── Text in the frame (PLAN step 7) ─────────────────────────────────────────

TEST_P(PostProcessingRenderTest, TextIsDrawnInTheFrameWithItsColour) {
  add_label(*gs_, "Text", 0, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 8.0f; // 1 world unit per pixel at 16 px
  cam_->add_effect(fx("passthrough"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4);         // glyph texels
  EXPECT_GT(count_color(kBackground[0], kBackground[1], kBackground[2], 3), 4); // background between
}

TEST_P(PostProcessingRenderTest, TextSortsWithSpritesByLayerOrder) {
  add_label(*gs_, "Text", -1, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("passthrough"));
  // A white sprite covering the whole view, on a layer drawn after the
  // label, hides it.
  genie::object* sprite = add_sprite(*gs_);
  (*sprite->find_component("SpriteComponent"_key))["width"_key] = 40.0f;
  (*sprite->find_component("SpriteComponent"_key))["height"_key] = 40.0f;
  frame(16);
  EXPECT_EQ(count_color(1.0f, 1.0f, 1.0f, 3), 16 * 16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
}

TEST_P(PostProcessingRenderTest, TextOverASpriteStaysVisible) {
  add_sprite(*gs_);
  add_label(*gs_, "Text", 10, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("passthrough"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4);
}

TEST_P(PostProcessingRenderTest, UnlitTextIgnoresDimLightAndLitTextDoesNot) {
  auto light_obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["light_type"_key] = "Ambient"_key;
  (*light)["color"_key] = std::vector<float>{0.2f, 0.2f, 0.2f};
  (*light)["intensity"_key] = 1.0f;
  light_obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  light_obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto lights = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lights->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light_obj)});
  gs_->scene_manager->find("PostScene"_key)->add_layer("Lights"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lights)});
  genie::text_component* label = add_label(*gs_, "Text", 0, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("passthrough"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4); // unlit: full red
  (*label)["lit"_key] = true;
  frame(16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
  EXPECT_GT(count_color(0.2f, 0.0f, 0.0f), 4); // lit by the 0.2 ambient
}

TEST_P(PostProcessingRenderTest, TextIsPostProcessedLikeEverythingElse) {
  add_label(*gs_, "Text", 0, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("invert"));
  frame(16);
  EXPECT_GT(count_color(0.0f, 1.0f, 1.0f), 4); // red text inverted to cyan
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
}

// ── Layers drawn after post-processing (PLAN step 8) ─────────────────────────

namespace {

genie::layer* layer_named(genie::context& gs, const std::string& name) {
  genie::layer* found = nullptr;
  gs.scene_manager->find("PostScene"_key)->for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) {
    if (k.id == bdg::bison::key_t{name}.id)
      found = &l;
  });
  return found;
}

/// A red label on a screen-space layer "Hud", optionally drawn after
/// post-processing.
genie::text_component* add_hud_label(genie::context& gs, bool after_post_processing, bool screen_space = true) {
  genie::text_component* label = add_label(gs, "Hud", 100, {1.0f, 0.0f, 0.0f, 1.0f});
  genie::layer* hud = layer_named(gs, "Hud");
  (*hud)["screen_space"_key] = screen_space;
  (*hud)["after_post_processing"_key] = after_post_processing;
  return label;
}

} // namespace

TEST_P(PostProcessingRenderTest, AfterPostProcessingLayerIsNotInverted) {
  add_hud_label(*gs_, true);
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("invert"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4); // the HUD keeps its red (and is in the readback)
  EXPECT_GT(count_color(1.0f - kBackground[0], 1.0f - kBackground[1], 1.0f - kBackground[2], 3), 4);
  // The same layer without the flag is post-processed.
  (*layer_named(*gs_, "Hud"))["after_post_processing"_key] = false;
  frame(16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
  EXPECT_GT(count_color(0.0f, 1.0f, 1.0f), 4);
}

// An unlit HUD skips the overlay lighting pass (the tests around this one); a
// lit one still gets it.
TEST_P(PostProcessingRenderTest, ALitAfterPostProcessingLayerIsLit) {
  genie::text_component* label = add_hud_label(*gs_, true);
  (*label)["lit"_key] = true;
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("passthrough"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4); // a scene without lights is fully lit
  auto light_obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["light_type"_key] = "Ambient"_key;
  (*light)["color"_key] = std::vector<float>{0.2f, 0.2f, 0.2f};
  (*light)["intensity"_key] = 1.0f;
  light_obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  light_obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  layer_named(*gs_, "Hud")->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light_obj)});
  frame(16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
  EXPECT_GT(count_color(0.2f, 0.0f, 0.0f), 4);
}

TEST_P(PostProcessingRenderTest, AfterPostProcessingIsIgnoredOnWorldLayers) {
  add_hud_label(*gs_, true, /*screen_space=*/false);
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("invert"));
  frame(16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
  EXPECT_GT(count_color(0.0f, 1.0f, 1.0f), 4);
}

TEST_P(PostProcessingRenderTest, HistoryDoesNotContainTheOverlay) {
  add_hud_label(*gs_, true);
  (*cam_)["orthographic_size"_key] = 8.0f;
  cam_->add_effect(fx("history"));
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4);
  // Hide the HUD: the history (last frame's chain output) shows no label.
  (*layer_named(*gs_, "Hud"))["visible"_key] = false;
  frame(16);
  EXPECT_EQ(count_color(1.0f, 0.0f, 0.0f, 60), 0);
}

TEST_P(PostProcessingRenderTest, TintedCameraLeavesTheOverlayUntinted) {
  add_hud_label(*gs_, true);
  (*cam_)["orthographic_size"_key] = 8.0f;
  (*cam_)["color_filter"_key] = std::vector<float>{0.0f, 1.0f, 1.0f}; // no slots: a resolve-only chain
  frame(16);
  EXPECT_GT(count_color(1.0f, 0.0f, 0.0f), 4);                        // overlay keeps its red
  EXPECT_GT(count_color(0.0f, kBackground[1], kBackground[2], 3), 4);  // background tinted
}

INSTANTIATE_TEST_SUITE_P(Backends, PostProcessingRenderTest, ::testing::Values(backend::gl, backend::gpu),
    [](const ::testing::TestParamInfo<backend>& info) { return info.param == backend::gl ? "sdl3_gl" : "sdl3_gpu"; });

// ── Built-in library smoke test (PLAN step 9) ────────────────────────────────

namespace {

/// Every built-in effect and preset (resources/postfx), by manifest name.
const std::vector<std::string>& builtin_effects() {
  static const std::vector<std::string> names = {"passthrough", "bloom", "depth_of_field", "tilt_shift",
      "motion_blur", "camera_motion_blur", "fog", "heat_haze", "outline", "god_rays", "lens_flare", "underwater",
      "shockwave", "color_grading", "vignette", "film_grain", "chromatic_aberration", "crt", "crt_consumer",
      "crt_arcade", "crt_mono_green", "crt_mono_amber", "vhs", "old_film", "pixelate", "palette",
      "four_shade_green", "one_bit", "sixteen_color", "posterize", "halftone", "toon_ink", "sharpen",
      "night_vision", "thermal", "glitch", "afterimage", "hit_flash", "transition", "letterbox", "ascii",
      "kuwahara"};
  return names;
}

/// Effects whose defaults visibly change the smoke scene.
bool expected_to_change(const std::string& name) {
  static const std::vector<std::string> unchanged = {"passthrough", "motion_blur", "camera_motion_blur",
      "outline", "heat_haze", "hit_flash", "transition", "afterimage", "depth_of_field", "tilt_shift", "sharpen",
      "lens_flare", "god_rays", "kuwahara", "bloom", "color_grading", "shockwave"};
  return std::find(unchanged.begin(), unchanged.end(), name) == unchanged.end();
}

} // namespace

TEST_P(PostProcessingRenderTest, EveryBuiltinEffectRenders) {
  add_sprite(*gs_);
  add_label(*gs_, "Text", 10, {1.0f, 0.0f, 0.0f, 1.0f});
  (*cam_)["orthographic_size"_key] = 16.0f;
  cam_->add_effect(fx("passthrough"));
  frame(32);
  const std::vector<uint8_t> reference = last_;
  cam_->remove_effect(0);
  ASSERT_EQ(reference.size(), 32u * 32u * 4u);

  // The effect library is a demo project asset (not an engine one): copy its
  // baked effects in, keeping the test effects baked by SetUp().
  const std::filesystem::path demo_postfx = std::filesystem::path(GENIE_DEMO_RESOURCES) / "postfx";
  if (!std::filesystem::exists(demo_postfx))
    GTEST_SKIP() << "demo project not baked";
  std::filesystem::copy(demo_postfx, gs_->resource_dir / "postfx",
      std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing);

  for (const std::string& name : builtin_effects()) {
    SCOPED_TRACE(name);
    const std::string path = "postfx/" + name + ".postfx";
    ASSERT_TRUE(wait_loaded(*gs_->asset_manager, path));
    cam_->add_effect(path);
    frame(32); // presets resolve their base on first use
    frame(32);
    ASSERT_EQ(last_.size(), reference.size());
    if (expected_to_change(name))
      EXPECT_NE(last_, reference) << "the effect left the image unchanged";
    else if (name == "passthrough")
      EXPECT_EQ(last_, reference);
    cam_->remove_effect(0);
  }
}

// ── Gallery (opt-in) ────────────────────────────────────────────────────────
//
// Set GENIE_POST_SCREENSHOT_DIR to render the demo's lighting scene through
// each built-in effect into that directory (<backend>_<effect>.png), for a
// visual review or the documentation. Skipped otherwise.

TEST_P(PostProcessingRenderTest, GalleryOfBuiltinEffectsOnTheDemo) {
  const char* out_dir = std::getenv("GENIE_POST_SCREENSHOT_DIR");
  if (!out_dir)
    GTEST_SKIP() << "set GENIE_POST_SCREENSHOT_DIR to render the gallery";
  std::filesystem::copy(GENIE_DEMO_RESOURCES, gs_->resource_dir,
      std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
  auto sc = gs_->scene_manager->load("scenes/lighting.scene", "Gallery"_key);
  ASSERT_NE(sc, nullptr);
  genie::camera_component* cam = nullptr;
  sc->for_each_component<genie::camera_component>(
      "CameraComponent"_key, [&](genie::layer&, genie::object&, genie::camera_component& c) { cam = &c; });
  if (!cam) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    obj->set_component("PoseComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
    auto c = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
    obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(c)});
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    lyr->add_object("GalleryCamera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    sc->add_layer("GalleryCamera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    cam = c.get();
  }
  (*cam)["hdr"_key] = true;
  const std::string backend_name = GetParam() == backend::gl ? "sdl3_gl" : "sdl3_gpu";
  std::vector<std::string> names{"none"};
  for (const std::string& n : builtin_effects())
    names.push_back(n);
  for (const std::string& name : names) {
    if (name != "none") {
      const std::string path = "postfx/" + name + ".postfx";
      ASSERT_TRUE(wait_loaded(*gs_->asset_manager, path)) << name;
      cam->add_effect(path);
    }
    std::vector<uint8_t> rgba;
    genie::offscreen_view view;
    view.use_scene_camera = true;
    for (int i = 0; i < 6; ++i) { // assets, feedback and history settle
      renderer_->begin_frame();
      ImGui::Begin("gallery");
      genie::render_scene_offscreen(*renderer_, *gs_, "Gallery", 384, view, rgba);
      ImGui::End();
      renderer_->end_frame();
    }
    ASSERT_EQ(rgba.size(), 384u * 384u * 4u) << name;
    const std::string file = (std::filesystem::path(out_dir) / (backend_name + "_" + name + ".png")).string();
    stbi_write_png(file.c_str(), 384, 384, 4, rgba.data(), 384 * 4);
    if (name != "none")
      cam->remove_effect(0);
  }
}
