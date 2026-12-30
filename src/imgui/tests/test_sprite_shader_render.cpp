// MIT License © 2026 Binary Dice Games
//
// Sprite shaders on the real backends (spec/63_shader_thumbnails/DESIGN.md
// section 3): sdl3_gl on llvmpipe and sdl3_gpu on lavapipe, baked by the
// real shader toolchain. Skips when glslc or the backend is unavailable.
#include "src/imgui/tests/render_backend_fixture.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/shader_toolchain.hpp"

#include <stb_image_write.h>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace toolchains = bdg::genie::toolchains;
namespace test = bdg::genie::test;

namespace {

class SpriteShaderRenderTest : public test::render_backend_test {
 protected:
  void SetUp() override {
    render_backend_test::SetUp();
    if (IsSkipped() || HasFatalFailure())
      return;
    write_image();
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = test::make_object();
    pose_ = static_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
    auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    sprite_ = sprite.get();
    (*sprite)["width"_key] = 32.0f;
    (*sprite)["height"_key] = 32.0f;
    sprite->set_image("textures/quad.atlas#q");
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
    lyr->add_object("Sprite"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    layer_ = lyr.get();
    gs_->scene_manager->add_scratch("SpriteScene"_key, scene_);
  }

  /// A 2x2-block page: red, green / blue, white, with a normal map whose
  /// left half leans left and right half leans up.
  void write_image() {
    const auto dir = gs_->resource_dir / "textures";
    std::filesystem::create_directories(dir);
    std::vector<uint8_t> albedo, normal;
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x) {
        const bool right = x >= 32, low = y >= 32;
        const auto level = [](bool on) { return static_cast<uint8_t>(on ? 200 : 0); };
        albedo.insert(albedo.end(), {level(right == low), level(right), level(low), 255});
        normal.insert(normal.end(),
            {static_cast<uint8_t>(right ? 128 : 40), static_cast<uint8_t>(right ? 40 : 128), 200, 255});
      }
    stbi_write_png((dir / "quad.albedo.0.png").string().c_str(), 64, 64, 4, albedo.data(), 256);
    stbi_write_png((dir / "quad.normal.0.png").string().c_str(), 64, 64, 4, normal.data(), 256);
    test::write_baked_atlas(dir / "quad.atlas",
        R"({"page_size": 64, "filter": "nearest", "channels": {"albedo": 1, "normal": 1, "depth": 0}, )"
        R"("images": [{"name": "q", "page": 0, "x": 0, "y": 0, "w": 64, "h": 64}]})");
    ASSERT_TRUE(wait_loaded("textures/quad.atlas", "AtlasAsset"_key));
  }

  /// @brief Bakes @p body as shaders/<name>.shader and puts it on the sprite.
  void use_shader(const std::string& name, const std::string& body, const std::string& declarations = {}) {
    const auto dir = gs_->resource_dir / "shaders";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / (name + ".src.glsl")) << body;
    std::ofstream(dir / (name + ".meta")) << R"({"toolchain": "shader", "sources": [{"role": "fragment", "path": ")"
                                          << name << R"(.src.glsl"}])" << declarations << "}";
    std::string error;
    auto meta = toolchains::parse_asset_meta(dir / (name + ".meta"), error);
    ASSERT_TRUE(meta) << error;
    std::vector<std::filesystem::path> outputs;
    ASSERT_TRUE(toolchains::shader_toolchain{"glslc"}.process(
        {name, meta->raw, {{"fragment", dir / (name + ".src.glsl")}}, dir}, outputs, error))
        << error;
    set_shader(name);
  }

  void set_shader(const std::string& name) {
    const std::string path = "shaders/" + name + ".shader";
    ASSERT_TRUE(wait_loaded(path, "ShaderAsset"_key));
    sprite_->set_shader_name(path);
    ASSERT_NE(sprite_->resolved_shader(*gs_->asset_manager), nullptr);
  }

  /// @brief Renders the scene; the report of the last frame is in `report_`.
  std::vector<uint8_t> render(double time = 1.0) {
    genie::offscreen_view view;
    view.fixed_inputs = genie::offscreen_inputs{time, 0, {}};
    view.report = &report_;
    std::vector<uint8_t> rgba;
    for (int i = 0; i < 2; ++i) // textures upload in the first frame
      in_frame([&] { EXPECT_TRUE(genie::render_scene_offscreen(*renderer_, *gs_, "SpriteScene", 64, view, rgba)); });
    EXPECT_EQ(rgba.size(), 64u * 64u * 4u);
    rgba.resize(64u * 64u * 4u);
    return rgba;
  }

  static std::array<int, 3> pixel(const std::vector<uint8_t>& rgba, int x, int y) {
    const uint8_t* p = &rgba[(static_cast<size_t>(y) * 64 + static_cast<size_t>(x)) * 4];
    return {p[0], p[1], p[2]};
  }

  void add_light() {
    auto obj = test::make_object();
    (*obj->find_component("PoseComponent"_key))["position"_key] = std::vector<float>{-14.0f, 6.0f, 10.0f};
    auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
    (*light)["range"_key] = 60.0f;
    obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
    layer_->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }

  std::shared_ptr<genie::scene> scene_;
  genie::layer* layer_ = nullptr;
  genie::pose_component* pose_ = nullptr;
  genie::sprite_component* sprite_ = nullptr;
  genie::offscreen_report report_;
};

