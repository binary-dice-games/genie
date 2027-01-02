// MIT License © 2026 Binary Dice Games
//
// Deferred pipeline tests (spec/07_rendering/DESIGN.md's "Deferred
// pipeline" section): pass shapes, G-buffer inputs, lighting uniforms,
// batching, sprite shaders and debug views. test_genie_ui_renderer.cpp
// covers what the scene draws and the overlays, with the same
// mock_deferred_renderer (mock_deferred_renderer.hpp).
//
// Only built with a GPU backend compiled in (src/imgui/tests/CMakeLists.txt):
// without one, render_viewport_deferred() is a reserve-space no-op.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/config/config.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/imgui/sight_pass.hpp"
#include "src/render/text_layout.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/imgui/pipeline_library.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

using bdg::genie::test::captured_geometry_vertex;
/// One step of the 8-bit colour and emissive of a packed vertex.
constexpr float kPackedStep = 1.0f / 255.0f;
using bdg::genie::test::mock_deferred_renderer;

// Mirrors genie_ui_renderer.cpp's `gpu_light_uniform`/`gpu_lighting_uniforms`
// layout byte-for-byte. Keep in sync if the production layout changes.
struct captured_light {
  float pos_x, pos_y, pos_z, _pad0;
  float dir_x, dir_y, _pad1, _pad2;
  float color_r, color_g, color_b, intensity;
  float range;
  int32_t light_type;
  float cone_outer, cone_inner;
  float occ_row, occ_strength, occ_softness, occ_reach;
  float occ_origin_x, occ_origin_y, occ_travel_x, occ_travel_y;
  float occ_s_min, occ_s_max, _occ_pad0, _occ_pad1;
};
struct captured_lighting_uniforms {
  float camera_x, camera_y, camera_zoom, _pad0;
  float viewport_width, viewport_height, debug_view, occlusion_bias;
  int32_t light_count;
  int32_t occlusion_samples, occlusion_taps, _count_pad;
  float ground_squash, ground_lift, ground_lean, backlight;
  captured_light lights[16];
  genie::gpu_sight_uniforms sight;
};

class RenderViewportDeferredTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    // See test_genie_ui_renderer.cpp's identical comment: explicit, rather
    // than relying on GetTexDataAsRGBA32()/Build() to implicitly add a
    // default font.
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(10.0f, 10.0f);
  }

  void TearDown() override {
    ImGui::DestroyContext(ctx_);
    ctx_ = nullptr;
  }

  static void in_frame(const std::function<void()>& fn) {
    ImGui::NewFrame();
    ImGui::Begin(
        "TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    fn();
    ImGui::End();
    ImGui::EndFrame();
  }

  ImGuiContext* ctx_ = nullptr;
};

// Writes a minimal valid .atlas manifest (one logical image, "chair",
// spanning the whole page) directly under gs.resource_dir -- mock_deferred_renderer
// never touches disk for GPU texture handles, but atlas_asset::load_contents()
// does real file I/O + JSON parsing, so this one file must actually exist.
std::string write_test_atlas(const genie::context& gs, const std::string& rel_path, const std::string& image_name,
    const std::string& filter = "linear") {
  auto full = gs.resource_dir / rel_path;
  std::filesystem::create_directories(full.parent_path());
  std::ofstream out(full, std::ios::binary | std::ios::trunc);
  out << genie::test::baked_atlas(
      "{\"page_size\": 64, \"filter\": \"" + filter + "\", \"channels\": {\"albedo\": 1, \"normal\": 0, \"depth\": 0}, "
      "\"images\": [{\"name\": \"" + image_name + "\", \"page\": 0, \"x\": 0, \"y\": 0, \"w\": 64, \"h\": 64}]}");
  return rel_path;
}

// Polls until asset_manager->find(path, "AtlasAsset"_key) settles out of
// "loading" -- atlas_asset::load_contents() runs for real on the background
// worker (unlike GPU texture resolution, which mock_deferred_renderer
// bypasses entirely), so callers must wait for it before
// sprite_component::resolved_atlas() can find a populated atlas_asset.
void wait_for_atlas_loaded(genie::context& gs, const std::string& path) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    auto found = gs.asset_manager->find(path, "AtlasAsset"_key);
    if (found && found->get_as<bison::key_t>("state"_key, bison::key_t{0U}).id != "loading"_key.id)
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// Builds a scene with one layer: two objects sharing the same XY footprint
// (10x10 mesh at world origin) but distinct pose depths, proving the
// geometry pass draws them in depth order -- plus one light-only
// object (no mesh) at a known position/color/intensity/range.
void build_test_scene(genie::context& gs, const std::string& atlas_filter = "linear") {
  write_test_atlas(gs, "textures/test.atlas", "chair", atlas_filter);

  gs.asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/test.atlas");

  auto make_quad = [](float depth) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    // Larger depth, further back: the sort order (pose depth is gone).
    (*pose)["sort_order"_key] = static_cast<int32_t>(std::lround(-depth * 1000.0f));
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    return obj;
  };

  auto make_light = [](float x, float y) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
    genie::color3_field_view light_color((*light)["color"_key]);
    light_color = genie::color3{0.2f, 0.4f, 0.6f};
    (*light)["intensity"_key] = 2.5f;
    (*light)["range"_key] = 123.0f;
    // Floor point at the object, so position checks are not offset.
    (*light)["floor_pivot"_key] = std::vector<float>{0.0f, 0.0f};
    obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});

    return obj;
  };

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Near"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_quad(1.0f))});
  lyr->add_object("Far"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_quad(5.0f))});
  lyr->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_light(30.0f, 40.0f))});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("deferred_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("deferred_scene.bin", "DeferredTestScene"_key), nullptr);
}

// Builds a scene (spec/42_sprite_surface/DESIGN.md section 3.1)
// with two objects sharing the same mesh/texture: "Plain" has no shader (the
// existing fixed-pipeline path), and "Shaded" references a shader_asset
// declaring one Custom-usage scalar param ("rim", set to a known non-default
// value) and one Custom-usage texture ("mask", pointed at the same texture
// "Plain" uses) -- so a test can assert both objects' geometry-pass draws in
// one render_viewport() call and compare them directly.
void build_shader_test_scene(genie::context& gs) {
  // Still a real texture_asset (not an atlas reference): a shader-declared
  // custom texture slot ("mask" below) holds a plain texture path.
  auto tex = std::dynamic_pointer_cast<genie::texture_asset>(
      gs.asset_manager->load("textures/test.png", "TextureAsset"_key));
  ASSERT_NE(tex, nullptr);

  write_test_atlas(gs, "textures/test.atlas", "chair");

  auto shader_dir = gs.resource_dir / "shaders";
  std::filesystem::create_directories(shader_dir);
  {
    std::ofstream spv(shader_dir / "toon.spv", std::ios::binary);
    spv << "SPVBYTES";
  }
  {
    std::ofstream manifest(shader_dir / "toon.shader", std::ios::binary);
    manifest << genie::test::baked_shader(R"({
      "fragment_spv": "toon.spv",
      "params": [{"name": "rim", "component_count": 1, "default_value": [1], "usage": "Custom"}],
      "textures": [{"name": "mask"}]
    })");
  }
  auto shader = std::dynamic_pointer_cast<genie::shader_asset>(
      gs.asset_manager->load("shaders/toon.shader", "ShaderAsset"_key));
  ASSERT_NE(shader, nullptr);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while ((*shader)["state"_key].as<bison::key_t>().id == "loading"_key.id &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ((*shader)["state"_key].as<bison::key_t>().id, "loaded"_key.id);

  gs.asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/test.atlas");

  // Plain has no shader; Shaded runs "toon" with authored values.
  auto make_object = [](genie::layer& lyr, bison::key_t name) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    mesh->set_image("textures/test.atlas#chair");
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    lyr.add_object(name, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return mesh;
  };
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  make_object(*lyr, "Plain"_key);
  auto shaded = make_object(*lyr, "Shaded"_key);
  shaded->set_shader_name("shaders/toon.shader");
  ASSERT_NE(shaded->resolved_shader(*gs.asset_manager), nullptr);
  (*(*shaded)["shader_params"_key].as<dynamic_ptr>())["rim"_key] = std::vector<float>{7.5f};
  (*(*shaded)["shader_textures"_key].as<dynamic_ptr>())["mask"_key] = std::string{"textures/test.png"};

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("shader_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("shader_scene.bin", "ShaderTestScene"_key), nullptr);
}

// Finds a draw command in the current window's draw list referencing
// @p tex -- more robust than asserting CmdBuffer.back() specifically, since
// ImGui::ImageWithBg() may internally split into more than one ImDrawCmd
// (e.g. a background fill plus the image itself) and the debug-view tests
// below only care that the composite step used @p tex somewhere, not
// exactly which command index it landed at.
bool window_draw_list_references_texture(ImTextureID tex) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  for (int i = 0; i < dl->CmdBuffer.Size; ++i) {
    if (dl->CmdBuffer[i].GetTexID() == tex)
      return true;
  }
  return false;
}

std::shared_ptr<wish::ui_element> make_deferred_viewport(
    int32_t width = 200, int32_t height = 200, const std::string& scene = "DeferredTestScene") {
  auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  (*vp)["width"_key] = width;
  (*vp)["height"_key] = height;
  (*vp)["scene"_key] = scene;
  return vp;
}

// Mirrors test_genie_ui_renderer.cpp's build_text_test_scene() -- a single
// TextComponent object referencing a FontAsset, saved/reloaded as
// "TextScene". Used by the text overlay test below.
/// @brief Adds a camera 150 units above the origin to @p lyr that tilts the
///        ground by @p perspective (spec/49_fake_perspective), so objects at
///        the origin sit at depth factor 1 - perspective * 150 / 360.
void add_perspective_camera(genie::layer& lyr, float perspective) {
  auto obj = genie::object::create("Camera");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(0.0f, -150.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  (*cam)["perspective"_key] = perspective;
  (*cam)["perspective_lean"_key] = 0.5f;
  obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
  lyr.add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
}

/// @brief Width over height of a captured quad.
float quad_aspect(const genie::test::captured_quad& q) {
  return (q.p2.x - q.p1.x) / (q.p4.y - q.p1.y);
}

void build_text_test_scene(genie::context& gs, float perspective = 0.0f, bool flat = false) {
  // A real TTF: text is rasterized by genie's own glyph atlas
  // (spec/34_post_processing section 3.8).
  std::filesystem::create_directories(gs.resource_dir / "fonts");
  std::filesystem::copy_file(GENIE_TEST_FONT, gs.resource_dir / "fonts" / "test.ttf",
      std::filesystem::copy_options::overwrite_existing);
  auto font = gs.asset_manager->load("fonts/test.ttf", "FontAsset"_key);
  for (int i = 0; i < 400 && font->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 40.0f;
  (*text)["height"_key] = 20.0f;
  (*text)["text"_key] = std::string{"Hello"};
  text->set_font_name("fonts/test.ttf");
  if (flat)
    (*text)["ground_orientation"_key] = "Flat"_key;
  obj->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Label"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  if (perspective > 0.0f)
    add_perspective_camera(*lyr, perspective);

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("text_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("text_scene.bin", "TextScene"_key), nullptr);
}

std::shared_ptr<wish::ui_element> make_text_viewport() {
  auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  (*vp)["width"_key] = int32_t{200};
  (*vp)["height"_key] = int32_t{200};
  (*vp)["scene"_key] = std::string{"TextScene"};
  return vp;
}

} // namespace

// ── Pass sequencing ───────────────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, GeometryPassUsesTwoColorTargetsWithoutDepthThenLightingUsesOne) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  // spec/28_unified_deferred_rendering section 3.2: albedo + normal, no
  // depth attachment exists in gpu_pass_desc at all.
  ASSERT_EQ(renderer.pass_descs.size(), 2u);
  EXPECT_EQ(renderer.pass_descs[0].color_count, 3);
  EXPECT_EQ(renderer.pass_descs[1].color_count, 1);
  for (const auto& draw : renderer.draws) {
    const genie::gpu_pipeline_desc* desc = renderer.pipeline_desc(draw.pipeline);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->color_target_count, draw.pass_index == 0 ? 3 : 1);
    EXPECT_EQ(
        desc->fragment_shader.sampler_count,
        draw.pass_index == 0 ? 16u : 6u); // the texture table; albedo, normal, mask, facing, occlusion, sight
  }

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, GeometryPipelineUsesCoverageBlend) {
  // spec/28_unified_deferred_rendering section 3.3: with no depth test,
  // translucent texels must blend into both G-buffer targets; the lighting
  // pass does not blend.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  bool saw_geometry = false;
  for (const auto& draw : renderer.draws) {
    const genie::gpu_pipeline_desc* desc = renderer.pipeline_desc(draw.pipeline);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->blend_mode == genie::gpu_blend_mode::Over, draw.pass_index == 0);
    saw_geometry = saw_geometry || draw.pass_index == 0;
  }
  EXPECT_TRUE(saw_geometry);

  sa.stop();
}

// ── Camera background ────────────────────────────────────────────────────────

/// @brief Whether the window's draw list has a vertex of colour @p col.
bool window_draws_color(ImU32 col) {
  const ImDrawList* dl = ImGui::GetWindowDrawList();
  return std::any_of(dl->VtxBuffer.begin(), dl->VtxBuffer.end(), [&](const ImDrawVert& v) { return v.col == col; });
}

TEST_F(RenderViewportDeferredTest, TheGameViewPaintsTheCameraBackgroundWithoutPostEffects) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  add_perspective_camera(*lyr, 0.0f);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("background.bin", gs->resource_dir);
  auto loaded = gs->scene_manager->load("background.bin", "BackgroundScene"_key);
  ASSERT_NE(loaded, nullptr);
  genie::camera_component* cam = nullptr;
  loaded->for_each_component<genie::camera_component>("CameraComponent"_key,
      [&](genie::layer&, genie::object&, genie::camera_component& c) { cam = &c; });
  ASSERT_NE(cam, nullptr);
  (*cam)["background_color"_key] = std::vector<float>{0.2f, 0.4f, 0.6f, 1.0f};

  auto draws_background = [&](bool game_view, float exposure) {
    (*cam)["exposure"_key] = exposure;
    auto vp = make_deferred_viewport(200, 200, "BackgroundScene");
    (*vp)["game_view"_key] = game_view;
    mock_deferred_renderer renderer;
    bool drawn = false;
    in_frame([&] {
      genie::render_viewport(renderer, *vp, *gs);
      drawn = window_draws_color(ImGui::GetColorU32(ImVec4(0.2f * exposure, 0.4f * exposure, 0.6f * exposure, 1.0f)));
    });
    return drawn;
  };
  EXPECT_TRUE(draws_background(true, 1.0f));
  EXPECT_TRUE(draws_background(true, 0.5f)) << "tinted like the scene over it";
  EXPECT_FALSE(draws_background(false, 1.0f)) << "the Scene view keeps the editor's own background";
  (*cam)["clear_flags"_key] = "DontClear"_key;
  EXPECT_FALSE(draws_background(true, 1.0f));
  sa.stop();
}

// ── Debug view (editor_manager::viewport_debug_view) ─────────────────────────
//
// Relies on the pass ordering the test above just proved: group 1 (the
// first begin_gpu_pass() call) is the geometry pass's gbuffer, group 2 (the
// second call) is the lighting pass's lit_targets -- mock_deferred_renderer::
// gpu_target_texture() packs (group_id << 8) | color_index, so these two
// group ids let a test compute the exact ImTextureID render_viewport_deferred()
// should have handed to the final ImGui::ImageWithBg() composite without
// needing to inspect any private state.

