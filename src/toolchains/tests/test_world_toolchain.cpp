// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/tests/test_support.hpp"
#include "src/toolchains/world_toolchain.hpp"

#include <fstream>
#include <iterator>

namespace genie = bdg::genie;
namespace toolchains = bdg::genie::toolchains;

namespace {

class WorldToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("world_src");
    output_dir = toolchains::test::make_temp_dir("world_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  bool bake(const std::string& json) {
    const auto src = dir / "main.world";
    std::ofstream(src, std::ios::binary | std::ios::trunc) << json;
    toolchains::toolchain_input input{"main", nullptr, {{"world", src}}, output_dir};
    outputs.clear();
    return toolchains::world_toolchain{}.process(input, outputs, error);
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(WorldToolchainTest, BakesABinaryWorld) {
  const std::string json = R"({"scenes": [{"scene": "a.scene", "position": [64, 0], "size": [320, 180]}]})";
  ASSERT_TRUE(bake(json)) << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "main.world");
  std::ifstream in(outputs[0], std::ios::binary);
  const std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
  EXPECT_EQ(genie::decode_world(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
      genie::world_from_json(json));
}

TEST_F(WorldToolchainTest, RejectsAnInvalidWorld) {
  EXPECT_FALSE(bake(R"({"scenes": [{"scene": "a.scene", "size": [0, 180]}]})"));
  EXPECT_FALSE(error.empty());
  EXPECT_TRUE(outputs.empty());
}
