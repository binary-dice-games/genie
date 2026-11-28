// MIT License © 2026 Binary Dice Games
//
// Deferred rendering path tests (spec/07_rendering/DESIGN.md's "Deferred
// pipeline" section). Kept in a separate file with its own mock renderer
// (mock_deferred_renderer), not an extension of test_genie_ui_renderer.cpp's
// mock_scene_renderer -- the two render paths' test doubles are deliberately
// decoupled so the existing forward suite needs zero changes.
//
// Only built when GENIE_ENABLE_SDL3_GPU is ON (src/imgui/tests/CMakeLists.txt):
// without it, render_viewport_deferred() compiles to the same reserve-space
// no-op every unsupported renderer already falls back to, so there is
// nothing deferred-specific to assert.
#include <gtest/gtest.h>

#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"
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

// Mirrors genie_ui_renderer.cpp's anonymous-namespace `geometry_vertex`
// layout byte-for-byte (not shared -- that struct is private to its
// translation unit) so a captured draw's raw vertex bytes can be decoded.
// Keep in sync if the production layout changes.
struct captured_geometry_vertex {
  float x, y;
  float u, v, depth;
  float emissive;
  float depth_bias, depth_scale; // spec/27_sprite_sorting: depth-test mapping
  /// @brief The depth-test value for a zero depth-texture offset.
  float test_depth() const { return depth_bias + depth_scale * std::clamp(depth, 0.0f, 1.0f); }
};

// Mirrors genie_ui_renderer.cpp's `gpu_light_uniform`/`gpu_lighting_uniforms`
// layout byte-for-byte. Keep in sync if the production layout changes.
struct captured_light {
  float pos_x, pos_y, pos_z, _pad0;
  float dir_x, dir_y, _pad1, _pad2;
  float color_r, color_g, color_b, intensity;
  float range;
  int32_t light_type;
  float _pad3[2];
};
struct captured_lighting_uniforms {
  float camera_x, camera_y, camera_zoom, _pad0;
  float viewport_width, viewport_height, _pad1, _pad2;
  int32_t light_count;
  int32_t _pad2b[3];
  captured_light lights[16];
};

// Captures every begin_gpu_pass()/draw_gpu() call instead of requiring a
// real GPU backend, mirroring test_genie_ui_renderer.cpp's mock_scene_renderer
// for the forward path.
class mock_deferred_renderer : public wish::imgui_renderer, public genie::deferred_capable_renderer {
 public:
  struct draw_record {
    int pass_index;
    genie::gpu_pipeline_id pipeline;
    std::vector<uint8_t> vertex_bytes;
    int vertex_count;
    std::vector<uint16_t> indices;
    std::vector<ImTextureID> textures;
    std::vector<uint8_t> uniform_bytes;
  };

  genie::gpu_target_group begin_gpu_pass(const genie::gpu_pass_desc& desc) override {
    pass_descs.push_back(desc);
    current_pass_ = static_cast<int>(pass_descs.size()) - 1;
    return reinterpret_cast<genie::gpu_target_group>(
        static_cast<uintptr_t>(pass_descs.size())); // 1-based, never null
  }

  void end_gpu_pass() override { current_pass_ = -1; }

  genie::gpu_pipeline_id create_gpu_pipeline(const genie::gpu_pipeline_desc& desc) override {
    std::string key;
    key.append(desc.vertex_shader.bytecode.begin(), desc.vertex_shader.bytecode.end());
    key.push_back('|');
    key.append(desc.fragment_shader.bytecode.begin(), desc.fragment_shader.bytecode.end());
    key += "|" + std::to_string(desc.vertex_stride) + "|" + std::to_string(desc.color_target_count);

    auto it = pipeline_ids_by_key.find(key);
    if (it != pipeline_ids_by_key.end())
      return it->second;

    auto id = reinterpret_cast<genie::gpu_pipeline_id>(static_cast<uintptr_t>(++next_pipeline_id));
    pipeline_ids_by_key[key] = id;
    pipeline_descs_by_id[id] = desc;
    return id;
  }

