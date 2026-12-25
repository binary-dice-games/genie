// MIT License © 2026 Binary Dice Games
//
// Tests of the generated sprite shader prelude
// (spec/62_shader_thumbnails/DESIGN.md section 3.1). Validation needs
// glslangValidator on PATH and is skipped without it.
#include <gtest/gtest.h>

#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/sprite_shader_prelude.hpp"
#include "src/toolchains/shader_compile.hpp"
#include "src/toolchains/tests/test_support.hpp"

namespace genie = bdg::genie;
namespace post = bdg::genie::post;
namespace sprite_shader = bdg::genie::sprite_shader;
namespace toolchains = bdg::genie::toolchains;

TEST(SpriteShaderPreludeTest, DeclaresParametersAndTexturesInBindingOrder) {
  const sprite_shader::options opts{{{"rim", 1}, {"tint", 3}}, {"mask", "noise"}};
  const std::string spirv = sprite_shader::build_shader(post::dialect::glsl450, opts, "BODY");
  EXPECT_EQ(spirv.rfind("#version 450\n", 0), 0u);
  EXPECT_NE(spirv.find("layout(set = 2, binding = 0) uniform sampler2D albedo_tex;"), std::string::npos);
  EXPECT_NE(spirv.find("layout(set = 2, binding = 3) uniform sampler2D noise;"), std::string::npos);
  EXPECT_NE(spirv.find("uniform SpriteUniforms {\n  float rim;\n  vec3 tint;\n};"), std::string::npos);
  EXPECT_NE(spirv.find("#line 1\nBODY"), std::string::npos);

  const std::string gl = sprite_shader::build_shader(post::dialect::glsl330, opts, "BODY");
  EXPECT_EQ(gl.rfind("#version 330 core\n", 0), 0u);
  EXPECT_NE(gl.find("\nuniform sampler2D mask;"), std::string::npos);
  EXPECT_EQ(gl.find("set ="), std::string::npos);
  EXPECT_EQ(sprite_shader::sampler_names(opts.textures),
      (std::vector<std::string>{"albedo_tex", "normal_tex", "mask", "noise"}));
}

TEST(SpriteShaderPreludeTest, NoParametersMeansNoUniformBlock) {
  EXPECT_EQ(sprite_shader::build_shader(post::dialect::glsl330, {}, "").find("SpriteUniforms"), std::string::npos);
}

TEST(SpriteShaderPreludeTest, VaryingsMatchTheGlVertexShader) {
  // GL links varyings by name and type.
  const std::string gl = sprite_shader::build_shader(post::dialect::glsl330, {}, "");
  const std::string vertex{genie::gl_gbuffer_shaders::kGeometryVertSrc};
  for (const std::string declaration : {"vec2 v_uv;", "float v_emissive;", "vec4 v_color;", "vec2 v_facing;",
           "vec2 v_normal_sign;", "float v_normal_turn;"}) {
    EXPECT_NE(vertex.find("out " + declaration), std::string::npos) << declaration;
    EXPECT_NE(gl.find("in " + declaration), std::string::npos) << declaration;
  }
}

TEST(SpriteShaderPreludeTest, ReservedNamesAreRejected) {
  EXPECT_TRUE(sprite_shader::is_valid_declared_name("mask"));
  EXPECT_TRUE(sprite_shader::is_valid_declared_name("rim_power"));
  for (const char* name : {"", "2fast", "a b", "a__b", "genie_x", "gl_x", "v_uv", "albedo_tex", "out_facing", "main"})
    EXPECT_FALSE(sprite_shader::is_valid_declared_name(name)) << name;
}

TEST(SpriteShaderPreludeTest, CompleteShadersAreRecognised) {
  EXPECT_TRUE(sprite_shader::is_complete_shader("#version 450\nvoid main() {}"));
  EXPECT_TRUE(sprite_shader::is_complete_shader("// c\n/* #x */\n  #version 450\n"));
  EXPECT_FALSE(sprite_shader::is_complete_shader("// #version 450\nvoid main() {}"));
  EXPECT_FALSE(sprite_shader::is_complete_shader("/* never closed #version"));
  EXPECT_FALSE(sprite_shader::is_complete_shader("// only a comment"));
  EXPECT_FALSE(sprite_shader::is_complete_shader(""));
}

TEST(SpriteShaderPreludeTest, EveryDialectValidates) {
  const auto dir = toolchains::test::make_temp_dir("sprite_prelude");
  if (!toolchains::validator_available("glslangValidator", dir / "log"))
    GTEST_SKIP() << "glslangValidator not on PATH";
  const std::string body = R"(void main() {
  vec4 c = genie_sprite_albedo(v_uv + tint.xy * genie_noise(v_uv));
  c.rgb += texture(mask, v_uv).rgb * rim * genie_luma(tint) * genie_hash(v_uv);
  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);
}
)";
  const sprite_shader::options opts{{{"rim", 1}, {"tint", 3}}, {"mask"}};
  toolchains::shader_unit unit{"glslc", "glslangValidator", dir, "s", "the shader", "author.glsl"};
  std::filesystem::path out;
  std::string error;
  EXPECT_TRUE(toolchains::write_glsl(
      unit, sprite_shader::build_shader(post::dialect::glsl330, opts, body), out, error))
      << error;
  toolchains::write_text(dir / "v.frag", sprite_shader::build_shader(post::dialect::glsl450, opts, body));
  std::string log;
  EXPECT_EQ(toolchains::run_captured("glslangValidator -V -o " + toolchains::quote((dir / "v.spv").string()) + " " +
                    toolchains::quote((dir / "v.frag").string()),
                dir / "log", log),
      0)
      << log;
  std::filesystem::remove_all(dir);
}