constexpr const char* kPassThrough =
    "void main() { genie_finish(genie_sprite_albedo(v_uv), genie_sprite_normal(v_uv), v_emissive); }\n";

} // namespace

TEST_P(SpriteShaderRenderTest, ImageRectGivesThePlaceWithinTheSprite) {
  // The image is the right half of its page.
  test::write_baked_atlas(gs_->resource_dir / "textures" / "half.atlas",
      R"({"page_size": 64, "filter": "nearest", "channels": {"albedo": 1, "normal": 0, "depth": 0}, )"
      R"("images": [{"name": "h", "page": 0, "x": 32, "y": 0, "w": 32, "h": 64}]})");
  std::filesystem::copy_file(gs_->resource_dir / "textures" / "quad.albedo.0.png",
      gs_->resource_dir / "textures" / "half.albedo.0.png");
  ASSERT_TRUE(wait_loaded("textures/half.atlas", "AtlasAsset"_key));
  sprite_->set_image("textures/half.atlas#h");
  use_shader("place",
      "void main() { vec2 p = (v_uv - image.xy) / (image.zw - image.xy);\n"
      "  genie_finish(vec4(p, 0.0, 1.0), vec2(0.5), 1.0); }\n",
      R"(, "shader_params": [{"name": "image", "component_count": 4, "usage": "ImageRect"}])");
  const auto rgba = render();
  // 32 units wide in the middle of a 64 pixel view (corners and centre).
  const auto left = pixel(rgba, 18, 18), middle = pixel(rgba, 32, 32), right = pixel(rgba, 46, 46);
  EXPECT_LT(left[0], 40);
  EXPECT_LT(left[1], 40);
  EXPECT_NEAR(middle[0], 128, 6);
  EXPECT_NEAR(middle[1], 128, 6);
  EXPECT_GT(right[0], 215);
  EXPECT_GT(right[1], 215);
}

TEST_P(SpriteShaderRenderTest, ParametersReachTheShader) {
  use_shader("flat", "void main() { genie_finish(vec4(tint * strength, 1.0), genie_sprite_normal(v_uv), 1.0); }\n",
      R"(, "shader_params": [{"name": "strength", "default_value": [0.5]},
                             {"name": "tint", "component_count": 3, "default_value": [1, 0.5, 0]}])");
  const auto px = pixel(render(), 32, 32);
  EXPECT_NEAR(px[0], 128, 3);
  EXPECT_NEAR(px[1], 64, 3);
  EXPECT_NEAR(px[2], 0, 3);
  EXPECT_EQ(report_.shader_draws, 1);
  EXPECT_EQ(report_.shader_fallbacks, 0);
  (*(*sprite_)["shader_params"_key].as<dynamic_ptr>())["strength"_key] = std::vector<float>{1.0f};
  EXPECT_NEAR(pixel(render(), 32, 32)[0], 255, 3);
}