  void draw_gpu(genie::gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count,
      const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures,
      const void* uniform_data, size_t uniform_bytes) override {
    draw_record rec;
    rec.pass_index = current_pass_;
    rec.pipeline = pipeline;
    rec.vertex_count = vertex_count;
    auto stride_it = pipeline_descs_by_id.find(pipeline);
    ASSERT_NE(stride_it, pipeline_descs_by_id.end());
    size_t stride = stride_it->second.vertex_stride;
    auto* bytes = static_cast<const uint8_t*>(vertex_data);
    rec.vertex_bytes.assign(bytes, bytes + stride * static_cast<size_t>(vertex_count));
    rec.indices.assign(indices, indices + index_count);
    rec.textures = textures;
    if (uniform_data && uniform_bytes > 0) {
      auto* ubytes = static_cast<const uint8_t*>(uniform_data);
      rec.uniform_bytes.assign(ubytes, ubytes + uniform_bytes);
    }
    draws.push_back(std::move(rec));
  }

  ImTextureID gpu_target_texture(genie::gpu_target_group targets, int color_index) override {
    return ImTextureID{(reinterpret_cast<uintptr_t>(targets) << 8) | static_cast<uintptr_t>(color_index)};
  }

  ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override {
    uint32_t key = (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
    auto it = solid_textures.find(key);
    if (it != solid_textures.end())
      return it->second;
    ImTextureID id{0x50000000u + key};
    solid_textures[key] = id;
    return id;
  }

  ImTextureID get_or_load_texture(const std::string& src, const std::filesystem::path&,
      const std::unordered_map<std::string, uint32_t>*) override {
    auto it = texture_ids.find(src);
    if (it != texture_ids.end())
      return it->second;
    ImTextureID id{next_texture_id++};
    texture_ids[src] = id;
    return id;
  }

  // video_component's GPU texture primitive (spec/16_video/DESIGN.md's
  // "Renderer integration" section) -- these tests don't exercise
  // VideoComponent, but deferred_capable_renderer is pure-virtual, so this mock
  // must implement every method regardless. A trivial fake handle/id (never
  // touching a real GPU) is enough, mirroring create_solid_texture()'s
  // identical fake-id approach just above.
  genie::gpu_dynamic_texture create_dynamic_texture(int width, int height) override {
    auto handle = reinterpret_cast<genie::gpu_dynamic_texture>(static_cast<uintptr_t>(++next_dynamic_texture_id_));
    dynamic_texture_dims[handle] = {width, height};
    return handle;
  }
  void update_dynamic_texture(genie::gpu_dynamic_texture tex, const uint8_t*) override {
    ASSERT_TRUE(dynamic_texture_dims.count(tex));
  }
  ImTextureID dynamic_texture_handle(genie::gpu_dynamic_texture tex) override {
    return ImTextureID{0x60000000u + static_cast<uint32_t>(reinterpret_cast<uintptr_t>(tex))};
  }
  void destroy_dynamic_texture(genie::gpu_dynamic_texture tex) override { dynamic_texture_dims.erase(tex); }

  // Real, already-`Build()`'d font from the test's own ImGui context --
  // same role as mock_scene_renderer's identical override in
  // test_genie_ui_renderer.cpp, so render_text_overlay()'s AddText() call
  // produces real glyph vertices under the deferred path too.
  ImFont* get_or_load_font(const std::string&, float) override {
    auto& fonts = ImGui::GetIO().Fonts->Fonts;
    return fonts.empty() ? nullptr : fonts[0];
  }

  // Not overridden by the rest of this mock (deferred rendering never calls
  // these), but needed for the parity test below, which exercises the SAME
  // renderer instance under render_mode: Forward too -- mirrors
  // mock_scene_renderer's implementation exactly; the offscreen target
  // itself is discarded (flush_draw_list() is a no-op) since these tests
  // only care that the shared text overlay pass ran, not mesh-quad output.
  ImTextureID begin_render_target(int w, int h) override {
    (void)w;
    (void)h;
    return ImTextureID{0xBEEF};
  }
  void end_render_target() override {}
  void flush_draw_list(ImDrawList&, int, int) override {}

  std::vector<genie::gpu_pass_desc> pass_descs;
  std::vector<draw_record> draws;
  std::unordered_map<std::string, ImTextureID> texture_ids;
  uint64_t next_texture_id = 1;

 private:
  int current_pass_ = -1;
  std::unordered_map<std::string, genie::gpu_pipeline_id> pipeline_ids_by_key;
  std::unordered_map<genie::gpu_pipeline_id, genie::gpu_pipeline_desc> pipeline_descs_by_id;
  uint64_t next_pipeline_id = 0;
  std::unordered_map<uint32_t, ImTextureID> solid_textures;
  std::unordered_map<genie::gpu_dynamic_texture, std::pair<int, int>> dynamic_texture_dims;
  uint64_t next_dynamic_texture_id_ = 0;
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
  std::ofstream out(full, std::ios::trunc);
  out << "{\"page_size\": 64, \"filter\": \"" << filter << "\", \"channels\": {\"albedo\": 1, \"normal\": 0, \"depth\": 0}, "
         "\"images\": [{\"name\": \""
      << image_name << "\", \"page\": 0, \"x\": 0, \"y\": 0, \"w\": 64, \"h\": 64}]}";
  return rel_path;
}

// Polls until asset_manager->find(path, "AtlasAsset"_key) settles out of
// "loading" -- atlas_asset::load_contents() runs for real on the background
// worker (unlike GPU texture resolution, which mock_deferred_renderer
// bypasses entirely), so callers must wait for it before
// material_asset::resolved_atlas() can find a populated atlas_asset.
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
// geometry pass carries each quad's own base depth -- plus one light-only
// object (no mesh) at a known position/color/intensity/range.
void build_test_scene(genie::context& gs, const std::string& atlas_filter = "linear") {
  write_test_atlas(gs, "textures/test.atlas", "chair", atlas_filter);

  auto mat = std::dynamic_pointer_cast<genie::material_asset>(
      gs.asset_manager->load("materials/test.mat", "MaterialAsset"_key));
  ASSERT_NE(mat, nullptr);
  mat->set_image("textures/test.atlas#chair", *gs.asset_manager);
  wait_for_atlas_loaded(gs, "textures/test.atlas");

  auto make_quad = [](float depth) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    (*pose)["depth"_key] = depth;
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    auto matc = dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
    matc->set_material_name("materials/test.mat");
    obj->set_component("MaterialComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(matc)});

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

// Builds a scene (spec/07_rendering/DESIGN.md's "Material shaders" section)
// with two objects sharing the same mesh/texture: "Plain" has no shader (the
// existing fixed-pipeline path), and "Shaded" references a shader_asset
// declaring one Custom-usage scalar param ("rim", set to a known non-default
// value) and one Custom-usage texture ("mask", pointed at the same texture
// "Plain" uses) -- so a test can assert both objects' geometry-pass draws in
// one render_viewport() call and compare them directly.
void build_shader_test_scene(genie::context& gs) {
  // Still a real texture_asset (not an atlas reference): shader-declared
  // custom texture slots ("mask" below) are out of scope for the atlas
  // refactor and keep referencing plain texture_asset dynamic_ptrs, exactly
  // as before (spec/07_rendering/DESIGN.md's "Material shaders" section).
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
    std::ofstream manifest(shader_dir / "toon.json");
    manifest << R"({
      "fragment_spv": "toon.spv",
      "params": [{"name": "rim", "component_count": 1, "default_value": [1], "usage": "Custom"}],
      "textures": [{"name": "mask"}]
    })";
  }
  auto shader = std::dynamic_pointer_cast<genie::shader_asset>(
      gs.asset_manager->load("shaders/toon.json", "ShaderAsset"_key));
  ASSERT_NE(shader, nullptr);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while ((*shader)["state"_key].as<bison::key_t>().id == "loading"_key.id &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ((*shader)["state"_key].as<bison::key_t>().id, "loaded"_key.id);

  auto plain_mat = std::dynamic_pointer_cast<genie::material_asset>(
      gs.asset_manager->load("materials/plain.mat", "MaterialAsset"_key));
  ASSERT_NE(plain_mat, nullptr);
  plain_mat->set_image("textures/test.atlas#chair", *gs.asset_manager);

  auto shaded_mat = std::dynamic_pointer_cast<genie::material_asset>(
      gs.asset_manager->load("materials/shaded.mat", "MaterialAsset"_key));
  ASSERT_NE(shaded_mat, nullptr);
  shaded_mat->set_image("textures/test.atlas#chair", *gs.asset_manager);
  wait_for_atlas_loaded(gs, "textures/test.atlas");
  shaded_mat->set_shader_name("shaders/toon.json", *gs.asset_manager);
  ASSERT_NE(shaded_mat->resolved_shader(*gs.asset_manager), nullptr);
  auto* textures_obj = (*shaded_mat)["shader_textures"_key].as<dynamic_ptr>().get();
  ASSERT_NE(textures_obj, nullptr);
  (*textures_obj)["mask"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(tex)};
  auto* params_obj = (*shaded_mat)["shader_params"_key].as<dynamic_ptr>().get();
  ASSERT_NE(params_obj, nullptr);
  (*params_obj)["rim"_key] = std::vector<float>{7.5f};

  auto make_object = [](const std::string& material_name) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    auto matc = dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
    matc->set_material_name(material_name);
    obj->set_component("MaterialComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(matc)});
    return obj;
  };

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Plain"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object("materials/plain.mat"))});
  lyr->add_object("Shaded"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object("materials/shaded.mat"))});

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
  (*vp)["render_mode"_key] = "Deferred"_key;
  return vp;
}