TEST_F(RenderViewportDeferredTest, DebugViewNormalCompositesTheLightingPassResult) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  ImTextureID expected_lit = renderer.gpu_target_texture(reinterpret_cast<genie::gpu_target_group>(uintptr_t{2}), 0);
  // window_draw_list_references_texture() calls ImGui::GetWindowDrawList(),
  // which requires an active window scope -- checked from inside in_frame()
  // rather than after it closes "TestWindow"/ends the frame.
  bool composited_lit = false;
  // Default debug view -- editor_manager::viewport_debug_view::normal.
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    composited_lit = window_draw_list_references_texture(expected_lit);
  });

  EXPECT_TRUE(composited_lit);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DebugViewColorBufferCompositesGeometryPassAlbedoInsteadOfTheLitResult) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::color_buffer);
  ImTextureID expected_albedo =
      renderer.gpu_target_texture(reinterpret_cast<genie::gpu_target_group>(uintptr_t{1}), 0);
  // See DebugViewNormalCompositesTheLightingPassResult above for why this
  // check runs inside in_frame() rather than after it.
  bool composited_albedo = false;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    composited_albedo = window_draw_list_references_texture(expected_albedo);
  });

  EXPECT_TRUE(composited_albedo);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DebugViewNormalBufferDecodesNormalsInTheLightingPass) {
  // The normal target is packed (spec/28_unified_deferred_rendering section
  // 3.2), so the "Normal Buffer" view is the lighting pass in its
  // normal-decoding mode, composited like the lit result.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::normal_buffer);
  ImTextureID expected_lit = renderer.gpu_target_texture(reinterpret_cast<genie::gpu_target_group>(uintptr_t{2}), 0);
  bool composited_lit = false;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    composited_lit = window_draw_list_references_texture(expected_lit);
  });
  EXPECT_TRUE(composited_lit);

  const mock_deferred_renderer::draw_record* lighting = nullptr;
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 1)
      lighting = &draw;
  ASSERT_NE(lighting, nullptr);
  ASSERT_GE(lighting->uniform_bytes.size(), sizeof(captured_lighting_uniforms));
  captured_lighting_uniforms u{};
  std::memcpy(&u, lighting->uniform_bytes.data(), sizeof(u));
  EXPECT_FLOAT_EQ(u.debug_view, 1.0f);

  sa.stop();
}

// ── Geometry vertex contents ──────────────────────────────────────────────────

namespace {

/// @brief Sets every mesh of the "DeferredTestScene" through @p edit.
void edit_meshes(genie::context& gs, const std::function<void(genie::sprite_component&)>& edit) {
  genie::scene_ptr sc = gs.scene_manager->find("DeferredTestScene"_key);
  ASSERT_NE(sc, nullptr);
  sc->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::layer&, genie::object&, genie::sprite_component& mesh) { edit(mesh); });
}

} // namespace

TEST_F(RenderViewportDeferredTest, GeometryVertexCarriesMeshColorAndEmissive) {
  // spec/28_unified_deferred_rendering section 3.2: the vertex carries the
  // mesh colour as its tint and the mesh's emissive; overlap comes from
  // draw order, so "Far" (pose depth 5) is drawn before "Near" (1).
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  edit_meshes(*gs, [](genie::sprite_component& mesh) {
    mesh["color"_key] = std::vector<float>{0.5f, 0.25f, 0.75f, 1.0f};
    mesh["emissive"_key] = 0.4f;
  });

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
  ASSERT_EQ(quads.size(), 2u);
  for (const auto& q : quads) {
    const auto& v = q.v0;
    EXPECT_NEAR(v.r, 0.5f, kPackedStep);
    EXPECT_NEAR(v.g, 0.25f, kPackedStep);
    EXPECT_NEAR(v.b, 0.75f, kPackedStep);
    EXPECT_FLOAT_EQ(v.a, 1.0f);
    EXPECT_FLOAT_EQ(v.emissive, 0.4f);
  }

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, MeshColorMultipliesTintAndHiddenObjectsAreNotDrawn) {
  // spec/37_animation_system step 1.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  std::vector<genie::object*> meshes;
  auto vp = make_deferred_viewport();
  genie::scene_ptr sc = gs->scene_manager->find("DeferredTestScene"_key);
  ASSERT_NE(sc, nullptr);
  sc->for_each_component<genie::sprite_component>("SpriteComponent"_key,
      [&](genie::layer&, genie::object& obj, genie::sprite_component& mesh) {
        mesh["color"_key] = std::vector<float>{0.5f, 1.0f, 1.0f, 0.25f};
        meshes.push_back(&obj);
      });
  ASSERT_EQ(meshes.size(), 2u);
  (*meshes[1])["visible"_key] = false;

  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
  ASSERT_EQ(quads.size(), 1u);
  EXPECT_NEAR(quads[0].v0.r, 0.5f, kPackedStep);
  EXPECT_NEAR(quads[0].v0.a, 0.25f, kPackedStep);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ConsecutiveSameStateQuadsShareOneRun) {
  // build_test_scene()'s "Near" and "Far" quads share the fixed pipeline and
  // the same atlas page ("textures/test.atlas#chair") and are consecutive in
  // draw order, so they collapse into a single draw_gpu() call.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  int geometry_draw_count = 0;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index == 0)
      ++geometry_draw_count;
  }
  EXPECT_EQ(geometry_draw_count, 1);
  EXPECT_EQ(renderer.scissor_calls, 0) << "no masks, no scissor";

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, UiMaskScissorsAndCullsItsChildren) {
  // spec/44_game_ui section 9.3: a World canvas (40 x 40 at the origin)
  // whose "Window" masks its children: "Inside" and "Straddle" draw in one
  // scissored run, "Outside" is culled, and the unmasked "Free" sprite
  // (further back) draws without a scissor.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  write_test_atlas(*gs, "textures/test.atlas", "chair");
  gs->asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(*gs, "textures/test.atlas");

  auto as_ptr = [](const auto& p) { return dynamic_ptr{std::static_pointer_cast<dynamic>(p)}; };
  auto node = [&](const char* name, float depth) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    // Larger depth, further back: the sort order (pose depth is gone).
    (*pose)["sort_order"_key] = static_cast<int32_t>(std::lround(-depth * 1000.0f));
    obj->set_component("PoseComponent"_key, as_ptr(pose));
    return obj;
  };
  auto add_mesh = [&](genie::object& obj) {
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
    obj.set_component("SpriteComponent"_key, as_ptr(mesh));
  };
  auto add_rect = [&](genie::object& obj, genie::vec2 anchor, genie::vec2 lo, genie::vec2 hi, bool stretch) {
    auto rc = dynamic::instantiate<genie::ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_anchors(stretch ? genie::vec2{0.0f, 0.0f} : anchor, stretch ? genie::vec2{1.0f, 1.0f} : anchor);
    rc->set_offsets(lo, hi);
    obj.set_component("UiRectComponent"_key, as_ptr(rc));
  };

  auto canvas = node("Canvas", 0.0f);
  auto cc = dynamic::instantiate<genie::ui_canvas_component>("genie"_key, "UiCanvasComponent"_key);
  (*cc)["render_mode"_key] = "World"_key;
  (*cc)["size"_key] = std::vector<float>{40.0f, 40.0f};
  canvas->set_component("UiCanvasComponent"_key, as_ptr(cc));
  auto window = node("Window", 0.0f);
  add_rect(*window, {}, {0.0f, 0.0f}, {0.0f, 0.0f}, true);
  window->set_component("UiMaskComponent"_key,
      as_ptr(dynamic::instantiate<genie::ui_mask_component>("genie"_key, "UiMaskComponent"_key)));
  canvas->add_child("Window"_key, as_ptr(window));
  auto inside = node("Inside", 0.0f);
  add_rect(*inside, {0.5f, 0.5f}, {-5.0f, -5.0f}, {5.0f, 5.0f}, false);
  add_mesh(*inside);
  window->add_child("Inside"_key, as_ptr(inside));
  auto straddle = node("Straddle", 0.0f);
  add_rect(*straddle, {1.0f, 0.5f}, {-5.0f, -5.0f}, {5.0f, 5.0f}, false);
  add_mesh(*straddle);
  window->add_child("Straddle"_key, as_ptr(straddle));
  auto outside = node("Outside", 0.0f);
  add_rect(*outside, {1.0f, 0.5f}, {30.0f, -5.0f}, {40.0f, 5.0f}, false);
  add_mesh(*outside);
  window->add_child("Outside"_key, as_ptr(outside));
  auto free_sprite = node("Free", 10.0f);
  add_mesh(*free_sprite);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Canvas"_key, as_ptr(canvas));
  lyr->add_object("Free"_key, as_ptr(free_sprite));
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, as_ptr(lyr));
  sc->save("mask_scene.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("mask_scene.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  // The first frame lays the UI out (the quad tree indexes the new sizes).
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  renderer.draws.clear();
  renderer.pass_descs.clear();
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  std::vector<const mock_deferred_renderer::draw_record*> geometry;
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 0)
      geometry.push_back(&draw);
  ASSERT_EQ(geometry.size(), 2u);
  EXPECT_FALSE(geometry[0]->scissor) << "Free";
  ASSERT_TRUE(geometry[1]->scissor);
  EXPECT_EQ(geometry[1]->indices.size(), 12u) << "Inside and Straddle share one run; Outside is culled";
  // The window's 40 x 40 box in clip space: the same size on both axes,
  // centred like the canvas.
  const genie::rect clip = *geometry[1]->scissor;
  EXPECT_NEAR(clip.max.x - clip.min.x, clip.max.y - clip.min.y, 1e-4f);
  EXPECT_NEAR(clip.min.x + clip.max.x, 0.0f, 1e-4f);
  EXPECT_GT(clip.max.x - clip.min.x, 0.0f);

  sa.stop();
}

namespace {

/// @brief A YSort layer of three 10x10 sprites, back to front: "A" (atlas
///        one) at y = 0, "B" (atlas two) at y = 10, "C" (atlas one) at y = 20.
void build_interleaved_scene(genie::context& gs) {
  write_test_atlas(gs, "textures/one.atlas", "chair");
  write_test_atlas(gs, "textures/two.atlas", "chair");
  for (const char* name : {"one", "two"}) {
    gs.asset_manager->load(std::string("textures/") + name + ".atlas", "AtlasAsset"_key);
    wait_for_atlas_loaded(gs, std::string("textures/") + name + ".atlas");
  }
  auto make = [](const std::string& name, float y, const std::string& image) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = image;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    return obj;
  };
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make("A", 0.0f, "textures/one.atlas#chair"))});
  lyr->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make("B", 10.0f, "textures/two.atlas#chair"))});
  lyr->add_object("C"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make("C", 20.0f, "textures/one.atlas#chair"))});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("interleaved.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("interleaved.bin", "DeferredTestScene"_key), nullptr);
}

} // namespace

TEST_F(RenderViewportDeferredTest, GeometryRunsFollowSortOrder) {
  // spec/28_unified_deferred_rendering section 3.1: A and C share a texture
  // but B sits between them in draw order, so batching must not merge A and
  // C -- three runs, submitted back to front.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_interleaved_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  std::vector<const mock_deferred_renderer::draw_record*> geometry;
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 0)
      geometry.push_back(&draw);
  ASSERT_EQ(geometry.size(), 3u);
  ASSERT_FALSE(geometry[0]->textures.empty());
  EXPECT_EQ(geometry[0]->textures[0], geometry[2]->textures[0]);
  EXPECT_NE(geometry[0]->textures[0], geometry[1]->textures[0]);
  auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
  ASSERT_EQ(quads.size(), 3u);
  EXPECT_LT(quads[0].center.y, quads[1].center.y);
  EXPECT_LT(quads[1].center.y, quads[2].center.y);

  sa.stop();
}

// ── Particles as geometry (spec/28_unified_deferred_rendering step 6) ───────

namespace {

/// @brief A YSort layer, back to front: sprite "Back" (atlas one) at y = -20,
///        a particle emitter (atlas two, no mesh) at y = 0 whose particles
///        fly along +X, and sprite "Front" (atlas one) at y = 20. Two
///        debug_step()s spawn two particles of different ages.
genie::scene_ptr build_particle_scene(
    genie::context& gs, float emissive = 0.0f, float perspective = 0.0f, bool flat = false, bool flat_sprites = false) {
  write_test_atlas(gs, "textures/one.atlas", "chair");
  write_test_atlas(gs, "textures/two.atlas", "chair");
  gs.asset_manager->load("textures/one.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/one.atlas");
  auto sprite = [flat_sprites](const std::string& name, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = std::string{"textures/one.atlas#chair"};
    if (flat_sprites)
      (*mesh)["ground_orientation"_key] = "Flat"_key;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    return obj;
  };
  auto emitter_obj = genie::object::create("Emitter");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  emitter_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto emitter = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
  (*emitter)["spawn_rate"_key] = 10.0f;
  (*emitter)["emissive"_key] = emissive;
  if (flat)
    (*emitter)["ground_orientation"_key] = "Flat"_key;
  genie::vec2_field_view life((*emitter)["life"_key]);
  life = genie::vec2{10.0f, 10.0f};
  genie::vec2_field_view speed((*emitter)["initial_speed"_key]);
  speed = genie::vec2{100.0f, 100.0f};
  genie::vec2_field_view size((*emitter)["size"_key]);
  size = genie::vec2{4.0f, 4.0f};
  emitter->set_image("textures/two.atlas#chair", *gs.asset_manager);
  wait_for_atlas_loaded(gs, "textures/two.atlas");
  emitter_obj->set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter)});

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  lyr->add_object("Back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite("Back", -20.0f))});
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});
  lyr->add_object("Front"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite("Front", 20.0f))});
  if (perspective > 0.0f)
    add_perspective_camera(*lyr, perspective);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("particles.bin", gs.resource_dir);
  auto loaded = gs.scene_manager->load("particles.bin", "DeferredTestScene"_key);
  if (loaded) {
    gs.particle_manager->debug_step(*loaded, 0.1f);
    gs.particle_manager->debug_step(*loaded, 0.1f);
  }
  return loaded;
}

/// @brief The atlas-two (particle) quads among @p quads, with their
///        positions in submission order.
std::vector<size_t> particle_quad_positions(
    const std::vector<genie::test::captured_quad>& quads, ImTextureID particle_tex) {
  std::vector<size_t> out;
  for (size_t i = 0; i < quads.size(); ++i)
    if (quads[i].albedo == particle_tex)
      out.push_back(i);
  return out;
}

} // namespace

