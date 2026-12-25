// MIT License © 2026 Binary Dice Games
//
// Tests of the post-processing shader prelude and the `postfx` toolchain
// (spec/34_post_processing/DESIGN.md sections 5.3-5.4). glslc and
// glslangValidator are real external tools here; tests that need them skip
// when they are not on PATH, like test_shader_toolchain.cpp.
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/post_shader_prelude.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/postfx_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <iterator>

namespace toolchains = bdg::genie::toolchains;
namespace post = bdg::genie::post;
namespace baked = bdg::genie::baked;

namespace {

bool tool_available(const char* command) {
#ifdef _WIN32
  return std::system((std::string(command) + " >NUL 2>&1").c_str()) == 0;
#else
  return std::system((std::string(command) + " >/dev/null 2>&1").c_str()) == 0;
#endif
}

bool have_glslc() {
  return tool_available("glslc --version");
}

bool have_validator() {
  return tool_available("glslangValidator --version");
}

std::string read_all(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void write_file(const std::filesystem::path& p, const std::string& text) {
  std::ofstream f(p, std::ios::trunc | std::ios::binary);
  f << text;
}

/// @brief Validates @p source with glslangValidator (@p vulkan: as SPIR-V).
bool validates(const std::filesystem::path& dir, const std::string& name, const std::string& source, bool vulkan) {
  const auto path = dir / name;
  write_file(path, source);
  std::string cmd = "glslangValidator " + std::string(vulkan ? "-V -o \"" + (dir / "out.spv").string() + "\" " : "") +
      "\"" + path.string() + "\"";
#ifdef _WIN32
  cmd += " >NUL 2>&1";
#else
  cmd += " >/dev/null 2>&1";
#endif
  return std::system(cmd.c_str()) == 0;
}

constexpr const char* kInvertBody = R"(void main() {
  vec4 c = texture(source, v_uv);
  pp_finish(vec4(1.0 - c.rgb, c.a) * strength);
}
)";

} // namespace

// ── Prelude ────────────────────────────────────────────────────────────────

TEST(PostPreludeTest, ParamOffsetsFollowStd140AfterTheFrameBlock) {
  const size_t base = sizeof(post::frame_uniforms);
  std::vector<post::param_decl> params{{"a", 1}, {"b", 3}, {"c", 1}, {"d", 2}, {"e", 4}};
  std::vector<size_t> offsets = post::param_offsets(params);
  ASSERT_EQ(offsets.size(), 5u);
  EXPECT_EQ(offsets[0], base);      // float
  EXPECT_EQ(offsets[1], base + 16); // vec3 aligns to 16
  EXPECT_EQ(offsets[2], base + 28); // float packs into the vec3's tail
  EXPECT_EQ(offsets[3], base + 32); // vec2 aligns to 8
  EXPECT_EQ(offsets[4], base + 48); // vec4 aligns to 16
  EXPECT_EQ(post::uniform_block_size(params), base + 64);
  EXPECT_EQ(post::uniform_block_size({}), base);
}

TEST(PostPreludeTest, NamesAndInputs) {
  EXPECT_TRUE(post::is_builtin_input("history3"));
  EXPECT_TRUE(post::is_builtin_input("feedback"));
  EXPECT_TRUE(post::is_builtin_input("depth"));
  EXPECT_FALSE(post::is_builtin_input("lut"));
  EXPECT_TRUE(post::is_pass_input("pass:glow"));
  EXPECT_EQ(post::sampler_glsl_name("pass:glow"), "pass_glow");
  EXPECT_TRUE(post::is_valid_declared_name("curvature"));
  EXPECT_FALSE(post::is_valid_declared_name("pp_time"));
  EXPECT_FALSE(post::is_valid_declared_name("source"));
  EXPECT_FALSE(post::is_valid_declared_name("2fast"));
  EXPECT_FALSE(post::is_valid_declared_name("a__b"));
  EXPECT_EQ(post::with_required_inputs({"lut"}, true), (std::vector<std::string>{"lut", "source"}));
  EXPECT_EQ(post::with_required_inputs({"lut"}, false), (std::vector<std::string>{"lut"}));
}