// Mirrors test_genie_ui_renderer.cpp's build_text_test_scene() -- a single
// TextComponent object referencing a FontAsset, saved/reloaded as
// "TextScene". Used by the forward/deferred parity test below.
void build_text_test_scene(genie::context& gs) {
  gs.asset_manager->load("fonts/test.ttf", "FontAsset"_key);

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 40.0f;
  (*text)["height"_key] = 20.0f;
  (*text)["text"_key] = std::string{"Hello"};
  text->set_font_name("fonts/test.ttf");
  obj->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Label"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("text_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("text_scene.bin", "TextScene"_key), nullptr);
}

std::shared_ptr<wish::ui_element> make_text_viewport(bison::key_t render_mode) {
  auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  (*vp)["width"_key] = int32_t{200};
  (*vp)["height"_key] = int32_t{200};
  (*vp)["scene"_key] = std::string{"TextScene"};
  (*vp)["render_mode"_key] = render_mode;
  return vp;
}

} // namespace

// ── Pass sequencing ───────────────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, GeometryPassUsesThreeColorTargetsPlusDepthThenLightingUsesOne) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(renderer.pass_descs.size(), 2u);
  EXPECT_EQ(renderer.pass_descs[0].color_count, 3);
  EXPECT_TRUE(renderer.pass_descs[0].depth_stencil);
  EXPECT_EQ(renderer.pass_descs[1].color_count, 1);
  EXPECT_FALSE(renderer.pass_descs[1].depth_stencil);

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