TEST_F(RenderViewportDeferredTest, ParticlesDrawRightAfterTheirEmitter) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
  ASSERT_GE(quads.size(), 4u);
  const ImTextureID sprite_tex = quads.front().albedo;
  const ImTextureID particle_tex = quads[1].albedo;
  ASSERT_NE(sprite_tex, particle_tex);
  // Back, then every particle, then Front.
  EXPECT_NEAR(quads.front().center.y, 180.0f, 0.01f);
  EXPECT_NEAR(quads.back().center.y, 220.0f, 0.01f);
  EXPECT_EQ(quads.back().albedo, sprite_tex);
  auto positions = particle_quad_positions(quads, particle_tex);
  EXPECT_EQ(positions.size(), quads.size() - 2);
  EXPECT_EQ(positions.front(), 1u);
  EXPECT_EQ(positions.back(), quads.size() - 2);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ParticlesDrawOldestFirst) {
  // Particles fly along +X, so an older one is further right; oldest first
  // means x decreases in submission order (newer particles cover older).
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
  ASSERT_GE(quads.size(), 4u);
  auto positions = particle_quad_positions(quads, quads[1].albedo);
  ASSERT_GE(positions.size(), 2u);
  for (size_t i = 1; i < positions.size(); ++i)
    EXPECT_GE(quads[positions[i - 1]].center.x, quads[positions[i]].center.x);
  EXPECT_GT(quads[positions.front()].center.x, quads[positions.back()].center.x);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ParticlesShareOneRunPerEmitter) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  std::vector<const mock_deferred_renderer::draw_record*> geometry;
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 0)
      geometry.push_back(&draw);
  // Back | all particles | Front.
  ASSERT_EQ(geometry.size(), 3u);
  EXPECT_GE(geometry[1]->vertex_count, 8);
  EXPECT_EQ(geometry[0]->pipeline, geometry[1]->pipeline); // particles use the geometry pipeline
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, NoParticlePassIsOpened) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(renderer.pass_descs.size(), 2u); // geometry + lighting only
  for (const auto& draw : renderer.draws)
    EXPECT_LE(draw.pass_index, 1);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ParticleEmissiveReachesVertex) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs, /*emissive=*/0.7f), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
  ASSERT_GE(quads.size(), 4u);
  auto positions = particle_quad_positions(quads, quads[1].albedo);
  ASSERT_FALSE(positions.empty());
  for (size_t i : positions)
    EXPECT_NEAR(quads[i].v0.emissive, 0.7f, kPackedStep);
  EXPECT_FLOAT_EQ(quads.front().v0.emissive, 0.0f); // the sprites stay lit
  sa.stop();
}

// ── Ground perspective for particles and text (spec/49_fake_perspective 3.3) ──

TEST_F(RenderViewportDeferredTest, PerspectiveParticlesStandUpOrLieInTheGround) {
  // Particles sit at depth factor w = 1 - 0.4 * 150 / 360 ~ 0.83. A standing
  // particle is scaled uniformly (aspect unchanged); a flat one is
  // foreshortened, so its aspect shrinks by w.
  float aspect[2] = {0, 0};
  for (int flat = 0; flat < 2; ++flat) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    ASSERT_NE(build_particle_scene(*gs, 0.0f, 0.4f, flat != 0), nullptr);
    auto vp = make_deferred_viewport(400, 400);
    (*vp)["game_view"_key] = true;
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
    ASSERT_GE(quads.size(), 4u);
    auto positions = particle_quad_positions(quads, quads[1].albedo);
    ASSERT_FALSE(positions.empty());
    aspect[flat] = quad_aspect(quads[positions.front()]);
    sa.stop();
  }
  EXPECT_NEAR(aspect[0], 1.0f, 0.01f); // 4 x 4 units stay square
  EXPECT_NEAR(aspect[1] / aspect[0], 0.83f, 0.03f);
}

class ParticleQuadTest : public RenderViewportDeferredTest {
 protected:
  /// @brief The quads of the emitter of `build_particle_scene()` after one step
  ///        with the fields @p set gives it, seen by a game camera at the
  ///        origin. @p then may change the scene before it is drawn.
  std::vector<genie::test::captured_quad> draw_particles(const char* pitch, bool vertical,
      const std::function<void(genie::particle_emitter_component&, genie::pose_component&)>& set,
      const std::function<void(genie::pose_component&)>& then = {}) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    auto sc = build_particle_scene(*gs);
    if (!sc)
      return {};
    if (vertical)
      (*sc)["physics_plane"_key] = "Vertical"_key;
    genie::object* owner = nullptr;
    genie::particle_emitter_component* emitter = nullptr;
    genie::layer* lyr = nullptr;
    sc->for_each_component<genie::particle_emitter_component>("ParticleEmitterComponent"_key,
        [&](genie::layer& l, genie::object& o, genie::particle_emitter_component& e) { lyr = &l, owner = &o, emitter = &e; });
    auto cam_obj = genie::object::create("Cam");
    auto cam_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    cam_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam_pose)});
    auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
    (*cam)["view_pitch"_key] = bison::key_t{pitch};
    (*cam)["orthographic_size"_key] = 200.0f; // one pixel a unit
    cam_obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
    lyr->add_object("Cam"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam_obj)});

    const auto set_field = [&](const char* name, std::vector<float> v) { (*emitter)[bison::key_t{name}] = std::move(v); };
    (*emitter)["spawn_rate"_key] = 0.0f;
    set_field("burst_count", {1.0f, 1.0f});
    set_field("initial_speed", {0.0f, 0.0f});
    set_field("size", {40.0f, 40.0f});
    set(*emitter, *owner->pose());
    emitter->stop(true);
    emitter->play();
    gs->particle_manager->debug_step(*sc, 0.1f);
    if (then)
      then(*owner->pose());
    auto vp = make_deferred_viewport(400, 400);
    (*vp)["game_view"_key] = true;
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    std::vector<genie::test::captured_quad> out;
    for (const auto& q : genie::test::geometry_quads(renderer, 400.0f, 400.0f))
      if (std::hypot(q.p3.x - q.p1.x, q.p3.y - q.p1.y) > 25.0f) // not a sprite of 10 units
        out.push_back(q);
    sa.stop();
    return out;
  }
};

/// @brief The direction of the image's +X on screen, in degrees.
float angle_of(const genie::test::captured_quad& q) {
  return std::atan2(q.p2.y - q.p1.y, q.p2.x - q.p1.x) * 180.0f / 3.14159265f;
}

TEST_F(ParticleQuadTest, TurnedParticlesTurnAboutTheirCentre) {
  const auto turn = [](genie::particle_emitter_component& e, genie::pose_component&) {
    e["rotation_degrees"_key] = std::vector<float>{30.0f, 30.0f};
  };
  const auto top = draw_particles("Top", false, turn);
  ASSERT_EQ(top.size(), 1u);
  EXPECT_NEAR(angle_of(top[0]), 30.0f, 0.1f);
  EXPECT_NEAR(top[0].center.x, 200.0f, 0.1f);
  EXPECT_NEAR(top[0].center.y, 200.0f, 0.1f);
  EXPECT_NEAR(std::hypot(top[0].p2.x - top[0].p1.x, top[0].p2.y - top[0].p1.y), 40.0f, 0.1f);
  // Upright, the image turns, whatever the view; so it does in a side view.
  const auto isometric = draw_particles("Isometric", false, turn);
  ASSERT_EQ(isometric.size(), 1u);
  EXPECT_NEAR(angle_of(isometric[0]), 30.0f, 0.1f);
  const auto side = draw_particles("Side", true, turn);
  ASSERT_EQ(side.size(), 1u);
  EXPECT_NEAR(angle_of(side[0]), 30.0f, 0.1f);
}

TEST_F(ParticleQuadTest, AlignedParticlesPointAlongTheirMotionAsSeen) {
  const auto fly = [](genie::particle_emitter_component& e, genie::pose_component&) {
    e["align_to_velocity"_key] = true;
    e["initial_speed"_key] = std::vector<float>{10.0f, 10.0f};
  };
  const auto flat = [&](genie::particle_emitter_component& e, genie::pose_component& p) {
    fly(e, p);
    e["ground_orientation"_key] = "Flat"_key;
  };
  const auto falling = [&](genie::particle_emitter_component& e, genie::pose_component& p) {
    fly(e, p);
    p.set_rotation(3.14159265f / 3.0f); // 60 degrees down
  };
  // East runs down to the right in an isometric view, at half the height.
  const float east = std::atan2(0.5f, 1.0f) * 180.0f / 3.14159265f;
  struct test_case {
    const char* pitch;
    bool vertical;
    std::function<void(genie::particle_emitter_component&, genie::pose_component&)> set;
    float angle;
  };
  for (const test_case& c : {test_case{"Top", false, falling, 60.0f}, test_case{"Top", false, fly, 0.0f},
           test_case{"Isometric", false, fly, east}, test_case{"Isometric", false, flat, east},
           test_case{"Side", true, falling, 60.0f}}) {
    SCOPED_TRACE(std::string{c.pitch} + " " + std::to_string(c.angle));
    const auto quads = draw_particles(c.pitch, c.vertical, c.set);
    ASSERT_EQ(quads.size(), 1u);
    EXPECT_NEAR(angle_of(quads[0]), c.angle, 0.5f);
  }
}

TEST_F(ParticleQuadTest, ParticlesOfAVerticalSceneStayWhereTheyWereBorn) {
  const auto still = [](genie::particle_emitter_component&, genie::pose_component& p) {
    p.set_position(20.0f, 0.0f, 30.0f);
  };
  for (const char* pitch : {"Side", "Top"}) {
    SCOPED_TRACE(pitch);
    const auto before = draw_particles(pitch, true, still);
    ASSERT_EQ(before.size(), 1u);
    EXPECT_NEAR(before[0].center.x, 220.0f, 0.1f);
    EXPECT_NEAR(before[0].center.y, 170.0f, 0.1f);
    const auto after = draw_particles(
        pitch, true, still, [](genie::pose_component& p) { p.set_position(60.0f, 0.0f, 90.0f); });
    ASSERT_EQ(after.size(), 1u);
    EXPECT_NEAR(after[0].center.x, before[0].center.x, 0.1f);
    EXPECT_NEAR(after[0].center.y, before[0].center.y, 0.1f);
  }
}

TEST_F(RenderViewportDeferredTest, PerspectiveSpritesStandUpOrLieInTheGround) {
  float aspect[2] = {0, 0};
  float clip_w[2] = {0, 0};
  size_t quad_count[2] = {0, 0};
  for (int flat = 0; flat < 2; ++flat) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    ASSERT_NE(build_particle_scene(*gs, 0.0f, 0.4f, false, flat != 0), nullptr);
    auto vp = make_deferred_viewport(400, 400);
    (*vp)["game_view"_key] = true;
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
    ASSERT_GE(quads.size(), 4u);
    aspect[flat] = quad_aspect(quads.front()); // "Back", the first sprite in YSort order
    clip_w[flat] = quads.front().v0.w;
    quad_count[flat] = quads.size();
    sa.stop();
  }
  EXPECT_NEAR(aspect[0], 1.0f, 0.01f);
  EXPECT_LT(aspect[1], 0.95f) << "a flat sprite is foreshortened";
  // A flat sprite stays one quad: the GPU interpolates uv perspective-
  // correctly from the vertices' clip w (the depth factor); upright has w = 1.
  EXPECT_EQ(quad_count[0], quad_count[1]);
  EXPECT_FLOAT_EQ(clip_w[0], 1.0f);
  EXPECT_NEAR(clip_w[1], 1.0f - 0.4f * 125.0f / 360.0f, 0.01f); // top-left of "Back" at y = -25
}

TEST_F(RenderViewportDeferredTest, PerspectiveSlantsASpriteWithAGroundDepth) {
  // A door 16 long and 16 high right of the camera: its near end, then its
  // top, which runs toward the middle of the view (spec/49 DESIGN 3.10).
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  write_test_atlas(*gs, "textures/one.atlas", "chair");
  gs->asset_manager->load("textures/one.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(*gs, "textures/one.atlas");
  auto obj = genie::object::create("Door");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(100.0f, 0.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 48.0f;
  (*mesh)["ground_depth"_key] = 16.0f;
  (*mesh)["image"_key] = std::string{"textures/one.atlas#chair"};
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  add_perspective_camera(*lyr, 0.4f);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("door.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("door.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  (*vp)["game_view"_key] = true;
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  const auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
  ASSERT_EQ(quads.size(), 2u);
  const auto &top = quads[0], &face = quads[1];
  EXPECT_LT(top.p2.x - top.p1.x, top.p3.x - top.p4.x) << "a trapezoid";
  EXPECT_LT(top.p1.x, top.p4.x - 0.5f) << "its left side leans toward the middle";
  EXPECT_NEAR(top.p4.x, face.p1.x, 0.01f) << "the two meet";
  EXPECT_NEAR(top.p3.y, face.p2.y, 0.01f);
  EXPECT_NEAR(top.v0.w, 1.0f - 0.4f * 142.0f / 360.0f, 0.01f) << "its far end stands at y = -8";
}

TEST_F(RenderViewportDeferredTest, PerspectiveScalesASpriteAboutItsFloorPivot) {
  // A "stick" stands at y = 20; a "flame" 50 units higher has a floor pivot
  // down to the same point, so it shares the stick's ground scale and keeps
  // its place above it under perspective (spec/49 DESIGN 3.9).
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  write_test_atlas(*gs, "textures/one.atlas", "chair");
  gs->asset_manager->load("textures/one.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(*gs, "textures/one.atlas");
  auto sprite = [](const std::string& name, float y, float floor_offset_y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, y);
    genie::vec2_field_view floor_offset((*pose)["sort_offset"_key]);
    floor_offset = genie::vec2{0.0f, floor_offset_y};
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = std::string{"textures/one.atlas#chair"};
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    return obj;
  };
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  lyr->add_object("Stick"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite("Stick", 20.0f, 0.0f))});
  lyr->add_object("Flame"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite("Flame", -30.0f, 50.0f))});
  add_perspective_camera(*lyr, 0.4f);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("floor_pivot.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("floor_pivot.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport(400, 400);
  (*vp)["game_view"_key] = true;
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto quads = genie::test::geometry_quads(renderer, 400.0f, 400.0f);
  ASSERT_EQ(quads.size(), 2u);
  const genie::test::captured_quad& stick = quads[0].center.y > quads[1].center.y ? quads[0] : quads[1];
  const genie::test::captured_quad& flame = quads[0].center.y > quads[1].center.y ? quads[1] : quads[0];

  const genie::view_2d view{{0.0f, -150.0f}, 400.0f / 720.0f, {400.0f, 400.0f}, {}, 0.4f, 0.5f};
  const float scale = view.scale_at(20.0f); // the floor point's ground scale
  // The same size, but the flame is higher, so nearer the camera: a little wider.
  EXPECT_GE(flame.p2.x - flame.p1.x, stick.p2.x - stick.p1.x);
  EXPECT_NEAR(flame.p2.x - flame.p1.x, stick.p2.x - stick.p1.x, 1.0f);
  EXPECT_NEAR(stick.center.y - flame.center.y, 50.0f * view.zoom * scale, 0.05f); // 50 units above
  EXPECT_NEAR(flame.center.x, stick.center.x, 0.01f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, PerspectiveTextStandsUpOrLiesInTheGround) {
  float aspect[2] = {0, 0};
  for (int flat = 0; flat < 2; ++flat) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    build_text_test_scene(*gs, 0.4f, flat != 0);
    auto vp = make_text_viewport();
    (*vp)["game_view"_key] = true;
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
    ASSERT_FALSE(quads.empty());
    aspect[flat] = quad_aspect(quads.front());
    sa.stop();
  }
  EXPECT_NEAR(aspect[1] / aspect[0], 0.83f, 0.04f);
}

TEST_F(RenderViewportDeferredTest, TextIsDrawnWhereItsPivotPutsTheBox) {
  for (const float perspective : {0.0f, 0.4f}) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    build_text_test_scene(*gs, perspective, false);
    genie::text_component* text = nullptr;
    gs->scene_manager->find("TextScene"_key)->for_each_component<genie::text_component>(
        "TextComponent"_key, [&](genie::layer&, genie::object&, genie::text_component& t) { text = &t; });
    ASSERT_NE(text, nullptr);
    auto vp = make_text_viewport();
    (*vp)["game_view"_key] = true;
    auto first_glyph = [&](genie::vec2 pivot) -> genie::vec2 {
      text->set_pivot(pivot);
      mock_deferred_renderer renderer;
      in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
      const auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
      return quads.empty() ? genie::vec2{} : genie::vec2{quads.front().center.x, quads.front().center.y};
    };
    const genie::vec2 middle = first_glyph({0.5f, 0.5f});
    const genie::vec2 left = first_glyph({0.0f, 0.5f});
    const genie::vec2 right = first_glyph({1.0f, 0.5f});
    const genie::vec2 top = first_glyph({0.5f, 0.0f});
    EXPECT_GT(left.x, middle.x + 1.0f); // the box starts at the object
    EXPECT_NEAR(left.x - middle.x, middle.x - right.x, 0.05f);
    EXPECT_NEAR(left.y, middle.y, 0.05f);
    // The box is 40 x 20: half its height is half of half its width.
    EXPECT_NEAR((top.y - middle.y) / (left.x - middle.x), 0.5f, 0.02f);
    sa.stop();
  }
}

