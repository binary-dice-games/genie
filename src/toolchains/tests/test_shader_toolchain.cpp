// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/shader_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <cstdlib>
#include <fstream>

namespace toolchains = bdg::genie::toolchains;
using namespace bdg::bison;

namespace {

// glslc isn't guaranteed to be installed in every environment this test
// suite runs in; skip rather than fail when it isn't, matching this file's
// role as a real (not faked) proof that the shader toolchain actually
// drives glslc, not a hard CI dependency on it being present.
bool glslc_available() {
  return std::system("glslc --version") == 0;
}

constexpr const char* kValidFragmentSource = R"(#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0); }
)";

constexpr const char* kBrokenFragmentSource = "this is not glsl {{{";

struct ShaderToolchainTest : public ::testing::Test {
  std::filesystem::path dir;
  std::filesystem::path output_dir;
  toolchains::shader_toolchain toolchain{"glslc"};

  void SetUp() override {
    if (!glslc_available())
      GTEST_SKIP()
          << "glslc not found on PATH; skipping shader_toolchain tests";
    std::string label =
        ::testing::UnitTest::GetInstance()->current_test_info()->name();
    dir = toolchains::test::make_temp_dir(label + "_src");
    output_dir = toolchains::test::make_temp_dir(label + "_out");
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  std::filesystem::path write(
      const std::string& name,
      const std::string& contents) {
    auto p = dir / name;
    std::ofstream f(p, std::ios::trunc);
    f << contents;
    return p;
  }

  // Builds a toolchain_input directly (bypassing asset_processor) so this
  // file exercises shader_toolchain in isolation: reuses parse_asset_meta()
  // just as a convenient way to build a realistic "meta" dynamic_ptr
  // (including "shader_params"/"shader_textures" passthrough) from JSON
  // text, then resolves "sources" by hand since that resolution is
  // normally asset_processor's job, not shader_toolchain's.
  toolchains::toolchain_input make_input(
      const std::string& meta_json,
      const std::unordered_map<std::string, std::filesystem::path>& sources) {
    auto meta_path = write("shader.meta", meta_json);
    std::string error;
    auto meta = toolchains::parse_asset_meta(meta_path, error);
    EXPECT_TRUE(meta.has_value()) << error;
    return toolchains::toolchain_input{
        meta->output_name, meta->raw, sources, output_dir};
  }
};

} // namespace

TEST_F(ShaderToolchainTest, CompilesValidFragmentShaderAndWritesManifest) {
  auto frag_path = write("a.frag.glsl", kValidFragmentSource);
  std::string meta_json = R"({
    "toolchain": "shader",
    "sources": [{"role": "fragment", "path": "a.frag.glsl"}],
    "output_name": "out",
    "shader_params": [{"name": "rim_power", "component_count": 1, "default_value": [0.6], "usage": "Custom"}],
    "shader_textures": []
  })";
  auto input = make_input(meta_json, {{"fragment", frag_path}});

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(input, outputs, error)) << error;

  EXPECT_TRUE(std::filesystem::exists(output_dir / "out.frag.spv"));
  EXPECT_GT(std::filesystem::file_size(output_dir / "out.frag.spv"), 0u);
  EXPECT_TRUE(std::filesystem::exists(output_dir / "out.shader.json"));
  EXPECT_GE(outputs.size(), 2u);

  // Round-trip the manifest back through the same JSON parsing shader_asset
  // itself uses, to prove real compatibility, not just superficial text
  // content.
  std::ifstream manifest_file(output_dir / "out.shader.json");
  std::string manifest_text(
      (std::istreambuf_iterator<char>(manifest_file)),
      std::istreambuf_iterator<char>());
  auto manifest = extensions::from_json(manifest_text);
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(
      manifest->get_as<std::string>("fragment_spv"_key, ""), "out.frag.spv");
  EXPECT_EQ(
      manifest->get_as<std::string>("fragment_es300"_key, "sentinel"), "");

  auto* params = manifest->findField<dynamic_ptr>("params"_key);
  ASSERT_NE(params, nullptr);
  ASSERT_EQ((*params)->size(), 1u);
  field& first_param_field = (**params)[0];
  ASSERT_TRUE(first_param_field.is<dynamic_ptr>());
  auto first_param = first_param_field.as<dynamic_ptr>();
  EXPECT_EQ(first_param->get_as<std::string>("name"_key, ""), "rim_power");
  EXPECT_EQ(first_param->get_as<int32_t>("component_count"_key, 0), 1);
  EXPECT_EQ(first_param->get_as<std::string>("usage"_key, ""), "Custom");
}

TEST_F(ShaderToolchainTest, CopiesEs300SourceThrough) {
  auto frag_path = write("a.frag.glsl", kValidFragmentSource);
  auto es300_path =
      write("a.frag.es300.glsl", "precision mediump float;\nvoid main() {}\n");
  std::string meta_json = R"({
    "toolchain": "shader",
    "sources": [{"role": "fragment", "path": "a.frag.glsl"}, {"role": "fragment_es300", "path": "a.frag.es300.glsl"}],
    "output_name": "out"
  })";
  auto input = make_input(
      meta_json, {{"fragment", frag_path}, {"fragment_es300", es300_path}});

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(input, outputs, error)) << error;

  EXPECT_TRUE(std::filesystem::exists(output_dir / "out.frag.es300"));

  std::ifstream manifest_file(output_dir / "out.shader.json");
  std::string manifest_text(
      (std::istreambuf_iterator<char>(manifest_file)),
      std::istreambuf_iterator<char>());
  auto manifest = extensions::from_json(manifest_text);
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(
      manifest->get_as<std::string>("fragment_es300"_key, ""),
      "out.frag.es300");
}

TEST_F(ShaderToolchainTest, MissingFragmentRoleFails) {
  std::string meta_json =
      R"({"toolchain": "shader", "sources": [{"role": "fragment_es300", "path": "x"}]})";
  write("x", "irrelevant");
  auto input = make_input(meta_json, {{"fragment_es300", dir / "x"}});

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(input, outputs, error));
  EXPECT_FALSE(error.empty());
  EXPECT_TRUE(outputs.empty());
}

TEST_F(ShaderToolchainTest, InvalidGlslFailsCleanlyWithNoSpvLeftBehind) {
  auto frag_path = write("bad.frag.glsl", kBrokenFragmentSource);
  std::string meta_json =
      R"({"toolchain": "shader", "sources": [{"role": "fragment", "path": "bad.frag.glsl"}]})";
  auto input = make_input(meta_json, {{"fragment", frag_path}});

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(input, outputs, error));
  EXPECT_FALSE(error.empty());

  std::error_code ec;
  auto size = std::filesystem::file_size(output_dir / "shader.frag.spv", ec);
  EXPECT_TRUE(ec || size == 0);
}