TEST_F(RenderViewportDeferredTest, DebugViewNormalBufferCompositesGeometryPassNormalChannel) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::normal_buffer);
  ImTextureID expected_normal =
      renderer.gpu_target_texture(reinterpret_cast<genie::gpu_target_group>(uintptr_t{1}), 1);
  // See DebugViewNormalCompositesTheLightingPassResult above for why this
  // check runs inside in_frame() rather than after it.
  bool composited_normal = false;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    composited_normal = window_draw_list_references_texture(expected_normal);
  });

  EXPECT_TRUE(composited_normal);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, DebugViewDepthBufferCompositesGeometryPassDepthChannel) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  gs->editor_manager->set_debug_view(genie::viewport_debug_view::depth_buffer);
  ImTextureID expected_depth = renderer.gpu_target_texture(reinterpret_cast<genie::gpu_target_group>(uintptr_t{1}), 2);
  // See DebugViewNormalCompositesTheLightingPassResult above for why this
  // check runs inside in_frame() rather than after it.
  bool composited_depth = false;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    composited_depth = window_draw_list_references_texture(expected_depth);
  });

  EXPECT_TRUE(composited_depth);

  sa.stop();
}

// ── Geometry pass depth ───────────────────────────────────────────────────────

TEST_F(RenderViewportDeferredTest, GeometryPassVertexDepthMatchesPoseComponentDepth) {
  // This asserts the CPU-side half of the deferred pipeline's
  // overlap-resolution mechanism: each quad's vertex data carries its own
  // pose_component depth as the geometry shader's "base depth" input. The other
  // half -- adding the depth_texture-sampled per-pixel offset and the resulting
  // hardware depth test -- executes inside the real fragment shader, which this
  // CPU-only mock cannot run; that half is verified by a manual `--renderer
  // sdl3_gpu` run instead (spec/07_rendering/DESIGN.md's "Geometry pass"
  // section).
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  // Both quads share the same fixed pipeline + atlas page textures, so the
  // batching change (spec/07_rendering/DESIGN.md's "Draw-call batching"
  // section) now accumulates them into one geometry_batch and submits a single
  // draw_gpu() call carrying both quads' 8 vertices, rather than one call of 4
  // vertices each -- extract every vertex from every geometry-pass draw instead
  // of assuming exactly 4 per draw.
  std::vector<float> depths;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index != 0)
      continue; // geometry pass only
    ASSERT_EQ(draw.vertex_bytes.size() % sizeof(captured_geometry_vertex), 0u);
    size_t count = draw.vertex_bytes.size() / sizeof(captured_geometry_vertex);
    std::vector<captured_geometry_vertex> verts(count);
    std::memcpy(verts.data(), draw.vertex_bytes.data(), draw.vertex_bytes.size());
    for (const auto& v : verts)
      depths.push_back(v.depth);
  }

  // Two quads, 4 identical-depth vertices each -> depths {1,1,1,1,5,5,5,5} in
  // some order.
  ASSERT_EQ(depths.size(), 8u);
  int near_count = 0, far_count = 0;
  for (float d : depths) {
    if (std::abs(d - 1.0f) < 0.01f)
      ++near_count;
    else if (std::abs(d - 5.0f) < 0.01f)
      ++far_count;
  }
  EXPECT_EQ(near_count, 4);
  EXPECT_EQ(far_count, 4);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, GeometryPassBatchesQuadsSharingPipelineAndTexturesIntoOneDrawCall) {
  // The whole point of the batching change (spec/07_rendering/DESIGN.md's
  // "Draw-call batching" section): build_test_scene()'s "Near" and "Far" quads
  // share the same fixed pipeline and the same atlas page textures (both
  // reference "textures/test.atlas#chair"), so they must collapse into a single
  // draw_gpu() call instead of one each.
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

  sa.stop();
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

TEST(DeferredCapableRendererFilter, SetAndResetTextureFilter) {
  struct filter_only : genie::deferred_capable_renderer {
    genie::gpu_target_group begin_gpu_pass(const genie::gpu_pass_desc&) override { return nullptr; }
    void end_gpu_pass() override {}
    genie::gpu_pipeline_id create_gpu_pipeline(const genie::gpu_pipeline_desc&) override { return nullptr; }
    void draw_gpu(genie::gpu_pipeline_id, const void*, int, const uint16_t*, int, const std::vector<ImTextureID>&,
        const void*, size_t) override {}
    ImTextureID gpu_target_texture(genie::gpu_target_group, int) override { return ImTextureID{}; }
    ImTextureID create_solid_texture(uint8_t, uint8_t, uint8_t, uint8_t) override { return ImTextureID{}; }
    genie::gpu_dynamic_texture create_dynamic_texture(int, int) override { return nullptr; }
    void update_dynamic_texture(genie::gpu_dynamic_texture, const uint8_t*) override {}
    ImTextureID dynamic_texture_handle(genie::gpu_dynamic_texture) override { return ImTextureID{}; }
    void destroy_dynamic_texture(genie::gpu_dynamic_texture) override {}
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

/// Renders build_test_scene() after @p tweak edits its one LightComponent;
/// returns the lighting pass's decoded uniforms.
captured_lighting_uniforms render_with_light(
    genie::context& gs, const std::function<void(genie::light_component&)>& tweak) {
  build_test_scene(gs);
  auto sc = gs.scene_manager->find("DeferredTestScene"_key);
  EXPECT_NE(sc, nullptr);
  sc->for_each_component<genie::light_component>(
      "LightComponent"_key, [&](genie::layer&, genie::object&, genie::light_component& l) { tweak(l); });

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

TEST_F(RenderViewportDeferredTest, MaterialEmissiveReachesEveryGeometryVertex) {
  for (float emissive : {0.0f, 0.75f}) {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    genie::context* gs = sa.ctx;
    build_test_scene(*gs);
    auto mat = gs->asset_manager->find("materials/test.mat", "MaterialAsset"_key);
    ASSERT_NE(mat, nullptr);
    (*mat)["emissive"_key] = emissive;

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
        EXPECT_FLOAT_EQ(v.emissive, emissive);
        ++checked;
      }
    }
    EXPECT_GT(checked, 0u);
    sa.stop();
  }
}

// ── Per-material shader binding (spec/07_rendering/DESIGN.md) ───────────────

TEST_F(RenderViewportDeferredTest, MaterialWithCustomShaderAppendsCustomTextureAfterFixedThree) {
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
    if (draw.textures.size() == 3)
      plain_draw = &draw;
    else
      shaded_draw = &draw;
  }
  ASSERT_EQ(geometry_draw_count, 2);
  ASSERT_NE(plain_draw, nullptr);
  ASSERT_NE(shaded_draw, nullptr);

  // "Plain" (no shader): the fixed pipeline/3-texture/no-uniform path,
  // completely unaffected by this feature.
  EXPECT_EQ(plain_draw->textures.size(), 3u);
  EXPECT_TRUE(plain_draw->uniform_bytes.empty());

  // "Shaded": fixed albedo/normal/depth first (bindings 0-2, same as
  // "Plain"'s), then the shader's one declared Custom texture ("mask")
  // appended at binding 3 -- never reordered (shader_texture_desc's doc
  // comment). "mask" is a plain texture_asset (shader-declared custom
  // texture slots are out of scope for the atlas refactor,
  // spec/07_rendering/DESIGN.md's "Draw-call batching" section), a genuinely
  // different resolved texture than the atlas page "Plain"/"Shaded" share as
  // their fixed albedo -- so it's asserted as present-and-distinct here, not
  // equal to the albedo id the way both once coincidentally were.
  ASSERT_EQ(shaded_draw->textures.size(), 4u);
  EXPECT_EQ(shaded_draw->textures[0], plain_draw->textures[0]); // same atlas page as albedo
  EXPECT_NE(shaded_draw->textures[3], shaded_draw->textures[0]); // "mask" is its own distinct texture

  // A different (real, content-hashed) pipeline than the shared built-in one.
  EXPECT_NE(shaded_draw->pipeline, plain_draw->pipeline);

  sa.stop();
}

TEST_F(RenderViewportDeferredTest, MaterialWithCustomShaderPacksCustomParamValueIntoUniformBytes) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_shader_test_scene(*gs);

  auto vp = make_deferred_viewport(200, 200, "ShaderTestScene");
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  const mock_deferred_renderer::draw_record* shaded_draw = nullptr;
  for (const auto& draw : renderer.draws) {
    if (draw.pass_index == 0 && draw.textures.size() == 4)
      shaded_draw = &draw;
  }
  ASSERT_NE(shaded_draw, nullptr);

  // One declared float param ("rim") -> std140-packs to a single 4-byte
  // float at offset 0, holding the material-authored value (7.5, set by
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

TEST_F(RenderViewportDeferredTest, ForwardModeIgnoresDeferredCapabilityEvenIfRendererHasIt) {
  // A backend capable of deferred rendering must still behave exactly like
  // any other renderer when render_viewport_forward() is called directly
  // (e.g. a Forward-mode Viewport pointed at sdl3_gpu_renderer) -- it must
  // never touch the gpu_* interface.
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_deferred_viewport();
  (*vp)["render_mode"_key] = "Forward"_key;
  mock_deferred_renderer renderer; // begin_render_target()/flush_draw_list() not overridden -> base no-ops

  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));
  EXPECT_TRUE(renderer.pass_descs.empty());
  EXPECT_TRUE(renderer.draws.empty());

  sa.stop();
}

