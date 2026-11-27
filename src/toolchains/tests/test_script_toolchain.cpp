// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/script_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <fstream>

namespace toolchains = bdg::genie::toolchains;

namespace {

class ScriptToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("script_src");
    output_dir = toolchains::test::make_temp_dir("script_out");
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  bool bake(const std::string& text) {
    auto src = dir / "door.py";
    std::ofstream(src, std::ios::binary | std::ios::trunc) << text;
    toolchains::toolchain_input input{
        "door", nullptr, {{"script", src}}, output_dir};
    outputs.clear();
    return toolchains::script_toolchain{}.process(input, outputs, error);
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(ScriptToolchainTest, CopiesAValidScript) {
  ASSERT_TRUE(
      bake("from genie import Behaviour\nclass Door(Behaviour):\n    pass\n"))
      << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "door.py");
}

TEST_F(ScriptToolchainTest, SyntaxErrorFailsBakeWithLocation) {
  EXPECT_FALSE(bake("def open_door(:\n    pass\n"));
  EXPECT_NE(error.find("SyntaxError"), std::string::npos);
  EXPECT_NE(error.find("door.py"), std::string::npos);
  EXPECT_TRUE(outputs.empty());
}

TEST_F(ScriptToolchainTest, RejectsInvalidUtf8AndMissingSource) {
  EXPECT_FALSE(bake(std::string("x = '\xff'\n")));
  EXPECT_NE(error.find("UTF-8"), std::string::npos);
  toolchains::toolchain_input input{"door", nullptr, {}, output_dir};
  EXPECT_FALSE(toolchains::script_toolchain{}.process(input, outputs, error));
}
