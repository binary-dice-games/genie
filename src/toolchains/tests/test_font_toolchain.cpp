// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/font_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <fstream>

namespace toolchains = bdg::genie::toolchains;

namespace {

class FontToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("font_src");
    output_dir = toolchains::test::make_temp_dir("font_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  bool bake(const std::string& bytes, const std::string& file = "f.ttf") {
    auto src = dir / file;
    std::ofstream(src, std::ios::binary | std::ios::trunc) << bytes;
    toolchains::toolchain_input input{"face", nullptr, {{"font", src}}, output_dir};
    outputs.clear();
    return toolchains::font_toolchain{}.process(input, outputs, error);
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(FontToolchainTest, CopiesAValidFontKeepingItsExtension) {
  ASSERT_TRUE(bake(std::string("\0\1\0\0rest", 8))) << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "face.ttf");
  EXPECT_EQ(std::filesystem::file_size(outputs[0]), 8u);
  ASSERT_TRUE(bake("OTTOdata", "g.otf")) << error;
  EXPECT_TRUE(std::filesystem::exists(output_dir / "face.otf"));
}

TEST_F(FontToolchainTest, RejectsNonFontsAndMissingSource) {
  EXPECT_FALSE(bake("not a font"));
  EXPECT_NE(error.find("not a TrueType"), std::string::npos);
  toolchains::toolchain_input input{"face", nullptr, {}, output_dir};
  EXPECT_FALSE(toolchains::font_toolchain{}.process(input, outputs, error));
}
