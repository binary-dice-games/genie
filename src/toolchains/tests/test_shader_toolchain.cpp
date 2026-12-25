// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_shader.hpp"
#include "src/render/sprite_shader_prelude.hpp"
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
  EXPECT_TRUE(std::filesystem::exists(output_dir / "out.shader"));
  EXPECT_GE(outputs.size(), 2u);

  // Decode the binary manifest the way shader_asset does.
  const auto bytes = bdg::genie::baked::read_file(output_dir / "out.shader");
  const auto manifest = bdg::genie::baked::decode_shader(bytes.data(), bytes.size());
  EXPECT_EQ(manifest.fragment_spv, "out.frag.spv");
  ASSERT_EQ(manifest.params.size(), 1u);
  EXPECT_EQ(manifest.params[0].name, "rim_power");
  EXPECT_EQ(manifest.params[0].component_count, 1);
  EXPECT_EQ(manifest.params[0].default_value, std::vector<float>{0.6f});
  EXPECT_EQ(manifest.params[0].usage, "Custom");
  EXPECT_TRUE(manifest.textures.empty());
}

TEST_F(ShaderToolchainTest, ABodyBakesToBothBackends) {
  auto frag_path = write("a.frag.glsl", "void main() {\n"
                                        "  vec4 c = genie_sprite_albedo(v_uv) * texture(mask, v_uv);\n"
                                        "  c.rgb += tint * rim_power;\n"
                                        "  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);\n}\n");
  auto input = make_input(R"({"toolchain": "shader", "output_name": "out",
      "sources": [{"role": "fragment", "path": "a.frag.glsl"}],
      "shader_params": [{"name": "rim_power"}, {"name": "tint", "component_count": 3}],
      "shader_textures": [{"name": "mask"}]})",
      {{"fragment", frag_path}});
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(input, outputs, error)) << error;
  // The manifest first: thumbnails are named after the first output.
  EXPECT_EQ(outputs, (std::vector<std::filesystem::path>{
                         output_dir / "out.shader", output_dir / "out.frag.spv", output_dir / "out.frag.glsl"}));
  const auto bytes = bdg::genie::baked::read_file(output_dir / "out.shader");
  const auto manifest = bdg::genie::baked::decode_shader(bytes.data(), bytes.size());
  EXPECT_EQ(manifest.fragment_glsl, "out.frag.glsl");
  EXPECT_EQ(manifest.prelude_version, bdg::genie::sprite_shader::kPreludeVersion);

  // Rewritten in the older, complete form, the GLSL goes away.
  write("a.frag.glsl", kValidFragmentSource);
  outputs.clear();
  ASSERT_TRUE(toolchain.process(input, outputs, error)) << error;
  EXPECT_EQ(outputs.size(), 2u);
  EXPECT_FALSE(std::filesystem::exists(output_dir / "out.frag.glsl"));
}

TEST_F(ShaderToolchainTest, CompileErrorsReportTheAuthorsLine) {
  auto frag_path = write("a.frag.glsl", "void main() {\n  float ok = 1.0;\n  undeclared_thing = 2.0;\n}\n");
  auto input = make_input(R"({"toolchain": "shader", "output_name": "out",
      "sources": [{"role": "fragment", "path": "a.frag.glsl"}]})",
      {{"fragment", frag_path}});
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(input, outputs, error));
  EXPECT_NE(error.find("a.frag.glsl:3:"), std::string::npos) << error;
}

TEST_F(ShaderToolchainTest, ReservedAndClashingNamesFail) {
  auto frag_path = write("a.frag.glsl", "void main() {}\n");
  for (const char* declarations : {R"("shader_params": [{"name": "v_uv"}])", R"("shader_textures": [{"name": "genie_x"}])",
           R"("shader_params": [{"name": "a"}], "shader_textures": [{"name": "a"}])"}) {
    auto input = make_input(std::string(R"({"toolchain": "shader", "output_name": "out",
        "sources": [{"role": "fragment", "path": "a.frag.glsl"}], )") + declarations + "}",
        {{"fragment", frag_path}});
    std::vector<std::filesystem::path> outputs;
    std::string error;
    EXPECT_FALSE(toolchain.process(input, outputs, error)) << declarations;
  }
}

TEST(ShaderManifest, ParamsAndTexturesKeepNamesOrderAndDefaults) {
  auto meta = extensions::from_json(R"({
    "shader_params": [{"name": "b", "component_count": 2, "default_value": [1, 2]},
                      {"name": "a", "component_count": 1, "default_value": [0.5], "usage": "Time"}],
    "shader_textures": [{"name": "noise"}, {"name": "mask"}]})");
  const auto data = toolchains::shader_manifest_from_meta(meta, "x.frag.spv");
  const auto bytes = bdg::genie::baked::encode_shader(data);
  const auto back = bdg::genie::baked::decode_shader(bytes.data(), bytes.size());
  EXPECT_EQ(back, data);
  ASSERT_EQ(back.params.size(), 2u);
  EXPECT_EQ(back.params[0].name, "b");
  EXPECT_EQ(back.params[0].default_value, (std::vector<float>{1.0f, 2.0f}));
  EXPECT_EQ(back.params[1].usage, "Time");
  EXPECT_EQ(back.textures, (std::vector<std::string>{"noise", "mask"}));
}

TEST(ShaderManifest, InvalidDeclarationsAreRejected) {
  auto bad = [](const char* json) {
    try {
      toolchains::shader_manifest_from_meta(extensions::from_json(json), "x.spv");
    } catch (const std::runtime_error&) {
      return true;
    }
    return false;
  };
  EXPECT_TRUE(bad(R"({"shader_params": [{"name": "a", "component_count": 5}]})"));
  EXPECT_TRUE(bad(R"({"shader_params": [{"name": "a", "usage": "Sometimes"}]})"));
  EXPECT_TRUE(bad(R"({"shader_params": [{"name": "a"}, {"name": "a"}]})"));
  EXPECT_TRUE(bad(R"({"shader_params": [{"name": "a", "component_count": 2, "default_value": [1]}]})"));
  EXPECT_FALSE(bad(R"({"shader_params": [{"name": "a"}]})"));
}

TEST(ShaderManifest, StaleOrTruncatedManifestsAreRejected) {
  auto bytes = bdg::genie::baked::encode_shader({"x.spv", {}, {}, "x.glsl", 1});
  EXPECT_THROW(bdg::genie::baked::decode_shader(bytes.data(), bytes.size() - 1), bdg::genie::baked::baked_error);
  bytes[4] = 7;
  EXPECT_THROW(bdg::genie::baked::decode_shader(bytes.data(), bytes.size()), bdg::genie::baked::baked_error);
}

TEST_F(ShaderToolchainTest, IgnoresLegacyEs300Role) {
  // The GLSL ES 3.00 stage only fed the removed web renderer
  // (spec/28_unified_deferred_rendering): a .meta still naming it bakes,
  // and nothing is copied for it.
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
  EXPECT_FALSE(std::filesystem::exists(output_dir / "out.frag.es300"));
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