// ── Texture filtering (spec/26_genie_app_and_demos G1) ───────────────────────

TEST_F(RenderViewportDeferredTest, NearestAtlasPagesAreRegisteredNearestForTheGeometryPass) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs, "nearest");

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  bool saw_geometry = false;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 0)
      continue;
    saw_geometry = true;
    ASSERT_FALSE(draw.textures.empty());
    EXPECT_EQ(renderer.filter_of(draw.textures[0]), genie::texture_filter::Nearest);
  }
  EXPECT_TRUE(saw_geometry);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ComponentLayerProjectAndAtlasSayTheFilterInThatOrder) {
  using genie::texture_filter;
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs, "nearest");
  auto vp = make_deferred_viewport();
  // Of the quads of "Far" and "Near", in that order.
  const auto drawn = [&] {
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    std::vector<texture_filter> out;
    for (const auto& draw : renderer.draws)
      if (draw.pass_index == 0)
        out.insert(out.end(), static_cast<size_t>(draw.vertex_count) / 4, draw.filter);
    return out;
  };
  const genie::scene_ptr scene = gs->scene_manager->find("DeferredTestScene"_key);
  ASSERT_TRUE(scene);
  const auto entry = [](dynamic& parent, bdg::bison::key_t collection, bdg::bison::key_t key) {
    return (*parent.findField<dynamic_ptr>(collection))->findField<dynamic_ptr>(key)->get();
  };
  dynamic* layer = entry(*scene, "layers"_key, "L"_key);
  const auto sprite_of = [&](bdg::bison::key_t name) {
    return static_cast<genie::object*>(entry(*layer, "objects"_key, name))->component_as<genie::sprite_component>();
  };
  auto* near_sprite = sprite_of("Near"_key);
  auto* far_sprite = sprite_of("Far"_key);
  using filters = std::vector<texture_filter>;
  constexpr auto kNearest = texture_filter::Nearest, kLinear = texture_filter::Linear,
                 kPixelArt = texture_filter::PixelArt;

  EXPECT_EQ(drawn(), (filters{kNearest, kNearest})); // the atlas's
  genie::config::load_layers({extensions::from_json(R"({"render": {"texture_filter": "Linear"}})")});
  EXPECT_EQ(drawn(), (filters{kLinear, kLinear}));
  (*layer)["texture_filter"_key] = "PixelArt"_key;
  EXPECT_EQ(drawn(), (filters{kPixelArt, kPixelArt}));
  (*near_sprite)["texture_filter"_key] = "Nearest"_key;
  EXPECT_EQ(drawn(), (filters{kPixelArt, kNearest}));
  genie::config::load_layers({});
  (*layer)["texture_filter"_key] = "Inherit"_key;
  (*far_sprite)["texture_filter"_key] = "Linear"_key;
  EXPECT_EQ(drawn(), (filters{kLinear, kNearest}));
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LinearAtlasPagesStayLinear) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 0 && !draw.textures.empty())
      EXPECT_EQ(renderer.filter_of(draw.textures[0]), genie::texture_filter::Linear);
  sa.stop();
}

TEST(PipelineLibraryTest, BuildsAPipelineOnceAndRemembersItsFailure) {
  mock_deferred_renderer renderer;
  int built = 0;
  const auto make = [&] {
    ++built;
    return genie::gpu_pipeline_desc{};
  };
  const uint64_t key = genie::pipeline_key(genie::pipeline_kind::sprite, {1});
  const genie::gpu_pipeline_id first = genie::pipeline_library::builtin(renderer, key, make);
  EXPECT_NE(first, nullptr);
  EXPECT_EQ(genie::pipeline_library::builtin(renderer, key, make), first);
  EXPECT_EQ(built, 1);
  EXPECT_EQ(renderer.pipeline_requests, 1);
  // Another revision of a shader is another pipeline.
  genie::pipeline_library::builtin(renderer, genie::pipeline_key(genie::pipeline_kind::sprite, {2}), make);
  EXPECT_EQ(built, 2);

  const uint64_t broken = genie::pipeline_key(genie::pipeline_kind::sprite, {3});
  const auto fail = [&]() -> genie::gpu_pipeline_desc {
    ++built;
    genie::gpu_pipeline_desc desc;
    desc.vertex_stride = 4321; // the failing renderer below rejects it
    return desc;
  };
  struct rejecting : mock_deferred_renderer {
    genie::gpu_pipeline_id create_gpu_pipeline(const genie::gpu_pipeline_desc&) override { return nullptr; }
  } none;
  built = 0;
  for (int i = 0; i < 2; ++i) {
    std::string error;
    EXPECT_EQ(genie::pipeline_library::get(none, broken, fail, [] { return std::string("test"); }, &error), nullptr);
    EXPECT_FALSE(error.empty());
  }
  EXPECT_EQ(built, 1);
}

TEST(DeferredCapableRendererFilter, SetAndResetTextureFilter) {
  struct filter_only : genie::deferred_capable_renderer {
    genie::gpu_target_group begin_gpu_pass(const genie::gpu_pass_desc&) override { return nullptr; }
    void end_gpu_pass() override {}
    genie::gpu_pipeline_id create_gpu_pipeline(const genie::gpu_pipeline_desc&) override { return nullptr; }
    void draw_gpu(genie::gpu_pipeline_id, const void*, int, const uint16_t*, int, const std::vector<ImTextureID>&,
        const void*, size_t) override {}
    genie::geometry_buffer upload_geometry(std::span<const std::byte>) override { return {}; }
    void draw_quads(const genie::quad_batch&) override {}
    ImTextureID gpu_target_texture(genie::gpu_target_group, int) override { return ImTextureID{}; }
    ImTextureID create_solid_texture(uint8_t, uint8_t, uint8_t, uint8_t) override { return ImTextureID{}; }
    genie::gpu_dynamic_texture create_dynamic_texture(int, int) override { return nullptr; }
    void update_dynamic_texture(genie::gpu_dynamic_texture, const uint8_t*) override {}
    ImTextureID dynamic_texture_handle(genie::gpu_dynamic_texture) override { return ImTextureID{}; }
    void destroy_dynamic_texture(genie::gpu_dynamic_texture) override {}
    void release_gpu_targets(uint64_t) override {}

   protected:
    bool backend_supports_target_format(genie::gpu_target_format) const override { return true; }
  } r;
  EXPECT_EQ(r.filter_of(ImTextureID{7}), genie::texture_filter::Linear);
  r.set_texture_filter(ImTextureID{7}, genie::texture_filter::Nearest);
  EXPECT_EQ(r.filter_of(ImTextureID{7}), genie::texture_filter::Nearest);
  EXPECT_EQ(r.filter_of(ImTextureID{8}), genie::texture_filter::Linear);
  r.set_texture_filter(ImTextureID{7}, genie::texture_filter::Linear);
  EXPECT_EQ(r.filter_of(ImTextureID{7}), genie::texture_filter::Linear);
}

// ── Lighting pass uniforms ────────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, LightingPassUniformReflectsLightComponentColorIntensityRange) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  const mock_deferred_renderer::draw_record* lighting_draw = nullptr;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index == 1)
      lighting_draw = &draw;
  }
  ASSERT_NE(lighting_draw, nullptr);
  ASSERT_EQ(lighting_draw->uniform_bytes.size(), sizeof(captured_lighting_uniforms));

  captured_lighting_uniforms uniforms;
  std::memcpy(&uniforms, lighting_draw->uniform_bytes.data(), sizeof(uniforms));

  ASSERT_EQ(uniforms.light_count, 1);
  const auto& light = uniforms.lights[0];
  EXPECT_NEAR(light.pos_x, 30.0f, 0.01f);
  EXPECT_NEAR(light.pos_y, 40.0f, 0.01f);
  EXPECT_NEAR(light.color_r, 0.2f, 0.01f);
  EXPECT_NEAR(light.color_g, 0.4f, 0.01f);
  EXPECT_NEAR(light.color_b, 0.6f, 0.01f);
  EXPECT_NEAR(light.intensity, 2.5f, 0.01f);
  EXPECT_NEAR(light.range, 123.0f, 0.01f);
  EXPECT_EQ(light.light_type, 0); // Point

  sa.stop();
}

// ── Ambient light, directional elevation, emissive (spec/26 G2/G3) ──────────

namespace {

/// Renders @p gs's test scene; returns the lighting pass's decoded uniforms.
captured_lighting_uniforms render_lighting(genie::context& gs) {
  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  ImGui::NewFrame();
  ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
  genie::render_viewport(renderer, *vp, gs);
  ImGui::End();
  ImGui::EndFrame();
  captured_lighting_uniforms uniforms{};
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 1 && draw.uniform_bytes.size() == sizeof(uniforms))
      std::memcpy(&uniforms, draw.uniform_bytes.data(), sizeof(uniforms));
  return uniforms;
}

/// Renders build_test_scene() after @p tweak edits its one LightComponent;
/// returns the lighting pass's decoded uniforms.
captured_lighting_uniforms render_with_light(
    genie::context& gs, const std::function<void(genie::light_component&)>& tweak) {
  build_test_scene(gs);
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  EXPECT_NE(sc, nullptr);
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::layer&, genie::object&, genie::light_component& l) { tweak(l); });

  return render_lighting(gs);
}

} // namespace

TEST_F(RenderViewportDeferredTest, AmbientLightPacksLightTypeTwo) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component& l) { l["light_type"_key] = "Ambient"_key; });
  ASSERT_EQ(u.light_count, 1);
  EXPECT_EQ(u.lights[0].light_type, 2);
  EXPECT_NEAR(u.lights[0].intensity, 2.5f, 1e-4f);
  sa.stop();
}

// The editor's prefab edit mode: the temporary scene holds the prefab alone.
TEST_F(RenderViewportDeferredTest, APrefabStageWithoutLightsGetsAWhiteAmbientLight) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context& gs = *sa.ctx;
  build_test_scene(gs);
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  genie::object* lamp = nullptr;
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::layer&, genie::object& o, genie::light_component&) { lamp = &o; });
  ASSERT_NE(lamp, nullptr);
  lamp->remove_component("LightComponent"_key);
  EXPECT_EQ(render_lighting(gs).light_count, 0); // a game scene stays dark

  (*sc)["prefab_path"_key] = std::string{"prefabs/hero.prefab"};
  const auto u = render_lighting(gs);
  ASSERT_EQ(u.light_count, 1);
  EXPECT_EQ(u.lights[0].light_type, 2);
  EXPECT_FLOAT_EQ(u.lights[0].intensity, 1.0f);
  sa.stop();
}

// -- Light occlusion (spec/50_light_occlusion/DESIGN.md) ---------------------

namespace {

/// Adds a wall (a polygon occluder) to the test scene's layer.
void add_test_wall(genie::context& gs) {
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  genie::layer* target = nullptr;
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::layer& l, genie::object&, genie::light_component&) { target = &l; });
  ASSERT_NE(target, nullptr);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(30.0f, 70.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto wall = dynamic::instantiate<genie::occluder_component>("genie"_key, "OccluderComponent"_key);
  (*wall)["source"_key] = "Footprint"_key;
  (*wall)["footprint_width"_key] = 40.0f;
  (*wall)["footprint_depth"_key] = 8.0f;
  obj->set_component("OccluderComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});
  target->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
}

} // namespace

TEST_F(RenderViewportDeferredTest, OccludedLightGetsARowAndUploadsTheMapOncePerChange) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  build_test_scene(*sa.ctx);
  add_test_wall(*sa.ctx);
  auto sc = sa.ctx->scene_manager->find("DeferredTestScene"_key);
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [](genie::layer&, genie::object&, genie::light_component& l) { l["occlusion"_key] = true; });

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  auto frame = [&] {
    ImGui::NewFrame();
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer, *vp, *sa.ctx);
    ImGui::End();
    ImGui::EndFrame();
  };
  frame();
  captured_lighting_uniforms u{};
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 1 && draw.uniform_bytes.size() == sizeof(u))
      std::memcpy(&u, draw.uniform_bytes.data(), sizeof(u));
  ASSERT_EQ(u.light_count, 1);
  EXPECT_FLOAT_EQ(u.lights[0].occ_row, 1.0f);
  EXPECT_FLOAT_EQ(u.lights[0].occ_strength, 1.0f);
  EXPECT_GT(u.lights[0].occ_reach, 0.0f);
  EXPECT_GT(u.occlusion_samples, 0);
  EXPECT_GE(renderer.dynamic_texture_updates, 1);

  // Nothing moved: the rows are reused and the map is not uploaded again.
  const int uploads = renderer.dynamic_texture_updates;
  frame();
  EXPECT_EQ(renderer.dynamic_texture_updates, uploads);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LightWithoutOcclusionBindsNoMapAndUploadsNothing) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  build_test_scene(*sa.ctx);
  add_test_wall(*sa.ctx); // the light keeps the default `occlusion` = false
  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  ImGui::NewFrame();
  ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
  genie::render_viewport(renderer, *vp, *sa.ctx);
  ImGui::End();
  ImGui::EndFrame();
  captured_lighting_uniforms u{};
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == 1 && draw.uniform_bytes.size() == sizeof(u))
      std::memcpy(&u, draw.uniform_bytes.data(), sizeof(u));
  ASSERT_EQ(u.light_count, 1);
  EXPECT_FLOAT_EQ(u.lights[0].occ_row, 0.0f);
  EXPECT_EQ(u.occlusion_samples, 0);
  EXPECT_EQ(renderer.dynamic_texture_updates, 0);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DirectionalElevationTiltsTheLightTowardTheViewerSide) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component& l) {
    l["light_type"_key] = "Directional"_key;
    l["elevation"_key] = 30.0f;
  });
  ASSERT_EQ(u.light_count, 1);
  const auto& light = u.lights[0];
  EXPECT_EQ(light.light_type, 1);
  EXPECT_NEAR(std::sqrt(light.dir_x * light.dir_x + light.dir_y * light.dir_y), std::cos(0.5235988f), 1e-4f);
  EXPECT_NEAR(light._pad1, 0.5f, 1e-4f); // sin(30 degrees)
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DirectionalWithoutElevationStaysHorizontal) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component& l) { l["light_type"_key] = "Directional"_key; });
  const auto& light = u.lights[0];
  EXPECT_NEAR(std::sqrt(light.dir_x * light.dir_x + light.dir_y * light.dir_y), 1.0f, 1e-4f);
  EXPECT_FLOAT_EQ(light._pad1, 0.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, PointLightWithoutConeIsAFullCircle) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component&) {});
  const auto& light = u.lights[0];
  EXPECT_FLOAT_EQ(light.cone_outer, 0.0f);
  EXPECT_FLOAT_EQ(light.cone_inner, 0.0f);
  EXPECT_FLOAT_EQ(light._pad1, 0.0f); // inner radius
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, SpotLightPacksInnerRadiusAndCone) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component& l) {
    l["inner_range"_key] = 40.0f;
    l["outer_angle"_key] = 90.0f;
    l["inner_angle"_key] = 60.0f;
  });
  const auto& light = u.lights[0];
  EXPECT_NEAR(light._pad1, 40.0f, 1e-3f);
  EXPECT_NEAR(light.cone_outer, 1.0f + std::cos(0.7853982f), 1e-4f);
  EXPECT_NEAR(light.cone_inner, 1.0f + std::cos(0.5235988f), 1e-4f);
  // Unrotated, the cone points up the screen.
  EXPECT_NEAR(light.dir_x, 0.0f, 1e-4f);
  EXPECT_NEAR(light.dir_y, -1.0f, 1e-4f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, SpotLightInnerValuesAreClampedToTheOuterOnes) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  auto u = render_with_light(*sa.ctx, [](genie::light_component& l) {
    l["inner_range"_key] = 1000.0f;
    l["outer_angle"_key] = 80.0f;
    l["inner_angle"_key] = 200.0f;
  });
  const auto& light = u.lights[0];
  EXPECT_NEAR(light._pad1, light.range, 1e-3f);
  EXPECT_NEAR(light.cone_inner, light.cone_outer, 1e-5f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, MeshEmissiveReachesEveryGeometryVertex) {
  for (float emissive : {0.0f, 0.75f}) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    build_test_scene(*gs);
    edit_meshes(*gs, [&](genie::sprite_component& mesh) { mesh["emissive"_key] = emissive; });

    auto vp = make_deferred_viewport();
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

    size_t checked = 0;
    for (const auto& draw : renderer.draws) {
      if (draw.pass_index != 0)
        continue;
      std::vector<captured_geometry_vertex> verts(draw.vertex_bytes.size() / sizeof(captured_geometry_vertex));
      std::memcpy(verts.data(), draw.vertex_bytes.data(), verts.size() * sizeof(captured_geometry_vertex));
      for (const auto& v : verts) {
        EXPECT_NEAR(v.emissive, emissive, kPackedStep);
        ++checked;
      }
    }
    EXPECT_GT(checked, 0u);
    sa.stop();
  }
}