TEST(PostPreludeTest, EveryDialectValidatesForEveryInput) {
  if (!have_validator())
    GTEST_SKIP() << "glslangValidator not on PATH";
  const auto dir = toolchains::test::make_temp_dir("postfx_prelude");
  post::pass_options options;
  options.inputs = {"source", "scene", "albedo", "normal", "light", "motion", "depth", "mask", "history0",
      "history3", "feedback", "pass:glow", "lut", "sight"};
  options.params = {{"strength", 1}, {"tint", 3}, {"center", 2}};
  options.last_pass = true;
  const std::string body = R"(void main() {
  vec3 c = genie_albedo(v_uv) * genie_coverage(v_uv) + genie_normal(v_uv) * genie_emissive(v_uv);
  c += genie_light(v_uv) + vec3(genie_velocity(v_uv), genie_distance(v_uv)) + genie_mask(v_uv);
  c *= genie_visible(v_uv) + genie_explored(v_uv) + genie_recency(v_uv) + genie_illumination(v_uv);
  c += texture(history3, v_uv).rgb + texture(feedback, v_uv).rgb + texture(pass_glow, v_uv).rgb;
  c += texture(lut, genie_world_to_uv(genie_uv_to_world(v_uv))).rgb * genie_noise(v_uv) * genie_hash(v_uv);
  c *= tint * strength + genie_luma(c) + center.x + pp_lights[1].x + pp_time.x;
  pp_finish(vec4(c, 1.0));
}
)";
  EXPECT_TRUE(validates(dir, "a.frag", post::build_pass_shader(post::dialect::glsl450, options, body), true));
  const std::string glsl330 = post::build_pass_shader(post::dialect::glsl330, options, body);
  EXPECT_TRUE(validates(dir, "b.frag", glsl330, false));
  EXPECT_TRUE(validates(dir, "c.frag", bdg::genie::gl_gbuffer_shaders::to_gles300(glsl330), false));
  std::filesystem::remove_all(dir);
}

TEST(PostPreludeTest, HelpersAreOnlyEmittedWithTheirInput) {
  post::pass_options options;
  options.inputs = {"source"};
  const std::string text = post::build_pass_shader(post::dialect::glsl330, options, "");
  EXPECT_EQ(text.find("genie_albedo"), std::string::npos);
  EXPECT_EQ(text.find("genie_velocity"), std::string::npos);
  EXPECT_NE(text.find("genie_uv_to_world"), std::string::npos);
  EXPECT_NE(text.find("mix(texture(source, v_uv), c, pp_weight)"), std::string::npos);
  options.last_pass = false;
  EXPECT_EQ(post::build_pass_shader(post::dialect::glsl330, options, "").find("mix(texture(source"),
      std::string::npos);
}

// ── Toolchain ──────────────────────────────────────────────────────────────

namespace {

struct PostfxToolchainTest : public ::testing::Test {
  std::filesystem::path dir;
  std::filesystem::path output_dir;
  toolchains::postfx_toolchain toolchain{"glslc"};

