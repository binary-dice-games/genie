// MIT License © 2026 Binary Dice Games
/**
 * @file test_gl_gbuffer_shaders.cpp
 * @brief gl_gbuffer_shaders::to_gles300() -- the GLES 3.0 / WebGL2 profile
 *        of sdl3_gl_renderer's shaders (spec/20_webassembly/DESIGN.md
 *        section 3). Context-free: checks the rewrite itself and, when
 *        glslangValidator is on PATH, that every rewritten shader is valid
 *        GLSL ES 3.00 (skipped otherwise).
 */
#include <gtest/gtest.h>

#include "src/render/gl_gbuffer_shaders.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace shaders = bdg::genie::gl_gbuffer_shaders;

namespace {

struct named_shader {
  const char* file_name; // glslangValidator infers the stage from the extension
  std::string_view source;
};

constexpr named_shader kShaders[] = {
    {"geometry.vert", shaders::kGeometryVertSrc},
    {"geometry.frag", shaders::kGeometryFragSrc},
    {"geometry_filter.frag", shaders::kGeometryFilterFragSrc},
    {"lighting.vert", shaders::kLightingVertSrc},
    {"lighting.frag", shaders::kLightingFragSrc},
    {"lighting_targets.frag", shaders::kLightingTargetsFragSrc},
    {"lighting_lit.frag", shaders::kLightingLitFragSrc},
    {"lighting_ambient.frag", shaders::kLightingAmbientFragSrc},
};

bool have_glslang() {
#if defined(_WIN32)
  return std::system("glslangValidator --version >NUL 2>&1") == 0;
#else
  return std::system("glslangValidator --version >/dev/null 2>&1") == 0;
#endif
}

} // namespace

// ── to_gles300() ──────────────────────────────────────────────────────────────

TEST(GlGbufferShadersTest, Gles300ReplacesOnlyTheVersionLine) {
  std::string es = shaders::to_gles300(shaders::kGeometryFragSrc);
  ASSERT_EQ(es.rfind("#version 300 es\n", 0), 0u);
  EXPECT_NE(es.find("precision highp float;"), std::string::npos);
  EXPECT_EQ(es.find("#version 330 core"), std::string::npos);
  std::string_view body = shaders::kGeometryFragSrc.substr(shaders::kDesktopVersionLine.size());
  EXPECT_EQ(es.substr(es.size() - body.size()), body);
}

TEST(GlGbufferShadersTest, Gles300LeavesOtherSourcesUnchanged) {
  constexpr std::string_view already_es = "#version 300 es\nvoid main() {}\n";
  EXPECT_EQ(shaders::to_gles300(already_es), already_es);
}

TEST(GlGbufferShadersTest, EveryShaderStartsWithTheDesktopVersionLine) {
  for (const auto& s : kShaders)
    EXPECT_EQ(s.source.substr(0, shaders::kDesktopVersionLine.size()), shaders::kDesktopVersionLine) << s.file_name;
}

// The facing target is RGBA8: the height above the sprite base is split over
// R (coarse) and B (remainder) so lighting does not band near lights.
TEST(GlGbufferShadersTest, FacingHeightIsSplitOverRedAndBlue) {
  EXPECT_NE(shaders::kGeometryFragSrc.find("height_scaled - height_coarse"), std::string_view::npos);
  EXPECT_NE(shaders::kLightingFragSrc.find("facing.r + (offset_card ? 0.0 : facing.b / 255.0)"), std::string_view::npos);
}

TEST(GlGbufferShadersTest, EveryGles300ShaderIsValidGlslEs300) {
  if (!have_glslang())
    GTEST_SKIP() << "glslangValidator not on PATH";
  auto dir = std::filesystem::temp_directory_path() /
             ("genie_gles_shaders_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::create_directories(dir);
  for (const auto& s : kShaders) {
    auto path = dir / s.file_name;
    std::ofstream(path) << shaders::to_gles300(s.source);
    std::string cmd = "glslangValidator \"" + path.string() + "\"";
#if defined(_WIN32)
    cmd += " >NUL 2>&1";
#else
    cmd += " >/dev/null 2>&1";
#endif
    EXPECT_EQ(std::system(cmd.c_str()), 0) << s.file_name << " is not valid GLSL ES 3.00";
  }
  std::filesystem::remove_all(dir);
}
