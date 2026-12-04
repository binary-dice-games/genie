// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/copy_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <fstream>
#include <iterator>

namespace toolchains = bdg::genie::toolchains;

namespace {

class CopyToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("copy_src");
    output_dir = toolchains::test::make_temp_dir("copy_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  bool bake(const std::string& bytes, const std::string& file) {
    auto src = dir / file;
    std::ofstream(src, std::ios::binary | std::ios::trunc) << bytes;
    toolchains::toolchain_input input{"baked", nullptr, {{"file", src}}, output_dir};
    outputs.clear();
    return toolchains::copy_toolchain{}.process(input, outputs, error);
  }

  static std::string read(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(CopyToolchainTest, CopiesBytesUnchangedKeepingTheExtension) {
  const std::string bytes("RIFF\0\1\2\3WAVEdata", 16);
  ASSERT_TRUE(bake(bytes, "click.wav")) << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "baked.wav");
  EXPECT_EQ(read(outputs[0]), bytes);
}

TEST_F(CopyToolchainTest, OverwritesAPreviousBake) {
  ASSERT_TRUE(bake("first", "level.scene")) << error;
  ASSERT_TRUE(bake("second", "level.scene")) << error;
  EXPECT_EQ(read(output_dir / "baked.scene"), "second");
}

TEST_F(CopyToolchainTest, RejectsMissingRoleAndDirectorySource) {
  toolchains::toolchain_input no_role{"baked", nullptr, {}, output_dir};
  EXPECT_FALSE(toolchains::copy_toolchain{}.process(no_role, outputs, error));
  EXPECT_NE(error.find("\"file\""), std::string::npos);

  toolchains::toolchain_input dir_source{"baked", nullptr, {{"file", dir}}, output_dir};
  EXPECT_FALSE(toolchains::copy_toolchain{}.process(dir_source, outputs, error));
  EXPECT_NE(error.find("regular file"), std::string::npos);
}

TEST_F(CopyToolchainTest, RefusesSourcesThatBakeToBinaryElsewhere) {
  for (const char* file : {"map.json", "map.yaml", "crate.prefab", "wood.material"}) {
    EXPECT_FALSE(bake("{}", file)) << file;
    EXPECT_NE(error.find(file), std::string::npos) << error;
    EXPECT_TRUE(outputs.empty());
  }
}
