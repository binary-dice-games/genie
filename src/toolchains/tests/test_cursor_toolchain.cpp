// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_cursor.hpp"
#include "src/baked/baked_file.hpp"
#include "src/toolchains/cursor_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <stb_image_write.h>

#include <cstdint>
#include <fstream>

namespace toolchains = bdg::genie::toolchains;
namespace baked = bdg::genie::baked;

namespace {

class CursorToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("cursor_src");
    output_dir = toolchains::test::make_temp_dir("cursor_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  /// A @p w x @p h PNG whose red counts its pixels up from @p first.
  std::filesystem::path png(const std::string& name, int w, int h, uint8_t first = 0) {
    std::vector<uint8_t> rgba;
    for (int i = 0; i < w * h; ++i)
      rgba.insert(rgba.end(), {static_cast<uint8_t>(first + i), 0, 0, 255});
    const auto path = dir / name;
    std::filesystem::create_directories(path.parent_path());
    stbi_write_png(path.string().c_str(), w, h, 4, rgba.data(), w * 4);
    return path;
  }

  bool bake(const std::filesystem::path& images, const std::string& meta) {
    const auto meta_path = dir / "hand.cursor.meta";
    std::ofstream(meta_path, std::ios::trunc) << meta;
    toolchains::toolchain_input input{"hand", nullptr, {{"images", images}}, output_dir};
    input.meta_path = meta_path;
    outputs.clear();
    error.clear();
    if (!toolchains::cursor_toolchain{}.process(input, outputs, error))
      return false;
    const auto bytes = baked::read_file(outputs.at(0));
    data = baked::decode_cursor(bytes.data(), bytes.size());
    return true;
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
  baked::cursor_data data;
};

} // namespace

TEST_F(CursorToolchainTest, OneImageIsAStillCursor) {
  ASSERT_TRUE(bake(png("hand.png", 3, 2), R"({"hotspot_px": [1, 0]})")) << error;
  EXPECT_EQ(outputs[0], output_dir / "hand.cursor");
  EXPECT_EQ(data.width, 3);
  EXPECT_EQ(data.height, 2);
  EXPECT_EQ(data.hotspot_x, 1);
  EXPECT_EQ(data.hotspot_y, 0);
  ASSERT_EQ(data.frames.size(), 1u);
  EXPECT_EQ(data.frames[0].size(), 24u);
}

TEST_F(CursorToolchainTest, AFolderIsAnAnimationInTheOrderOfTheNames) {
  png("wait/wait_02.png", 2, 2, 20);
  png("wait/wait_01.png", 2, 2, 10);
  ASSERT_TRUE(bake(dir / "wait", R"({"frame_rate": 4, "loop": false})")) << error;
  ASSERT_EQ(data.frames.size(), 2u);
  EXPECT_EQ(data.frames[0][0], 10);
  EXPECT_EQ(data.frames[1][0], 20);
  EXPECT_FLOAT_EQ(data.frame_rate, 4.0f);
  EXPECT_FALSE(data.loop);
}

TEST_F(CursorToolchainTest, ScaleRepeatsPixelsAndMovesTheHotspot) {
  ASSERT_TRUE(bake(png("hand.png", 2, 1, 7), R"({"scale": 2, "hotspot_px": [1, 0]})")) << error;
  EXPECT_EQ(data.width, 4);
  EXPECT_EQ(data.height, 2);
  EXPECT_EQ(data.hotspot_x, 2);
  std::string reds;
  for (size_t i = 0; i < data.frames[0].size(); i += 4)
    reds += data.frames[0][i];
  EXPECT_EQ(reds, "\7\7\10\10\7\7\10\10");
}

TEST_F(CursorToolchainTest, ErrorsNameTheProblem) {
  const auto image = png("hand.png", 2, 2);
  EXPECT_FALSE(bake(image, R"({"hotspot_px": [2, 0]})"));
  EXPECT_NE(error.find("hotspot"), std::string::npos) << error;
  EXPECT_FALSE(bake(image, R"({"scale": 0})"));
  EXPECT_NE(error.find("scale"), std::string::npos) << error;
  EXPECT_FALSE(bake(image, R"({"frame_rate": 0})"));
  EXPECT_NE(error.find("frame_rate"), std::string::npos) << error;
  png("mixed/a.png", 2, 2);
  png("mixed/b.png", 3, 2);
  EXPECT_FALSE(bake(dir / "mixed", "{}"));
  EXPECT_NE(error.find("same size"), std::string::npos) << error;
  EXPECT_FALSE(bake(png("big.png", 200, 1), R"({"scale": 2})"));
  EXPECT_NE(error.find("256"), std::string::npos) << error;
}