// ── Sprite shader binding (spec/42_sprite_surface section 3.1) ──────────────

TEST_F(RenderViewportDeferredTest, MeshWithCustomShaderAppendsCustomTextureAfterTheFixedTwo) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_shader_test_scene(*gs);

  auto vp = make_deferred_viewport(200, 200, "ShaderTestScene");
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  const mock_deferred_renderer::draw_record* plain_draw = nullptr;
  const mock_deferred_renderer::draw_record* shaded_draw = nullptr;
  int geometry_draw_count = 0;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 0)
      continue;
    ++geometry_draw_count;
    if (draw.textures.size() == 2)
      plain_draw = &draw;
    else
      shaded_draw = &draw;
  }
  ASSERT_EQ(geometry_draw_count, 2);
  ASSERT_NE(plain_draw, nullptr);
  ASSERT_NE(shaded_draw, nullptr);

  // "Plain" (no shader): the fixed pipeline/2-texture/no-uniform path,
  // completely unaffected by this feature.
  EXPECT_EQ(plain_draw->textures.size(), 2u);
  EXPECT_TRUE(plain_draw->uniform_bytes.empty());

  // "Shaded": fixed albedo/normal first (bindings 0-1, same as
  // "Plain"'s), then the shader's one declared Custom texture ("mask")
  // appended at binding 2 -- never reordered (shader_texture_desc's doc
  // comment). "mask" is a plain texture_asset (shader-declared custom
  // texture slots are out of scope for the atlas refactor,
  // spec/07_rendering/DESIGN.md's "Draw-call batching" section), a genuinely
  // different resolved texture than the atlas page "Plain"/"Shaded" share as
  // their fixed albedo -- so it's asserted as present-and-distinct here, not
  // equal to the albedo id the way both once coincidentally were.
  ASSERT_EQ(shaded_draw->textures.size(), 3u);
  EXPECT_EQ(shaded_draw->textures[0], plain_draw->textures[0]); // same atlas page as albedo
  EXPECT_NE(shaded_draw->textures[2], shaded_draw->textures[0]); // "mask" is its own distinct texture

  // A different (real, content-hashed) pipeline than the shared built-in one.
  EXPECT_NE(shaded_draw->pipeline, plain_draw->pipeline);

  sa.stop();
}

// A sprite never shows as the built-in shader draws it while its own one is
// loading; one that failed to load does.
TEST_F(RenderViewportDeferredTest, ASpriteIsDrawnOnceItsShaderIsLoaded) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_shader_test_scene(*gs);
  const auto shader = gs->asset_manager->find("shaders/toon.shader", "ShaderAsset"_key);
  ASSERT_NE(shader, nullptr);
  auto vp = make_deferred_viewport(200, 200, "ShaderTestScene");
  const auto sprites_drawn = [&](bison::key_t state) {
    {
      const auto lock = shader->write_lock();
      (*shader)["state"_key] = state;
    }
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    size_t vertices = 0;
    for (const auto& draw : renderer.draws)
      if (draw.pass_index == 0)
        vertices += draw.vertex_bytes.size() / sizeof(captured_geometry_vertex);
    return vertices / 4;
  };
  EXPECT_EQ(sprites_drawn("loading"_key), 1u); // the plain one
  EXPECT_EQ(sprites_drawn("loaded"_key), 2u);
  EXPECT_EQ(sprites_drawn("failed"_key), 2u);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, MeshWithCustomShaderPacksCustomParamValueIntoUniformBytes) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_shader_test_scene(*gs);

  auto vp = make_deferred_viewport(200, 200, "ShaderTestScene");
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  const mock_deferred_renderer::draw_record* shaded_draw = nullptr;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index == 0 && draw.textures.size() == 3)
      shaded_draw = &draw;
  }
  ASSERT_NE(shaded_draw, nullptr);

  // One declared float param ("rim") -> std140-packs to a single 4-byte
  // float at offset 0, holding the mesh-authored value (7.5, set by
  // build_shader_test_scene()), not the shader's declared default (1).
  ASSERT_GE(shaded_draw->uniform_bytes.size(), sizeof(float));
  float rim_value = 0.0f;
  std::memcpy(&rim_value, shaded_draw->uniform_bytes.data(), sizeof(float));
  EXPECT_FLOAT_EQ(rim_value, 7.5f);

  sa.stop();
}

// ── No-op / dispatch guards ───────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, DeferredModeIsSafeNoOpWhenRendererLacksGpuPassSupport) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  wish::imgui_renderer renderer; // base class: no deferred_capable_renderer
  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LegacyRenderModeFieldIsIgnored) {
  // spec/28_unified_deferred_rendering: one pipeline; a layout still
  // setting the removed "render_mode": "Forward" renders the same way.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  (*vp)["render_mode"_key] = "Forward"_key;
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_GE(renderer.pass_descs.size(), 2u);
  EXPECT_FALSE(renderer.draws.empty());

  sa.stop();
}

// ── Text overlay ────────────────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, TextRendersAsGeometryInTheGbuffer) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);

  mock_deferred_renderer renderer;

  // Glyph quads in the geometry pass, drawn with the font shader (one
  // sampler: the glyph page) -- not an ImGui overlay.
  auto vp = make_text_viewport();
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  // "Hello" wraps in the 40x20 box: the line that leaves it is dropped.
  EXPECT_GT(renderer.text_vertex_count(), 0);
  EXPECT_EQ(renderer.text_vertex_count() % 4, 0);
  for (const auto& d : renderer.draws) {
    const genie::gpu_pipeline_desc* desc = renderer.pipeline_desc(d.pipeline);
    if (d.text) {
      EXPECT_EQ(d.textures.size(), 1u);
      EXPECT_EQ(desc->color_target_count, 3); // the G-buffer contract
    }
  }

  sa.stop();
}

// spec/66 REN-5: a text that did not change is not laid out again.
TEST_F(RenderViewportDeferredTest, TextIsLaidOutOncePerChange) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);
  mock_deferred_renderer renderer;
  auto vp = make_text_viewport();
  const auto frame = [&] { in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }); };
  const auto layouts = [] { return genie::text::debug_layout_count(); };

  frame();
  const uint64_t after_first = layouts();
  frame();
  EXPECT_EQ(layouts(), after_first);

  auto sc = gs->scene_manager->find("TextScene"_key);
  genie::text_component* text = nullptr;
  sc->for_each_component<genie::text_component>(
      "TextComponent"_key, [&](genie::layer&, genie::object&, genie::text_component& t) { text = &t; });
  ASSERT_NE(text, nullptr);
  for (const char* key : {"text", "width", "line_spacing", "align"}) {
    if (std::string_view(key) == "text")
      (*text)["text"_key] = std::string{"Bye"};
    else if (std::string_view(key) == "width")
      (*text)["width"_key] = 80.0f;
    else if (std::string_view(key) == "line_spacing")
      (*text)["line_spacing"_key] = 1.5f;
    else
      (*text)["align"_key] = "Right"_key;
    const uint64_t before = layouts();
    frame();
    EXPECT_EQ(layouts(), before + 1) << key;
    frame();
    EXPECT_EQ(layouts(), before + 1) << key;
  }
  sa.stop();
}

// ── Camera parallax (spec/25_camera_parallax/PLAN.md step 4) ────────────────

namespace {

genie::layer& deferred_scene_layer(genie::context& gs) {
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  genie::layer* lyr = nullptr;
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    if (!lyr)
      lyr = &l;
  });
  return *lyr;
}

std::vector<captured_geometry_vertex> geometry_vertices(const mock_deferred_renderer& renderer) {
  std::vector<captured_geometry_vertex> out;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 0)
      continue;
    size_t count = draw.vertex_bytes.size() / sizeof(captured_geometry_vertex);
    size_t start = out.size();
    out.resize(start + count);
    std::memcpy(out.data() + start, draw.vertex_bytes.data(), count * sizeof(captured_geometry_vertex));
  }
  return out;
}

captured_lighting_uniforms lighting_uniforms(const mock_deferred_renderer& renderer) {
  captured_lighting_uniforms uniforms{};
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index == 1 && draw.uniform_bytes.size() == sizeof(uniforms))
      std::memcpy(&uniforms, draw.uniform_bytes.data(), sizeof(uniforms));
  }
  return uniforms;
}

void set_camera(wish::ui_element& vp, float x, float y) {
  genie::vec2_field_view camera_position_view(vp["camera_position"_key]);
  camera_position_view = genie::vec2{x, y};
}

} // namespace

TEST_F(RenderViewportDeferredTest, FarLayerGeometryVerticesUseLayerView) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  deferred_scene_layer(*gs)["camera_distance"_key] = 2.0f;

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  // Two 10x10 quads at the origin, drawn at half size: 5 px of a 200 px
  // viewport -> clip x in [-0.025, 0.025].
  auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
  ASSERT_EQ(quads.size(), 2u);
  for (const auto& q : quads) {
    const auto& v = q.v0;
    EXPECT_NEAR(std::abs(v.x), 0.025f, 1e-4f);
    EXPECT_NEAR(std::abs(v.y), 0.025f, 1e-4f);
  }

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, TheQuadsOfALayerCarryItsHaze) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  deferred_scene_layer(*gs)["haze"_key] = std::vector<float>{1.0f, 0.0f, 0.0f, 0.2f};

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_FALSE(renderer.uploads.empty());
  const std::vector<std::byte>& bytes = renderer.uploads.front();
  ASSERT_EQ(bytes.size(), 8 * sizeof(genie::viewport::packed_vertex)); // two quads
  for (size_t i = 0; i < 8; ++i) {
    genie::viewport::packed_vertex v;
    std::memcpy(&v, bytes.data() + i * sizeof(v), sizeof(v));
    EXPECT_EQ(v.haze[0], 255);
    EXPECT_EQ(v.haze[1], 0);
    EXPECT_EQ(v.haze[3], 51);
  }

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LightOnFarLayerIsProjectedToReferencePlane) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  deferred_scene_layer(*gs)["camera_distance"_key] = 2.0f;

  auto vp = make_deferred_viewport();
  set_camera(*vp, 10.0f, 0.0f);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto uniforms = lighting_uniforms(renderer);
  ASSERT_EQ(uniforms.light_count, 1);
  // Layer point (30, 40), camera (10, 0), scale 0.5 -> (20, 20); range halves.
  EXPECT_NEAR(uniforms.lights[0].pos_x, 20.0f, 0.01f);
  EXPECT_NEAR(uniforms.lights[0].pos_y, 20.0f, 0.01f);
  EXPECT_NEAR(uniforms.lights[0].range, 61.5f, 0.01f);
  // The lighting pass still reconstructs with the base camera.
  EXPECT_NEAR(uniforms.camera_x, 10.0f, 0.01f);
  EXPECT_NEAR(uniforms.camera_zoom, 1.0f, 0.01f);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LightOnScreenSpaceLayerFollowsTheCamera) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  deferred_scene_layer(*gs)["screen_space"_key] = true;

  auto vp = make_deferred_viewport();
  set_camera(*vp, 10.0f, -5.0f);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto uniforms = lighting_uniforms(renderer);
  ASSERT_EQ(uniforms.light_count, 1);
  EXPECT_NEAR(uniforms.lights[0].pos_x, 40.0f, 0.01f);
  EXPECT_NEAR(uniforms.lights[0].pos_y, 35.0f, 0.01f);
  EXPECT_NEAR(uniforms.lights[0].range, 123.0f, 0.01f);

  sa.stop();
}

// ── Layer order without a depth buffer (spec/28_unified_deferred_rendering) ──

namespace {

/// @brief A 10x10 textured quad at (0, @p y) with pose depth @p depth.
std::shared_ptr<genie::object> make_sorting_quad(float y, float depth) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(0.0f, y);
  // Larger depth, further back: the sort order (pose depth is gone).
  (*pose)["sort_order"_key] = static_cast<int32_t>(std::lround(-depth * 1000.0f));
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 10.0f;
  (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  return obj;
}

void prepare_sorting_atlas(genie::context& gs) {
  write_test_atlas(gs, "textures/test.atlas", "chair", "linear");
  gs.asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/test.atlas");
}

} // namespace

TEST_F(RenderViewportDeferredTest, BackLayerWithSmallerDepthStaysBehind) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  prepare_sorting_atlas(*gs);
  // The back layer's quad has the *smaller* pose depth; layer order still
  // puts it behind: it is submitted first.
  auto back = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*back)["order"_key] = int32_t{0};
  back->add_object("Back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(0.0f, 0.1f))});
  auto front = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*front)["order"_key] = int32_t{1};
  front->add_object("Front"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(2.0f, 0.9f))});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("BackLayer"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(back)});
  sc->add_layer("FrontLayer"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(front)});
  sc->save("slices.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("slices.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto quads = genie::test::geometry_quads(renderer, 200.0f, 200.0f);
  ASSERT_EQ(quads.size(), 2u);
  EXPECT_NEAR(quads[0].center.y, 100.0f, 0.01f); // Back (y = 0) first
  EXPECT_NEAR(quads[1].center.y, 102.0f, 0.01f); // then Front (y = 2)
  sa.stop();
}

// ── Offscreen rendering and lazy thumbnails ──────────────────────────────────

namespace {

/// A saved ".scene" with one 10x10 mesh object at the origin.
void save_thumbnail_scene(genie::context& gs, const std::string& path, float size = 10.0f,
    bool flat = false) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = size;
  (*mesh)["height"_key] = flat ? size * 0.5f : size;
  if (flat)
    (*mesh)["ground_orientation"_key] = "Flat"_key;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Thing"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  std::filesystem::create_directories((gs.resource_dir / path).parent_path());
  sc->save(path, gs.resource_dir);
}

} // namespace