  void SetUp() override {
    if (!have_glslc())
      GTEST_SKIP() << "glslc not on PATH";
    const std::string label = ::testing::UnitTest::GetInstance()->current_test_info()->name();
    dir = toolchains::test::make_temp_dir(label + "_src");
    output_dir = toolchains::test::make_temp_dir(label + "_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  bool bake(const std::string& meta_json, std::vector<std::filesystem::path>& outputs, std::string& error) {
    const auto meta_path = dir / "effect.meta";
    write_file(meta_path, meta_json);
    std::string parse_error;
    auto meta = toolchains::parse_asset_meta(meta_path, parse_error);
    EXPECT_TRUE(meta.has_value()) << parse_error;
    if (!meta)
      return false;
    std::unordered_map<std::string, std::filesystem::path> sources;
    for (const auto& src : meta->sources)
      sources[src.role] = dir / src.relative_path;
    toolchains::toolchain_input input{meta->output_name, meta->raw, sources, output_dir, false, meta_path};
    return toolchain.process(input, outputs, error);
  }
};

constexpr const char* kTwoPassMeta = R"({
  "toolchain": "postfx",
  "output_name": "fx",
  "sources": [{"role": "blur", "path": "blur.post.glsl"}, {"role": "main", "path": "main.post.glsl"}],
  "display_name": "Fixture", "category": "Test", "stage": "Scene", "history": 1, "feedback": true,
  "params": [{"name": "strength", "component_count": 1, "default_value": [0.5], "min": 0, "max": 2},
             {"name": "tint", "component_count": 3, "default_value": [1, 0.5, 0.25], "kind": "Color"}],
  "textures": [{"name": "noise_tex", "default": "textures/noise.png", "wrap": "Repeat"}],
  "passes": [{"name": "blur", "scale": 0.5, "inputs": ["source"]},
             {"name": "main", "scale": "viewport", "format": "LDR",
              "inputs": ["pass:blur", "history0", "feedback", "noise_tex"]}]
})";

} // namespace

TEST_F(PostfxToolchainTest, BakesBothDialectsAndTheManifest) {
  write_file(dir / "blur.post.glsl", "void main() { pp_finish(texture(source, v_uv) * strength); }\n");
  write_file(dir / "main.post.glsl", "void main() { pp_finish(texture(pass_blur, v_uv) + texture(history0, v_uv) +\n"
                                     "  texture(feedback, v_uv) + texture(noise_tex, v_uv) * vec4(tint, 1.0)); }\n");
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(bake(kTwoPassMeta, outputs, error)) << error;
  ASSERT_EQ(outputs.size(), 5u); // manifest + 2 x (spv + glsl)
  EXPECT_EQ(outputs[0], output_dir / "fx.postfx"); // names the thumbnail
  EXPECT_TRUE(std::filesystem::file_size(output_dir / "fx.blur.frag.spv") > 0);
  const std::string glsl = read_all(output_dir / "fx.main.frag.glsl");
  EXPECT_EQ(glsl.rfind("#version 330 core", 0), 0u);

  const auto bytes = baked::read_file(output_dir / "fx.postfx");
  const auto manifest = baked::decode_postfx(bytes.data(), bytes.size());
  EXPECT_EQ(manifest.prelude_version, post::kPreludeVersion);
  EXPECT_EQ(manifest.stage, "Scene");
  EXPECT_EQ(manifest.history, 1);
  ASSERT_EQ(manifest.params.size(), 2u);
  EXPECT_EQ(manifest.params[1].kind, "Color");
  EXPECT_TRUE(manifest.params[0].has_range);
  EXPECT_EQ(manifest.params[0].max, 2.0f);
  ASSERT_EQ(manifest.textures.size(), 1u);
  EXPECT_EQ(manifest.textures[0].wrap, "Repeat");
  ASSERT_EQ(manifest.passes.size(), 2u);
  EXPECT_EQ(manifest.passes[0].scale, 0.5f);
  EXPECT_TRUE(manifest.passes[1].viewport_scale);
  // The last pass gets `source` appended for pp_finish().
  EXPECT_EQ(manifest.passes[1].inputs,
      (std::vector<std::string>{"pass:blur", "history0", "feedback", "noise_tex", "source"}));
  EXPECT_EQ(manifest.passes[1].fragment_spv, "fx.main.frag.spv");
}