// ── Text overlay parity (spec/01_core_architecture/DESIGN.md) ───────────────

// The structural proof that text rendering is NOT forward-only: the exact
// same scene, rendered through the exact same renderer instance, produces
// a text draw under both render_mode values -- because both dispatch paths
// call the one shared render_text_overlay() implementation, not two
// separately-maintained ones that could drift out of sync.
TEST_F(RenderViewportDeferredTest, TextOverlayRendersUnderBothForwardAndDeferredRenderMode) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);

  mock_deferred_renderer renderer;

  int vtx_before = 0, vtx_forward = 0, vtx_deferred = 0;

  // Both paths' composite (ImGui::ImageWithBg()) always adds exactly one
  // quad (4 vertices) to the window draw list on its own, regardless of
  // text -- assert strictly more than that baseline so this proves the
  // text glyphs themselves drew under both modes, not just each composite.
  auto vp_forward = make_text_viewport("Forward"_key);
  in_frame([&] {
    vtx_before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp_forward, *gs);
    vtx_forward = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });
  EXPECT_GT(vtx_forward - vtx_before, 4);

  auto vp_deferred = make_text_viewport("Deferred"_key);
  in_frame([&] {
    vtx_before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp_deferred, *gs);
    vtx_deferred = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });
  EXPECT_GT(vtx_deferred - vtx_before, 4);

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
  auto verts = geometry_vertices(renderer);
  ASSERT_EQ(verts.size(), 8u);
  for (const auto& v : verts) {
    EXPECT_NEAR(std::abs(v.x), 0.025f, 1e-4f);
    EXPECT_NEAR(std::abs(v.y), 0.025f, 1e-4f);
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

// ── Per-layer depth slices and rank depth (spec/27_sprite_sorting step 7) ────

namespace {

/// @brief A 10x10 textured quad at (0, @p y) with pose depth @p depth.
std::shared_ptr<genie::object> make_sorting_quad(float y, float depth) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(0.0f, y);
  (*pose)["depth"_key] = depth;
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
  (*mesh)["width"_key] = 10.0f;
  (*mesh)["height"_key] = 10.0f;
  obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto matc = dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
  matc->set_material_name("materials/test.mat");
  obj->set_component("MaterialComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(matc)});
  return obj;
}

void prepare_sorting_material(genie::context& gs) {
  write_test_atlas(gs, "textures/test.atlas", "chair", "linear");
  auto mat = std::dynamic_pointer_cast<genie::material_asset>(
      gs.asset_manager->load("materials/test.mat", "MaterialAsset"_key));
  ASSERT_NE(mat, nullptr);
  mat->set_image("textures/test.atlas#chair", *gs.asset_manager);
  wait_for_atlas_loaded(gs, "textures/test.atlas");
}

const captured_geometry_vertex* vertex_with_depth(const std::vector<captured_geometry_vertex>& verts, float depth) {
  for (const auto& v : verts)
    if (std::abs(v.depth - depth) < 1e-4f)
      return &v;
  return nullptr;
}

} // namespace

TEST_F(RenderViewportDeferredTest, BackLayerWithSmallerDepthStaysBehind) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  prepare_sorting_material(*gs);
  // The back layer's quad has the *smaller* pose depth; before depth slices
  // it would have won the depth test over the front layer's quad.
  auto back = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*back)["order"_key] = int32_t{0};
  back->add_object("Back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(0.0f, 0.1f))});
  auto front = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*front)["order"_key] = int32_t{1};
  front->add_object("Front"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(0.0f, 0.9f))});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("BackLayer"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(back)});
  sc->add_layer("FrontLayer"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(front)});
  sc->save("slices.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("slices.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto verts = geometry_vertices(renderer);
  const auto* back_v = vertex_with_depth(verts, 0.1f);
  const auto* front_v = vertex_with_depth(verts, 0.9f);
  ASSERT_NE(back_v, nullptr);
  ASSERT_NE(front_v, nullptr);
  EXPECT_GT(back_v->test_depth(), front_v->test_depth());
  // The unmapped depth (what lighting reads) is untouched.
  EXPECT_FLOAT_EQ(back_v->depth, 0.1f);
  EXPECT_GT(back_v->depth_scale, 0.0f);
  sa.stop();
}