TEST_F(RenderViewportDeferredTest, RenderSceneOffscreenReadsTheLitTargetAndDrawsNoWindowImage) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  mock_deferred_renderer renderer;
  std::vector<uint8_t> rgba;
  genie::offscreen_view view;
  bool ok = false;
  int draw_cmds_before = 0;
  in_frame([&] {
    draw_cmds_before = ImGui::GetWindowDrawList()->CmdBuffer.Size;
    ok = genie::render_scene_offscreen(renderer, *gs, "DeferredTestScene", 128, view, rgba);
    EXPECT_EQ(ImGui::GetWindowDrawList()->CmdBuffer.Size, draw_cmds_before); // nothing composited to the window
  });
  ASSERT_TRUE(ok);
  EXPECT_EQ(rgba.size(), 128u * 128u * 4u);
  ASSERT_EQ(renderer.pass_descs.size(), 2u); // same geometry + lighting passes
  EXPECT_EQ(renderer.pass_descs[0].width, 128);
  EXPECT_EQ(renderer.readbacks, 1);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, RenderSceneOffscreenLightsAnUnlitSceneWithAmbient) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "unlit.bin");
  ASSERT_NE(gs->scene_manager->load("unlit.bin", "Unlit"_key), nullptr);

  mock_deferred_renderer renderer;
  std::vector<uint8_t> rgba;
  in_frame([&] { genie::render_scene_offscreen(renderer, *gs, "Unlit", 64, {}, rgba); });
  const mock_deferred_renderer::draw_record* lighting = nullptr;
  for (const auto& d : renderer.draws)
    if (d.pass_index == 1)
      lighting = &d;
  ASSERT_NE(lighting, nullptr);
  ASSERT_GE(lighting->uniform_bytes.size(), sizeof(captured_lighting_uniforms));
  captured_lighting_uniforms u;
  std::memcpy(&u, lighting->uniform_bytes.data(), sizeof(u));
  ASSERT_EQ(u.light_count, 1);
  EXPECT_EQ(u.lights[0].light_type, 2); // ambient
  EXPECT_FLOAT_EQ(u.lights[0].intensity, 1.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, RenderSceneOffscreenFailsCleanly) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  mock_deferred_renderer renderer;
  std::vector<uint8_t> rgba{1, 2, 3};
  in_frame([&] {
    EXPECT_FALSE(genie::render_scene_offscreen(renderer, *gs, "NoSuchScene", 64, {}, rgba));
    EXPECT_TRUE(rgba.empty());
    EXPECT_FALSE(genie::render_scene_offscreen(renderer, *gs, "NoSuchScene", 0, {}, rgba));
  });
  EXPECT_TRUE(renderer.pass_descs.empty());
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ThumbnailGeneratorWritesASidecarForAScene) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "scenes/pretty.scene");
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();

  gs->thumbnails->request("scenes/pretty.scene");
  gs->thumbnails->request("scenes/pretty.scene"); // duplicate: ignored
  mock_deferred_renderer renderer;
  const auto sidecar = gs->resource_dir / "scenes/pretty.scene.thumbnail.png";
  const auto preview = gs->resource_dir / "scenes/pretty.scene.preview.png"; // written last
  for (int frame = 0; frame < 400 && !std::filesystem::exists(preview); ++frame) {
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
    if (gs->thumbnails->busy())
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  ASSERT_TRUE(std::filesystem::exists(sidecar));
  EXPECT_GT(std::filesystem::file_size(sidecar), 0u);

  in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
  EXPECT_EQ(gs->thumbnails->take_finished(), std::vector<std::string>{"scenes/pretty.scene.preview.png"});
  EXPECT_FALSE(gs->thumbnails->busy());
  // The scratch scene never stays registered (so no manager ticks it).
  EXPECT_EQ(gs->scene_manager->find("__thumbnail_scene"_key), nullptr);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, PreviewsShowTheWholeSceneAndAreRemadeOnRequest) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "scenes/pretty.scene"); // one 10 x 10 sprite
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  mock_deferred_renderer renderer;
  const auto file = gs->resource_dir / "scenes/pretty.scene.preview.png";
  auto make = [&] {
    std::filesystem::remove(file);
    gs->thumbnails->request_preview("scenes/pretty.scene");
    for (int frame = 0; frame < 400 && !std::filesystem::exists(file); ++frame) {
      in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return genie::read_scene_preview_info(file);
  };
  const auto info = make();
  ASSERT_TRUE(info);
  EXPECT_EQ(info->plane, genie::world_plane::floor);
  EXPECT_GE(info->area.max.x - info->area.min.x, 10.0f);
  EXPECT_LE(info->area.max.x - info->area.min.x, 12.0f) << "tight around the sprite";
  EXPECT_FALSE(std::filesystem::exists(genie::scene_preview_level_file(file.string(), 1))) << "small enough";

  save_thumbnail_scene(*gs, "scenes/pretty.scene", 600.0f);
  const auto large = make();
  ASSERT_TRUE(large) << "a saved scene's preview is made again";
  EXPECT_GE(large->width, 600);
  int width = large->width;
  for (int level = 1; level <= 2; ++level) {
    std::ifstream in(genie::scene_preview_level_file(file.string(), level), std::ios::binary);
    unsigned char head[20] = {}; // the width follows the header chunk's name
    ASSERT_TRUE(in.read(reinterpret_cast<char*>(head), sizeof(head)));
    width = (width + 1) / 2;
    EXPECT_EQ(head[18] * 256 + head[19], width);
  }
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ASceneThumbnailIsItsSmallestPreviewMadeSquare) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "scenes/wide.scene", 1000.0f, true); // 1000 x 500
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  mock_deferred_renderer renderer;
  const auto run = [&] {
    for (int frame = 0; frame < 400 && gs->thumbnails->busy(); ++frame) {
      in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };
  const auto thumbnail = gs->resource_dir / "scenes/wide.scene.thumbnail.png";
  gs->thumbnails->request("scenes/wide.scene");
  run();
  const auto info = genie::read_scene_preview_info(thumbnail);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->width, 250);
  EXPECT_EQ(info->height, 250);
  EXPECT_NEAR(info->area.max.x - info->area.min.x, 1000.0f, 1.0f) << "all of the scene";
  EXPECT_TRUE(std::filesystem::exists(gs->resource_dir / "scenes/wide.scene.preview.png"));

  // Another direction leaves it alone.
  std::filesystem::remove(thumbnail);
  gs->thumbnails->request_preview("scenes/wide.scene", genie::view_heading::east);
  run();
  EXPECT_FALSE(std::filesystem::exists(thumbnail));

  // So does a save when the user made one by hand.
  const auto source = gs->resource_dir / "source";
  std::filesystem::create_directories(source / "scenes");
  std::ofstream(source / "scenes/wide.thumbnail.png") << "png";
  gs->asset_manager->set_source_dir(source);
  gs->thumbnails->request_preview("scenes/wide.scene");
  run();
  EXPECT_FALSE(std::filesystem::exists(thumbnail));
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ASceneWithOnlyAHudIsSeenThroughItsCamera) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "hud.scene");
  auto sc = genie::scene::load("hud.scene", gs->resource_dir);
  sc->for_each_layer_ordered([](bdg::bison::key_t, genie::layer& l) { l["screen_space"_key] = true; });
  sc->save("hud.scene", gs->resource_dir);
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  mock_deferred_renderer renderer;
  gs->thumbnails->request("hud.scene");
  for (int frame = 0; frame < 400 && gs->thumbnails->busy(); ++frame) {
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  const auto info = genie::read_scene_preview_info(gs->resource_dir / "hud.scene.thumbnail.png");
  ASSERT_TRUE(info);
  EXPECT_EQ(info->width, 128);
  EXPECT_FALSE(std::filesystem::exists(gs->resource_dir / "hud.scene.preview.png")) << "nothing to show in a world";
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, PreviewsAreRenderedInTheirDirection) {
  using genie::view_heading;
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  // One flat 20 x 10 sprite, so that turning it shows.
  save_thumbnail_scene(*gs, "scenes/flat.scene", 20.0f, true);
  mock_deferred_renderer renderer;
  auto make = [&](view_heading heading) {
    const auto file = genie::scene_preview_file((gs->resource_dir / "scenes/flat.scene").string(), heading);
    gs->thumbnails->request_preview("scenes/flat.scene", heading);
    for (int frame = 0; frame < 400 && !std::filesystem::exists(file); ++frame) {
      in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return genie::read_scene_preview_info(file);
  };
  const auto north = make(view_heading::north), east = make(view_heading::east), iso = make(view_heading::north_west);
  ASSERT_TRUE(north && east && iso);
  EXPECT_EQ(north->width, 256) << "a small scene is enlarged";
  EXPECT_EQ(north->height, 128);
  EXPECT_EQ(east->width, 128);
  EXPECT_EQ(east->height, 256);
  EXPECT_NEAR(iso->width, 256, 1);
  EXPECT_NEAR(iso->height, 128, 1);
  EXPECT_NEAR(iso->area.max.x - iso->area.min.x, 30.0f / std::sqrt(2.0f), 0.2f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ThumbnailGeneratorSkipsAnUnloadableFileAndKeepsGoing) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  save_thumbnail_scene(*gs, "good.scene");
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  gs->thumbnails->request("missing.scene");
  gs->thumbnails->request("good.scene");

  mock_deferred_renderer renderer;
  const auto sidecar = gs->resource_dir / "good.scene.thumbnail.png";
  for (int frame = 0; frame < 400 && !std::filesystem::exists(sidecar); ++frame) {
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_TRUE(std::filesystem::exists(sidecar));
  EXPECT_FALSE(std::filesystem::exists(gs->resource_dir / "missing.scene.thumbnail.png"));
  sa.stop();
}

// The atlas is loaded by nothing else, and gives the sprite its shape.
TEST_F(RenderViewportDeferredTest, APrefabThumbnailShowsASpriteAtTheSizeOfItsImage) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  std::ofstream(gs->resource_dir / "wide.atlas", std::ios::binary) << genie::test::baked_atlas(
      R"({"page_size": 64, "channels": {"albedo": 1},
          "images": [{"name": "plank", "page": 0, "x": 0, "y": 0, "w": 64, "h": 16}]})");
  auto obj = genie::object::create("Plank");
  obj->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
  auto sprite = dynamic::create_instance("genie"_key, "SpriteComponent"_key);
  (*sprite)["image"_key] = std::string{"wide.atlas#plank"};
  obj->set_component("SpriteComponent"_key, sprite);
  gs->prefab_manager->create_from_object(*obj, "plank.prefab", false);

  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  gs->thumbnails->request("plank.prefab");
  mock_deferred_renderer renderer;
  const auto sidecar = gs->resource_dir / "plank.prefab.thumbnail.png";
  for (int frame = 0; frame < 400 && !std::filesystem::exists(sidecar); ++frame) {
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_TRUE(std::filesystem::exists(sidecar));
  ASSERT_FALSE(renderer.pass_descs.empty());
  EXPECT_EQ(renderer.pass_descs.back().width, 4 * renderer.pass_descs.back().height);
  sa.stop();
}

// ── Shadows (spec/33_2d_shadows/DESIGN.md) ───────────────────────────────────

namespace {

/// Builds build_test_scene() and switches shadows on: the light casts (with the
/// given softness and height), and every quad casts when @p mesh_casts.
void enable_test_shadows(genie::context& gs, bool light_casts, bool mesh_casts, float softness = 0.0f,
    float light_height = 40.0f) {
  build_test_scene(gs);
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  ASSERT_NE(sc, nullptr);
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::layer&, genie::object& obj, genie::light_component& l) {
        l["cast_shadows"_key] = light_casts;
        l["shadow_softness"_key] = softness;
        l["floor_pivot"_key] = std::vector<float>{0.0f, light_height};
      });
  sc->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::layer&, genie::object&, genie::sprite_component& m) {
        m["cast_shadows"_key] = mesh_casts;
      });
}

captured_lighting_uniforms lighting_uniforms_of(const mock_deferred_renderer& renderer, int pass_index) {
  captured_lighting_uniforms uniforms{};
  for (const auto& draw : renderer.draws)
    if (draw.pass_index == pass_index && draw.uniform_bytes.size() == sizeof(uniforms))
      std::memcpy(&uniforms, draw.uniform_bytes.data(), sizeof(uniforms));
  return uniforms;
}

} // namespace

// ── Post-processing pass counts (spec/34_post_processing PLAN steps 5-6) ─────

namespace {

/// @brief Writes a one-pass effect manifest reading @p inputs (fake shader
///        files: the mock renderer never compiles them).
std::string write_post_effect(const genie::context& gs, const std::string& name, const std::string& inputs) {
  const auto dir = gs.resource_dir / "postfx";
  std::filesystem::create_directories(dir);
  std::ofstream(dir / (name + ".frag.spv")) << "SPIRV";
  std::ofstream(dir / (name + ".frag.glsl")) << "#version 330 core\n";
  std::ofstream(dir / (name + ".postfx"), std::ios::binary) << genie::test::baked_postfx(
      R"({"prelude_version": 1, "stage": "Final", "passes": [{"name": "main", "inputs": [)" + inputs +
      R"(], "fragment_spv": ")" + name + R"(.frag.spv", "fragment_glsl": ")" + name + R"(.frag.glsl"}]})");
  const std::string path = "postfx/" + name + ".postfx";
  auto a = gs.asset_manager->load(path, "PostEffectAsset"_key);
  for (int i = 0; i < 400 && a->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return path;
}

/// @brief "Cam" scene: one camera; returns it.
genie::camera_component* make_camera_scene(genie::context& gs) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("cam.bin", gs.resource_dir);
  auto loaded = gs.scene_manager->load("cam.bin", "Cam"_key);
  genie::camera_component* found = nullptr;
  loaded->for_each_component<genie::camera_component>(
      "CameraComponent"_key, [&](genie::layer&, genie::object&, genie::camera_component& c) { found = &c; });
  return found;
}

} // namespace

// ── Thumbnails of post effects (spec/63_shader_thumbnails/DESIGN.md section 5) ─