TEST_P(SpriteShaderRenderTest, ExtraTexturesAndTimeReachTheShader) {
  std::vector<uint8_t> green;
  for (int i = 0; i < 16; ++i)
    green.insert(green.end(), {0, 255, 0, 255});
  stbi_write_png((gs_->resource_dir / "textures/green.png").string().c_str(), 4, 4, 4, green.data(), 16);
  use_shader("masked",
      "void main() { genie_finish(vec4(now, texture(mask, v_uv).gb, 1.0), genie_sprite_normal(v_uv), 1.0); }\n",
      R"(, "shader_params": [{"name": "now", "usage": "Time"}], "shader_textures": [{"name": "mask"}])");
  (*(*sprite_)["shader_textures"_key].as<dynamic_ptr>())["mask"_key] = std::string{"textures/green.png"};
  ASSERT_TRUE(wait_loaded("textures/green.png", "TextureAsset"_key));
  const auto px = pixel(render(0.25), 32, 32);
  EXPECT_NEAR(px[0], 64, 3); // the fixed time, not the clock
  EXPECT_NEAR(px[1], 255, 3);
  EXPECT_NEAR(px[2], 0, 3);
}

TEST_P(SpriteShaderRenderTest, APassThroughBodyEqualsTheBuiltInShader) {
  add_light();
  (*sprite_)["emissive"_key] = 0.1f;
  const auto plain = render();
  use_shader("same", kPassThrough);
  EXPECT_EQ(render(), plain);
  EXPECT_EQ(report_.shader_draws, 1);
  // Mirrored: the normal map's signs reach the helper.
  pose_->set_scale(-1.0f, 1.0f);
  const auto mirrored = render();
  EXPECT_NE(mirrored, plain);
  sprite_->set_shader_name("");
  EXPECT_EQ(render(), mirrored);
}

TEST_P(SpriteShaderRenderTest, ABrokenShaderFallsBackToTheBuiltInOne) {
  const auto plain = render();
  use_shader("broken", kPassThrough);
  // Break the baked files behind the toolchain's back.
  std::ofstream(gs_->resource_dir / "shaders/broken.frag.glsl", std::ios::trunc) << "#version 330 core\nnot glsl\n";
  std::ofstream(gs_->resource_dir / "shaders/broken.frag.spv", std::ios::binary | std::ios::trunc) << "not spir-v!!";
  gs_->asset_manager->reload(gs_->resource_dir / "shaders/broken.shader");
  if (GetParam() == test::backend::gpu)
    GTEST_SKIP() << "invalid SPIR-V is undefined behaviour for the Vulkan driver";
  EXPECT_EQ(render(), plain);
  EXPECT_EQ(report_.shader_draws, 0);
  EXPECT_EQ(report_.shader_fallbacks, 1);
  EXPECT_FALSE(report_.error.empty());
}

TEST_P(SpriteShaderRenderTest, ACompleteShaderRunsOnSdlGpuOnly) {
  const auto plain = render();
  use_shader("complete", R"(#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;
void main() {
  out_albedo = vec4(1.0, 0.0, 1.0, 1.0) * (texture(albedo_tex, v_uv).a + texture(normal_tex, v_uv).a) * 0.5;
  out_normal = vec4(0.5, 0.5, 1.0, 1.0);
}
)");
  const auto shaded = render();
  if (GetParam() == test::backend::gpu) {
    EXPECT_NEAR(pixel(shaded, 32, 32)[0], 255, 3);
    EXPECT_EQ(report_.shader_draws, 1);
  } else {
    EXPECT_EQ(shaded, plain);
    EXPECT_EQ(report_.shader_fallbacks, 1);
  }
}

INSTANTIATE_TEST_SUITE_P(Backends, SpriteShaderRenderTest, ::testing::ValuesIn(test::kBackends), test::backend_name);