TEST_F(PostfxToolchainTest, CompileErrorReportsTheAuthorsLine) {
  write_file(dir / "main.post.glsl", "void main() {\n  float ok = 1.0;\n  undeclared_thing = 2.0;\n}\n");
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(bake(R"({"toolchain": "postfx", "output_name": "bad",
      "sources": [{"role": "main", "path": "main.post.glsl"}], "passes": [{"name": "main"}]})",
      outputs, error));
  EXPECT_NE(error.find("main.post.glsl:3:"), std::string::npos) << error;
}

TEST_F(PostfxToolchainTest, RejectsBadDeclarations) {
  write_file(dir / "main.post.glsl", "void main() { pp_finish(vec4(1.0)); }\n");
  const auto bad = [&](const std::string& extra, const std::string& passes) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    const bool ok = bake(R"({"toolchain": "postfx", "output_name": "x",
        "sources": [{"role": "main", "path": "main.post.glsl"}], )" +
            extra + R"("passes": )" + passes + "}",
        outputs, error);
    return !ok && !error.empty();
  };
  EXPECT_TRUE(bad("", R"([{"name": "main", "inputs": ["nope"]}])"));
  EXPECT_TRUE(bad("", R"([{"name": "main", "inputs": ["history0"]}])")); // history not declared
  EXPECT_TRUE(bad("", R"([{"name": "main", "inputs": ["feedback"]}])"));  // feedback not declared
  EXPECT_TRUE(bad("", R"([{"name": "main", "inputs": ["pass:main"]}])")); // not an earlier pass
  EXPECT_TRUE(bad("", R"([{"name": "main", "scale": 0}])"));
  EXPECT_TRUE(bad("", R"([{"name": "other"}])"));                         // no source for the pass
  EXPECT_TRUE(bad(R"("stage": "Middle", )", R"([{"name": "main"}])"));
  EXPECT_TRUE(bad(R"("params": [{"name": "pp_x"}], )", R"([{"name": "main"}])"));
  EXPECT_TRUE(bad(R"("params": [{"name": "a"}, {"name": "a"}], )", R"([{"name": "main"}])"));
  EXPECT_TRUE(bad("", "[]"));
}

TEST_F(PostfxToolchainTest, BakesAPreset) {
  write_file(dir / "amber.preset.json",
      R"({"base": "postfx/crt.postfx", "display_name": "CRT Amber", "param_values": {"phosphor": [1, 0.7, 0.2]}})");
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(bake(R"({"toolchain": "postfx", "output_name": "crt_amber",
      "sources": [{"role": "preset", "path": "amber.preset.json"}]})",
      outputs, error))
      << error;
  const auto bytes = baked::read_file(output_dir / "crt_amber.postfx");
  const auto manifest = baked::decode_postfx(bytes.data(), bytes.size());
  EXPECT_EQ(manifest.base, "postfx/crt.postfx");
  EXPECT_EQ(manifest.display_name, "CRT Amber");
  EXPECT_EQ(manifest.param_values.at("phosphor").size(), 3u);

  write_file(dir / "bad.preset.json", R"({"param_values": {}})");
  EXPECT_FALSE(bake(R"({"toolchain": "postfx", "output_name": "bad",
      "sources": [{"role": "preset", "path": "bad.preset.json"}]})",
      outputs, error));
}

TEST_F(PostfxToolchainTest, BakedGlslValidatesAsGles300) {
  if (!have_validator())
    GTEST_SKIP() << "glslangValidator not on PATH";
  write_file(dir / "main.post.glsl", kInvertBody);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(bake(R"({"toolchain": "postfx", "output_name": "invert",
      "sources": [{"role": "main", "path": "main.post.glsl"}],
      "params": [{"name": "strength", "default_value": [1]}], "passes": [{"name": "main"}]})",
      outputs, error))
      << error;
  const std::string glsl = read_all(output_dir / "invert.main.frag.glsl");
  EXPECT_TRUE(validates(dir, "es.frag", bdg::genie::gl_gbuffer_shaders::to_gles300(glsl), false));
}