TEST_F(RenderViewportDeferredTest, SortedLayerVerticesCarryRankDepth) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  prepare_sorting_material(*gs);
  // YSort: "Low" (y = 4) is in front of "High" (y = -4) although its pose
  // depth says the opposite -- the same order Forward draws them in
  // (RenderViewportTest.YSortLayerDrawsLowerSpriteLast).
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  lyr->add_object("Low"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(4.0f, 0.9f))});
  lyr->add_object("High"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_sorting_quad(-4.0f, 0.1f))});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("ranks.bin", gs->resource_dir);
  ASSERT_NE(gs->scene_manager->load("ranks.bin", "DeferredTestScene"_key), nullptr);

  auto vp = make_deferred_viewport();
  mock_deferred_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto verts = geometry_vertices(renderer);
  const auto* low = vertex_with_depth(verts, 0.9f);
  const auto* high = vertex_with_depth(verts, 0.1f);
  ASSERT_NE(low, nullptr);
  ASSERT_NE(high, nullptr);
  EXPECT_FLOAT_EQ(low->depth_scale, 0.0f); // flat rank depth
  EXPECT_FLOAT_EQ(high->depth_scale, 0.0f);
  EXPECT_LT(low->test_depth(), high->test_depth());
  EXPECT_GT(low->test_depth(), 0.0f);
  EXPECT_LT(high->test_depth(), genie::kMaxSliceDepth);
  sa.stop();
}