TEST_F(RenderViewportDeferredTest, AnEffectThumbnailRunsItsFramesAndReadsBackOnce) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  const std::string path = write_post_effect(*gs, "moving", R"("source", "motion")");
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  gs->thumbnails->request(path);
  mock_deferred_renderer renderer;
  int frames = 0;
  for (; frames < 10000 && gs->thumbnails->busy(); ++frames) {
    const int before = renderer.readbacks;
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
    EXPECT_LE(renderer.readbacks - before, 1);
    // Time for the load, and for the thread that writes the PNG.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(renderer.readbacks, 1) << "only the last frame is read back";
  EXPECT_TRUE(std::filesystem::exists(gs->resource_dir / (path + ".thumbnail.png")));
  EXPECT_EQ(gs->thumbnails->take_finished(), std::vector<std::string>{path});
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, AFailedEffectIsTriedAgainOnceItsFileChanged) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  std::filesystem::create_directories(gs->resource_dir / "postfx");
  const std::string path = "postfx/late.postfx";
  std::ofstream(gs->resource_dir / path) << "garbage";
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  mock_deferred_renderer renderer;
  const auto run = [&] {
    for (int i = 0; i < 1000 && gs->thumbnails->busy(); ++i) {
      in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  gs->thumbnails->request(path);
  run();
  EXPECT_FALSE(std::filesystem::exists(gs->resource_dir / (path + ".thumbnail.png")));
  gs->thumbnails->request(path);
  EXPECT_FALSE(gs->thumbnails->busy()) << "not on every rescan";
  write_post_effect(*gs, "late", "");
  std::filesystem::last_write_time(
      gs->resource_dir / path, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(5));
  gs->thumbnails->request(path);
  EXPECT_TRUE(gs->thumbnails->busy());
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, NoShadowPassWithoutAShadowCastingLight) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  enable_test_shadows(*gs, /*light_casts=*/false, /*mesh_casts=*/true);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(renderer.pass_descs.size(), 2u); // geometry, lighting: exactly the pre-shadow frame
  captured_lighting_uniforms u = lighting_uniforms_of(renderer, 1);
  EXPECT_LT(u.lights[0]._pad0, 0.0f); // no shadow channel
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, NoShadowPassWithoutCasters) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  enable_test_shadows(*gs, /*light_casts=*/true, /*mesh_casts=*/false);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  EXPECT_EQ(renderer.pass_descs.size(), 2u);
  // The lighting pass still gets a (zero) mask so its third sampler is bound.
  const auto& lit = renderer.draws.back();
  ASSERT_EQ(lit.textures.size(), 6u);
  EXPECT_EQ(lit.textures[2], renderer.create_solid_texture(0, 0, 0, 0));
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, ShadowLightAddsAHalfResolutionMaskPassBeforeLighting) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  enable_test_shadows(*gs, /*light_casts=*/true, /*mesh_casts=*/true);

  auto vp = make_deferred_viewport(200, 200);
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(renderer.pass_descs.size(), 3u); // geometry, shadow mask, lighting
  EXPECT_EQ(renderer.pass_descs[0].color_count, 3);
  EXPECT_EQ(renderer.pass_descs[1].width, 100);
  EXPECT_EQ(renderer.pass_descs[1].height, 100);
  EXPECT_EQ(renderer.pass_descs[1].color_count, 1);
  EXPECT_EQ(renderer.pass_descs[2].width, 200);

  // The shadow pass issues ground stamps with the "max" blend.
  bool saw_max = false;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 1)
      continue;
    const genie::gpu_pipeline_desc* desc = renderer.pipeline_desc(draw.pipeline);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->color_target_count, 1);
    saw_max = saw_max || desc->blend_mode == genie::gpu_blend_mode::Max;
  }
  EXPECT_TRUE(saw_max);

  // The lighting pass samples the mask (target of pass 2 = group id 2) and
  // carries channel 0 / strength 1 for the light.
  const auto& lit = renderer.draws.back();
  ASSERT_EQ(lit.pass_index, 2);
  ASSERT_EQ(lit.textures.size(), 6u);
  EXPECT_EQ(lit.textures[2], ImTextureID{(uintptr_t{2} << 8) | 0u});
  captured_lighting_uniforms u = lighting_uniforms_of(renderer, 2);
  EXPECT_FLOAT_EQ(u.lights[0]._pad0, 0.0f);
  EXPECT_FLOAT_EQ(u.lights[0]._pad2, 1.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, SoftShadowsAddTwoBlurPassesAndHardOnesDoNot) {
  {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    enable_test_shadows(*gs, true, true, /*softness=*/8.0f);
    auto vp = make_deferred_viewport();
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    // geometry, mask, blur H, blur V, lighting -- blur targets are distinct slots
    ASSERT_EQ(renderer.pass_descs.size(), 5u);
    EXPECT_EQ(renderer.pass_descs[2].slot, 2);
    EXPECT_EQ(renderer.pass_descs[3].slot, 3);
    // Lighting reads the vertical blur's output, not the raw mask.
    EXPECT_EQ(renderer.draws.back().textures[2], ImTextureID{(uintptr_t{4} << 8) | 0u});
    sa.stop();
  }
  {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    enable_test_shadows(*gs, true, true, /*softness=*/0.0f);
    auto vp = make_deferred_viewport();
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    EXPECT_EQ(renderer.pass_descs.size(), 3u);
    sa.stop();
  }
}

TEST_F(RenderViewportDeferredTest, OnlyTheFourBrightestShadowLightsGetChannels) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  enable_test_shadows(*gs, true, true);
  auto sc = gs->scene_manager->find("DeferredTestScene"_key);
  ASSERT_NE(sc, nullptr);
  // Five more shadow lights of rising intensity (the scene's own is 2.5).
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    for (int i = 0; i < 5; ++i) {
      auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
      auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
      obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
      auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
      (*light)["intensity"_key] = 3.0f + float(i);
      (*light)["cast_shadows"_key] = true;
      obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
      lyr.add_object(bison::key_t{"ExtraLight" + std::to_string(i)}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    }
  });

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  captured_lighting_uniforms u = lighting_uniforms_of(renderer, 2);
  ASSERT_EQ(u.light_count, 6);
  int with_channel = 0;
  float original_channel = 99.0f;
  for (int i = 0; i < u.light_count; ++i) {
    if (u.lights[i]._pad0 >= 0.0f)
      ++with_channel;
    if (std::fabs(u.lights[i].intensity - 2.5f) < 1e-4f)
      original_channel = u.lights[i]._pad0;
  }
  EXPECT_EQ(with_channel, 4);
  EXPECT_LT(original_channel, 0.0f); // the dimmest light lost out
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DebugViewShadowBufferSetsTheLightingDebugMode) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  enable_test_shadows(*gs, true, true);
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::shadow_buffer);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  EXPECT_FLOAT_EQ(lighting_uniforms_of(renderer, 2).debug_view, 3.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DebugViewOcclusionSetsTheLightingDebugMode) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::occlusion_map);
  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  EXPECT_FLOAT_EQ(lighting_uniforms_of(renderer, 1).debug_view, 4.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, TheCollisionOverlayAlsoDrawsOccluderOutlines) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  add_test_wall(*gs);
  gs->editor_manager->set_game_debug_tools(true);
  auto vp = make_deferred_viewport();
  auto vertices = [&](bool overlay) {
    gs->editor_manager->set_show_physics_overlay(overlay);
    mock_deferred_renderer renderer;
    int count = 0;
    ImGui::NewFrame();
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer, *vp, *gs);
    count = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    ImGui::End();
    ImGui::EndFrame();
    return count;
  };
  const int without = vertices(false);
  const int with = vertices(true);
  EXPECT_GT(with, without); // the wall's four yellow edges
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, UprightSpriteVerticesRecordTheirHeightAboveTheBase) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto verts = geometry_vertices(renderer);
  ASSERT_GE(verts.size(), 4u);
  // A 10 unit tall quad: its top vertices are 10 higher than its bottom ones,
  // and heights are measured from the pivot.
  EXPECT_FLOAT_EQ(verts[0].upright, 251.0f / 255.0f); // a sprite, not a wall
  EXPECT_NEAR(verts[0].height - verts[3].height, 10.0f, 1e-3f);
  EXPECT_NEAR(verts[0].height, verts[1].height, 1e-3f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, SpritesThatDoNotReceiveShadowsAreLitFromEverySide) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  deferred_scene_layer(*gs).for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [](genie::object&, genie::sprite_component& mesh) { mesh["receive_shadows"_key] = false; });

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto verts = geometry_vertices(renderer);
  ASSERT_FALSE(verts.empty());
  for (const auto& v : verts)
    EXPECT_FLOAT_EQ(v.upright, 0.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, LightWithAFloorPivotIsPlacedOnItsFloorPoint) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  float light_y = 0.0f;
  deferred_scene_layer(*gs).for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::object& obj, genie::light_component& l) {
        l["floor_pivot"_key] = std::vector<float>{0.0f, 25.0f};
        light_y = obj.world_transform().ty;
      });

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  captured_lighting_uniforms u = lighting_uniforms(renderer);
  EXPECT_NEAR(u.lights[0].pos_y, light_y + 25.0f, 1e-3f);
  EXPECT_NEAR(u.lights[0].pos_z, 25.0f, 1e-3f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, PostProcessingCostsPassesOnlyForWhatIsUsed) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  genie::camera_component* cam = make_camera_scene(*gs);
  ASSERT_NE(cam, nullptr);
  const std::string plain = write_post_effect(*gs, "plain", R"("source")");
  const std::string depth = write_post_effect(*gs, "uses_depth", R"("depth", "source")");
  const std::string light = write_post_effect(*gs, "uses_light", R"("light", "source")");

  auto render = [&] {
    mock_deferred_renderer renderer;
    std::vector<uint8_t> rgba;
    genie::offscreen_view view;
    view.use_scene_camera = true;
    in_frame([&] { genie::render_scene_offscreen(renderer, *gs, "Cam", 32, view, rgba); });
    return renderer.pass_descs;
  };

  // No slots: exactly the geometry and lighting passes (DESIGN goal 3).
  auto passes = render();
  ASSERT_EQ(passes.size(), 2u);
  EXPECT_EQ(passes[1].target_id, 0u);

  // One effect without optional inputs: + compose, resolve, effect.
  cam->add_effect(plain);
  passes = render();
  ASSERT_EQ(passes.size(), 5u);
  EXPECT_EQ(passes[1].color_count, 1);  // no light output
  EXPECT_NE(passes[1].target_id, 0u);   // the chain's own lit target

  // depth: + the aux pass (2 targets) right after the geometry pass.
  cam->set_effect_enabled(0, false);
  cam->add_effect(depth);
  passes = render();
  ASSERT_EQ(passes.size(), 6u);
  EXPECT_EQ(passes[1].color_count, 2);
  EXPECT_NE(passes[1].target_id, 0u);

  // light: the lighting pass gets a second target, no extra pass.
  cam->set_effect_enabled(1, false);
  cam->add_effect(light);
  passes = render();
  ASSERT_EQ(passes.size(), 5u);
  EXPECT_EQ(passes[1].color_count, 2);
  sa.stop();
}

// ── Sprite surface (spec/42_sprite_surface) ──

namespace {

/// @brief Loads a scene of one 10x10 quad at the origin.
/// @param surface Configures the quad's components before the scene loads.
/// @return false when the scene failed to load.
bool load_one_quad(genie::context& gs, const std::string& scene_file,
    const std::function<void(genie::object&, genie::sprite_component&)>& surface) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 10.0f;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  surface(*obj, *mesh);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Quad"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save(scene_file, gs.resource_dir);
  return gs.scene_manager->load(scene_file, "DeferredTestScene"_key) != nullptr;
}

} // namespace

TEST_F(RenderViewportDeferredTest, AnimatedSpriteDrawsItsFrameWithTheMeshSurface) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  // An atlas with a normal page: animated sprites are lit like any sprite
  // (spec/42_sprite_surface D7).
  {
    auto full = gs->resource_dir / "textures/lit.atlas";
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary | std::ios::trunc);
    out << genie::test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1, "normal": 1, "depth": 0},
      "images": [
        {"name": "hero_walk_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "hero_walk", "frame": 1},
        {"name": "hero_walk_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "hero_walk", "frame": 2}
      ]})");
  }
  write_test_atlas(*gs, "textures/test.atlas", "chair");
  gs->asset_manager->load("textures/lit.atlas", "AtlasAsset"_key);
  gs->asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(*gs, "textures/lit.atlas");
  wait_for_atlas_loaded(*gs, "textures/test.atlas");

  auto render = [&] {
    auto vp = make_deferred_viewport();
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    std::vector<mock_deferred_renderer::draw_record> out;
    for (const auto& draw : renderer.draws)
      if (draw.pass_index == 0)
        out.push_back(draw);
    return out;
  };

  // Reference: a still sprite on an atlas without normals.
  ASSERT_TRUE(load_one_quad(*gs, "still.bin", [](genie::object&, genie::sprite_component& mesh) {
    mesh.set_image("textures/test.atlas#chair");
  }));
  auto still = render();

  ASSERT_TRUE(load_one_quad(*gs, "animated.bin", [&](genie::object& obj, genie::sprite_component& mesh) {
    mesh["color"_key] = std::vector<float>{0.5f, 0.25f, 0.75f, 1.0f};
    mesh["emissive"_key] = 0.6f;
    auto anim = dynamic::instantiate<genie::animated_sprite_component>("genie"_key, "AnimatedSpriteComponent"_key);
    anim->set_image("textures/lit.atlas#hero", *gs->asset_manager);
    (*anim)["animation"_key] = std::string{"walk"};
    obj.set_component("AnimatedSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(anim)});
  }));
  // No frame yet (and no image of its own): nothing to draw.
  EXPECT_TRUE(render().empty());

  auto sc = gs->scene_manager->find("DeferredTestScene"_key);
  ASSERT_NE(sc, nullptr);
  gs->animation_manager->debug_step(*sc, 0.0f);
  auto animated = render();

  ASSERT_EQ(still.size(), 1u);
  ASSERT_EQ(animated.size(), 1u);
  ASSERT_EQ(animated[0].textures.size(), 2u);
  EXPECT_NE(animated[0].textures[1], still[0].textures[1]); // the atlas' normal page, not the flat one
  captured_geometry_vertex v{};
  ASSERT_GE(animated[0].vertex_bytes.size(), sizeof(v));
  std::memcpy(&v, animated[0].vertex_bytes.data(), sizeof(v));
  EXPECT_NEAR(v.r, 0.5f, kPackedStep);
  EXPECT_NEAR(v.g, 0.25f, kPackedStep);
  EXPECT_NEAR(v.emissive, 0.6f, kPackedStep);
  // The first frame's uv rect (left half of the 64 px page).
  EXPECT_LT(v.u, 0.51f);
  sa.stop();
}

// A sprite that names no image is an area in its color (spec/42_sprite_surface
// 3.1); one whose image is not there, or that waits for a video, is not drawn.
TEST_F(RenderViewportDeferredTest, SpriteWithoutAnImageIsAnAreaInItsColor) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  write_test_atlas(*gs, "textures/test.atlas", "chair");
  gs->asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(*gs, "textures/test.atlas");

  auto render = [&] {
    auto vp = make_deferred_viewport();
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    std::vector<mock_deferred_renderer::draw_record> out;
    for (const auto& draw : renderer.draws)
      if (draw.pass_index == 0)
        out.push_back(draw);
    return out;
  };

  ASSERT_TRUE(load_one_quad(*gs, "plain.bin", [](genie::object&, genie::sprite_component& mesh) {
    mesh["color"_key] = std::vector<float>{0.5f, 0.25f, 0.75f, 0.5f};
    mesh["emissive"_key] = 1.0f;
  }));
  const auto plain = render();
  ASSERT_EQ(plain.size(), 1u);
  ASSERT_GE(plain[0].vertex_bytes.size(), 4 * sizeof(captured_geometry_vertex));
  captured_geometry_vertex v[4];
  std::memcpy(v, plain[0].vertex_bytes.data(), sizeof(v));
  EXPECT_NEAR(v[0].r, 0.5f, kPackedStep);
  EXPECT_NEAR(v[0].g, 0.25f, kPackedStep);
  EXPECT_NEAR(v[0].b, 0.75f, kPackedStep);
  EXPECT_NEAR(v[0].a, 0.5f, kPackedStep);
  EXPECT_NEAR(v[0].emissive, 1.0f, kPackedStep);
  EXPECT_LT(v[0].x, v[2].x); // as large as "width" and "height" say

  // The kept sprite follows its image, both ways.
  const auto mesh = [&] {
    genie::sprite_component* found = nullptr;
    auto sc = gs->scene_manager->find("DeferredTestScene"_key);
    sc->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
      lyr.for_each_component<genie::sprite_component>(
          "SpriteComponent"_key, [&](genie::object&, genie::sprite_component& s) { found = &s; });
    });
    return found;
  }();
  ASSERT_NE(mesh, nullptr);
  mesh->set_image("textures/test.atlas#missing");
  EXPECT_TRUE(render().empty());
  mesh->set_image("textures/test.atlas#chair");
  EXPECT_EQ(render().size(), 1u);
  mesh->set_image("");
  EXPECT_EQ(render().size(), 1u);

  ASSERT_TRUE(load_one_quad(*gs, "video.bin", [](genie::object& obj, genie::sprite_component&) {
    obj.set_component("VideoComponent"_key, dynamic::instantiate("genie"_key, "VideoComponent"_key));
  }));
  EXPECT_TRUE(render().empty()); // no frame yet
  sa.stop();
}

