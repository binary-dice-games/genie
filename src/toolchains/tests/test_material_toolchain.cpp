// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/material_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <fstream>
#include <iterator>

namespace toolchains = bdg::genie::toolchains;
using namespace bdg::bison;

namespace {

class MaterialToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = toolchains::test::make_temp_dir("material_src");
    output_dir = toolchains::test::make_temp_dir("material_out");
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  /// Runs the toolchain over @p source_json; returns success.
  bool bake(const std::string& source_json) {
    auto src = dir / "m.material";
    std::ofstream(src, std::ios::trunc) << source_json;
    toolchains::toolchain_input input{"m", nullptr, {{"material", src}}, output_dir};
    outputs.clear();
    error.clear();
    return toolchains::material_toolchain{}.process(input, outputs, error);
  }

  std::string baked_text() {
    std::ifstream f(output_dir / "m.mat");
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(MaterialToolchainTest, BakedFileRoundTripsThroughJson) {
  ASSERT_TRUE(bake(R"({"image": "textures/a.atlas#x", "color": [0.5, 1, 0, 1],
                       "shader_name": "shaders/s.shader.json"})")) << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "m.mat");

  auto baked = extensions::from_json(baked_text());
  ASSERT_TRUE(baked);
  EXPECT_EQ(baked->get_as<std::string>("image"_key, ""), "textures/a.atlas#x");
  EXPECT_EQ(baked->get_as<std::string>("shader_name"_key, ""), "shaders/s.shader.json");
  auto color = baked->get_as<std::vector<float>>("color"_key, {});
  ASSERT_EQ(color.size(), 4u);
  EXPECT_FLOAT_EQ(color[0], 0.5f);
}

TEST_F(MaterialToolchainTest, MissingKeysGetDefaults) {
  ASSERT_TRUE(bake("{}")) << error;
  auto baked = extensions::from_json(baked_text());
  ASSERT_TRUE(baked);
  EXPECT_EQ(baked->get_as<std::string>("image"_key, "x"), "");
  EXPECT_EQ(baked->get_as<std::vector<float>>("color"_key, {}).size(), 4u);
}

TEST_F(MaterialToolchainTest, RejectsMalformedSources) {
  EXPECT_FALSE(bake("{not json"));
  EXPECT_FALSE(bake(R"({"image": 3})"));
  EXPECT_FALSE(bake(R"({"color": [1, 2, 3]})"));
  EXPECT_FALSE(bake(R"({"color": "red"})"));
  EXPECT_NE(error.find("color"), std::string::npos);
}

TEST_F(MaterialToolchainTest, MissingSourceRoleFails) {
  toolchains::toolchain_input input{"m", nullptr, {}, output_dir};
  std::string err;
  EXPECT_FALSE(toolchains::material_toolchain{}.process(input, outputs, err));
  EXPECT_FALSE(err.empty());
}

TEST_F(MaterialToolchainTest, EmissiveIsBakedAndDefaultsToZero) {
  ASSERT_TRUE(bake(R"({"emissive": 0.25})")) << error;
  EXPECT_FLOAT_EQ(extensions::from_json(baked_text())->get_as<float>("emissive"_key, -1.0f), 0.25f);
  ASSERT_TRUE(bake(R"({"emissive": 1})")) << error; // JSON integer accepted
  EXPECT_FLOAT_EQ(extensions::from_json(baked_text())->get_as<float>("emissive"_key, -1.0f), 1.0f);
  ASSERT_TRUE(bake("{}")) << error;
  EXPECT_FLOAT_EQ(extensions::from_json(baked_text())->get_as<float>("emissive"_key, -1.0f), 0.0f);
}

TEST_F(MaterialToolchainTest, RejectsOutOfRangeOrNonNumericEmissive) {
  EXPECT_FALSE(bake(R"({"emissive": 1.5})"));
  EXPECT_NE(error.find("emissive"), std::string::npos);
  EXPECT_FALSE(bake(R"({"emissive": "bright"})"));
  EXPECT_NE(error.find("emissive"), std::string::npos);
}