// spec/52_visibility 3.6: the lighting pass writes a third target only when
// something reads the sight buffer.
TEST_F(RenderViewportDeferredTest, WithoutSightUsersTheLightingPassWritesNoSightTarget) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(renderer.pass_descs.size(), 2u);
  EXPECT_EQ(renderer.pass_descs[1].color_count, 1);
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 1)
      continue;
    captured_lighting_uniforms u;
    ASSERT_EQ(draw.uniform_bytes.size(), sizeof(u));
    std::memcpy(&u, draw.uniform_bytes.data(), sizeof(u));
    EXPECT_EQ(u.sight.enabled, 0);
    EXPECT_EQ(u.sight.viewer_count, 0);
  }
  sa.stop();
}

// spec/52_visibility 3.5: a hidden sight target is not drawn in the Game view
// and a fading one is drawn translucent.
TEST_F(RenderViewportDeferredTest, UnseenSightTargetsAreSkippedAndFadingOnesTranslucent) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  std::shared_ptr<genie::sight_target_component> target;
  gs->scene_manager->active_scene()->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    lyr.for_each_component<genie::sprite_component>("SpriteComponent"_key, [&](genie::object& obj, auto&) {
      if (target)
        return;
      target = dynamic::instantiate<genie::sight_target_component>("genie"_key, "SightTargetComponent"_key);
      (*target)["hide_when_unseen"_key] = true;
      obj.set_component("SightTargetComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(target)});
    });
  });
  ASSERT_TRUE(target);

  auto vp = make_deferred_viewport();
  (*vp)["game_view"_key] = true; // the Scene view draws everything
  auto draw = [&] {
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    return geometry_vertices(renderer).size();
  };
  const size_t all = draw();
  ASSERT_GE(all, 8u);

  target->state().evaluated = true;
  target->state().alpha = 0.0f;
  EXPECT_EQ(draw(), all - 4);

  target->state().alpha = 0.5f;
  EXPECT_EQ(draw(), all);
  sa.stop();
}

// spec/50_light_occlusion 3.4: a sprite wider than its own occluder (a tree
// over its trunk) is judged at the occluder's x, not column by column.
TEST_F(RenderViewportDeferredTest, ASpriteWiderThanItsOccluderIsJudgedAtTheOccludersX) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  std::shared_ptr<genie::occluder_component> occ;
  gs->scene_manager->active_scene()->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    lyr.for_each_component<genie::sprite_component>("SpriteComponent"_key, [&](genie::object& obj, auto&) {
      if (occ)
        return;
      occ = dynamic::instantiate<genie::occluder_component>("genie"_key, "OccluderComponent"_key);
      (*occ)["source"_key] = "Footprint"_key;
      (*occ)["footprint_width"_key] = 2.0f; // the quad is 10 wide
      obj.set_component("OccluderComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(occ)});
    });
  });
  ASSERT_TRUE(occ);

  auto vp = make_deferred_viewport();
  auto draw = [&] {
    mock_deferred_renderer renderer;
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    return geometry_vertices(renderer);
  };
  auto offsets = [](const std::vector<captured_geometry_vertex>& verts) {
    std::vector<float> out; // column minus judged x, decoded as the shader does
    for (const auto& v : verts)
      if (v.upright > 1.5f)
        out.push_back(((v.upright - 2.0f) * 255.0f - 128.0f) * 2.0f);
    return out;
  };
  std::vector<float> dx = offsets(draw());
  ASSERT_EQ(dx.size(), 4u);
  std::sort(dx.begin(), dx.end());
  EXPECT_NEAR(dx.front(), -5.0f, 1e-3f);
  EXPECT_NEAR(dx.back(), 5.0f, 1e-3f);

  // An occluder as wide as the art keeps per-column judging.
  (*occ)["footprint_width"_key] = 10.0f;
  EXPECT_TRUE(offsets(draw()).empty());
  sa.stop();
}

// ── More lights than the lighting pass takes (spec/66 BUG-3, LGT-1) ─────────

namespace {

/// Adds a Point light at (@p x, @p y) to @p lyr.
void add_light(genie::layer& lyr, const std::string& name, float x, float y, float intensity) {
  auto obj = genie::object::create(name);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["intensity"_key] = intensity;
  (*light)["range"_key] = 20.0f;
  obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  lyr.add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
}

/// Renders DeferredTestScene and returns the lighting pass uniforms.
captured_lighting_uniforms lighting_of(genie::context& gs) {
  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  ImGui::NewFrame();
  ImGui::Begin("TestWindow");
  genie::render_viewport(renderer, *vp, gs);
  ImGui::End();
  ImGui::EndFrame();
  captured_lighting_uniforms u{};
  for (const auto& d : renderer.draws)
    if (d.pass_index == 1 && d.uniform_bytes.size() >= sizeof(u))
      std::memcpy(&u, d.uniform_bytes.data(), sizeof(u));
  return u;
}

genie::layer& first_layer(genie::context& gs) {
  genie::layer* found = nullptr;
  gs.scene_manager->find("DeferredTestScene"_key)->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& lyr) {
    if (!found)
      found = &lyr;
  });
  return *found;
}

} // namespace

TEST_F(RenderViewportDeferredTest, LightsOutOfViewDoNotTakeTheSlotsOfTheOnesInView) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  const auto before = lighting_of(*gs);
  ASSERT_EQ(before.light_count, 1);
  for (int i = 0; i < 100; ++i)
    add_light(first_layer(*gs), "far" + std::to_string(i), 5000.0f + static_cast<float>(i), 5000.0f, 100.0f);
  const auto after = lighting_of(*gs);
  ASSERT_EQ(after.light_count, 1);
  EXPECT_EQ(std::memcmp(&before, &after, sizeof(before)), 0);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, TheStrongestLightsInViewAreKept) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs); // one light of intensity 2.5 and range 123
  for (int i = 0; i < 20; ++i)
    add_light(first_layer(*gs), "near" + std::to_string(i), 0.0f, 0.0f, 100.0f + static_cast<float>(i));
  const auto u = lighting_of(*gs);
  ASSERT_EQ(u.light_count, 16);
  float weakest = 1e9f;
  int added = 0;
  for (int i = 0; i < u.light_count; ++i)
    if (u.lights[i].range == 20.0f) {
      weakest = std::min(weakest, u.lights[i].intensity);
      ++added;
    }
  // Weight is intensity x luminance x covered view area: the 16 strongest of
  // the added ones outweigh the scene's dim light.
  EXPECT_EQ(added, 16);
  EXPECT_FLOAT_EQ(weakest, 104.0f);
  sa.stop();
}

// A thumbnail waits for time without progress, not frames (spec/66 BUG-5).
TEST_F(RenderViewportDeferredTest, AThumbnailIsNotGivenUpAfterManyQuickFrames) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->save("empty.scene", gs->resource_dir); // nothing to draw, as while loading
  gs->thumbnails = std::make_shared<genie::thumbnail_generator>();
  gs->thumbnails->request("empty.scene");
  mock_deferred_renderer renderer;
  for (int frame = 0; frame < 1000; ++frame)
    in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
  EXPECT_TRUE(gs->thumbnails->busy());
  gs->thumbnails->set_stall_limit(std::chrono::seconds{0});
  in_frame([&] { gs->thumbnails->pump(renderer, *gs); });
  EXPECT_FALSE(gs->thumbnails->busy());
  sa.stop();
}

// spec/66 GPU-4: the cheapest form of the lighting shader that can draw it.
TEST(LightingVariant, FollowsTheLightsTheTargetsAndTheDebugView) {
  using genie::viewport::lighting_variant;
  using genie::viewport::lighting_variant_for;
  genie::viewport::gpu_lighting_uniforms u{};
  EXPECT_EQ(lighting_variant_for(u, 1), lighting_variant::Ambient); // no light at all
  u.light_count = 2;
  u.lights[0].light_type = u.lights[1].light_type = 2;
  EXPECT_EQ(lighting_variant_for(u, 1), lighting_variant::Ambient);
  u.lights[1].light_type = 0;
  EXPECT_EQ(lighting_variant_for(u, 1), lighting_variant::Lit);
  EXPECT_EQ(lighting_variant_for(u, 2), lighting_variant::Targets);
  EXPECT_EQ(lighting_variant_for(u, 3), lighting_variant::Targets);
  u.debug_view = 1.0f;
  EXPECT_EQ(lighting_variant_for(u, 1), lighting_variant::Full);
}

// ── Mouse cursor (spec/12_input "Mouse cursors") ─────────────────────────────

TEST_F(RenderViewportDeferredTest, GameCursorShowsOnlyOverARunningGameView) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs, 0.0f, 0.4f), nullptr);
  gs->cursor_manager->set_mode(genie::cursor_mode::none); // the one state that needs no asset
  auto asks = [&](bool game_view, genie::context::simulation_state state, ImVec2 mouse) {
    gs->simulation.store(static_cast<int32_t>(state));
    auto vp = make_deferred_viewport(200, 200);
    (*vp)["game_view"_key] = game_view;
    mock_deferred_renderer renderer;
    ImGui::GetIO().AddMousePosEvent(mouse.x, mouse.y);
    // ImGui hides a new window while it measures it, then knows the hovered one a frame later.
    for (int i = 0; i < 4; ++i) {
      renderer.cursors.clear();
      in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    }
    return renderer.cursors.size();
  };
  using state = genie::context::simulation_state;
  const ImVec2 inside{120.0f, 120.0f}, outside{-10.0f, -10.0f};
  EXPECT_EQ(asks(true, state::running, inside), 1u);
  EXPECT_EQ(asks(true, state::running, outside), 0u);
  EXPECT_EQ(asks(true, state::stopped, inside), 0u);
  EXPECT_EQ(asks(false, state::running, inside), 0u);
  sa.stop();
}

namespace {

/// @brief Makes an 8 x 4 cursor that points with its pixel (2, 1) the game's.
void show_sprite_cursor(genie::context& gs) {
  genie::baked::cursor_data data;
  data.width = 8;
  data.height = 4;
  data.hotspot_x = 2;
  data.hotspot_y = 1;
  data.frames = {std::string(8 * 4 * 4, '\x7f')};
  std::string error;
  ASSERT_TRUE(genie::baked::write_file(
      gs.resource_dir / "hand.cursor", genie::baked::encode_cursor(data), error))
      << error;
  gs.asset_manager->load_sync("hand.cursor", "CursorAsset"_key);
  gs.cursor_manager->set_cursor("hand.cursor");
  gs.cursor_manager->set_mode(genie::cursor_mode::sprite);
}

/// @brief Where a frame drew the cursor.
struct drawn_cursor {
  bool drawn = false;
  int pass = 0;            ///< 0: with the scene, before its effects.
  bool last = false;       ///< Nothing of its pass is over it.
  genie::rect area;        ///< Render pixels from the view's top left.
  float emissive = 0.0f;
};

drawn_cursor cursor_of(const mock_deferred_renderer& renderer, float width, float height) {
  // The only dynamic texture of these scenes.
  const ImTextureID texture{0x60000001u};
  drawn_cursor out;
  for (const auto& draw : renderer.draws) {
    if (out.drawn && draw.pass_index == out.pass)
      out.last = false;
    if (out.drawn || draw.textures.empty() || draw.textures[0] != texture || draw.vertex_count != 4)
      continue;
    genie::test::captured_geometry_vertex v[4];
    std::memcpy(v, draw.vertex_bytes.data(), sizeof(v));
    const auto pixel = [&](float x, float y) {
      return genie::vec2{(x + 1.0f) * 0.5f * width, (y + 1.0f) * 0.5f * height};
    };
    out = {true, draw.pass_index, true, {pixel(v[0].x, v[0].y), pixel(v[2].x, v[2].y)}, v[0].emissive};
  }
  return out;
}

} // namespace

TEST_F(RenderViewportDeferredTest, ASpriteCursorIsDrawnOverTheSceneBeforeItsEffects) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(build_particle_scene(*gs), nullptr);
  show_sprite_cursor(*gs);
  gs->simulation.store(static_cast<int32_t>(genie::context::simulation_state::running));
  auto vp = make_deferred_viewport(200, 200);
  (*vp)["game_view"_key] = true;
  mock_deferred_renderer renderer;
  ImVec2 origin;
  ImGui::GetIO().AddMousePosEvent(120.0f, 130.0f);
  for (int i = 0; i < 4; ++i) {
    renderer.draws.clear();
    renderer.pass_descs.clear();
    renderer.cursors.clear();
    in_frame([&] {
      origin = ImGui::GetCursorScreenPos();
      genie::render_viewport(renderer, *vp, *gs);
    });
  }
  const drawn_cursor cursor = cursor_of(renderer, 200.0f, 200.0f);
  ASSERT_TRUE(cursor.drawn);
  EXPECT_EQ(cursor.pass, 0);
  EXPECT_TRUE(cursor.last);
  EXPECT_FLOAT_EQ(cursor.emissive, 1.0f); // not lit
  EXPECT_NEAR(cursor.area.min.x, 120.0f - origin.x - 2.0f, 0.01f);
  EXPECT_NEAR(cursor.area.min.y, 130.0f - origin.y - 1.0f, 0.01f);
  EXPECT_NEAR(cursor.area.max.x - cursor.area.min.x, 8.0f, 0.01f);
  EXPECT_NEAR(cursor.area.max.y - cursor.area.min.y, 4.0f, 0.01f);
  EXPECT_EQ(renderer.dynamic_texture_updates, 1); // uploaded once
  ASSERT_EQ(renderer.cursors.size(), 1u);
  EXPECT_TRUE(renderer.cursors[0].in_picture()); // the window hides its own

  // A finger points without one.
  renderer.draws.clear();
  renderer.cursors.clear();
  ImGui::GetIO().AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
  ImGui::GetIO().AddMousePosEvent(121.0f, 130.0f);
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  EXPECT_FALSE(cursor_of(renderer, 200.0f, 200.0f).drawn);
  sa.stop();
}

// Layers drawn after post-processing cover the picture and what is in it.
TEST_F(RenderViewportDeferredTest, ASpriteCursorIsNeverBehindTheHud) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  auto scene = gs->scene_manager->find("DeferredTestScene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  add_perspective_camera(*lyr, 0.0f);
  scene->add_layer("Cameras"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  scene->for_each_component<genie::camera_component>("CameraComponent"_key,
      [&](genie::layer&, genie::object&, genie::camera_component& c) { c["exposure"_key] = 0.5f; }); // needs a chain
  auto hud = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*hud)["screen_space"_key] = true;
  (*hud)["after_post_processing"_key] = true;
  auto panel = genie::object::create("Panel");
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 10.0f;
  (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
  panel->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  panel->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  hud->add_object("Panel"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(panel)});
  scene->add_layer("Hud"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hud)});
  show_sprite_cursor(*gs);
  gs->simulation.store(static_cast<int32_t>(genie::context::simulation_state::running));

  auto vp = make_deferred_viewport(200, 200);
  (*vp)["game_view"_key] = true;
  mock_deferred_renderer renderer;
  auto pass_at = [&](float x, float y) {
    for (int i = 0; i < 4; ++i) {
      renderer.draws.clear();
      renderer.pass_descs.clear();
      in_frame([&] {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::GetIO().AddMousePosEvent(origin.x + x, origin.y + y); // for the next frame
        genie::render_viewport(renderer, *vp, *gs);
      });
    }
    const drawn_cursor cursor = cursor_of(renderer, 200.0f, 200.0f);
    EXPECT_TRUE(cursor.drawn);
    EXPECT_TRUE(cursor.last);
    return cursor.pass;
  };
  EXPECT_EQ(pass_at(20.0f, 20.0f), 0);  // over the scene
  EXPECT_GT(pass_at(100.0f, 100.0f), 0); // over the panel, in the middle
  sa.stop();
}
