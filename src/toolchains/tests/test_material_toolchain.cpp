// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_material.hpp"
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

  bdg::genie::baked::material_data baked() {
    const auto bytes = bdg::genie::baked::read_file(output_dir / "m.mat");
    return bdg::genie::baked::decode_material(bytes.data(), bytes.size());
  }

  std::filesystem::path dir, output_dir;
  std::vector<std::filesystem::path> outputs;
  std::string error;
};

} // namespace

TEST_F(MaterialToolchainTest, BakedFileRoundTripsThroughJson) {
  ASSERT_TRUE(bake(R"({"image": "textures/a.atlas#x", "color": [0.5, 1, 0, 1],
                       "shader_name": "shaders/s.shader"})")) << error;
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(outputs[0], output_dir / "m.mat");

  const auto data = baked();
  EXPECT_EQ(data.image, "textures/a.atlas#x");
  EXPECT_EQ(data.shader_name, "shaders/s.shader");
  EXPECT_FLOAT_EQ(data.color[0], 0.5f);
  EXPECT_FLOAT_EQ(data.color[1], 1.0f);
  // Binary, not JSON (spec/40_binary_baked_assets).
  const auto bytes = bdg::genie::baked::read_file(output_dir / "m.mat");
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "GMAT");
}

TEST_F(MaterialToolchainTest, SourceJsonRoundTrips) {
  bdg::genie::baked::material_data data;
  data.image = "a.atlas#b";
  data.color = {0.25f, 0.5f, 0.75f, 1.0f};
  data.shader_name = "s.shader";
  data.emissive = 0.5f;
  EXPECT_EQ(bdg::genie::baked::material_from_json(bdg::genie::baked::material_to_json(data)), data);
  const auto bytes = bdg::genie::baked::encode_material(data);
  EXPECT_EQ(bdg::genie::baked::decode_material(bytes.data(), bytes.size()), data);
}

TEST_F(MaterialToolchainTest, StaleOrForeignBakedFilesAreRejected) {
  auto bytes = bdg::genie::baked::encode_material({});
  auto wrong_version = bytes;
  wrong_version[4] = 99;
  EXPECT_THROW(bdg::genie::baked::decode_material(wrong_version.data(), wrong_version.size()),
      bdg::genie::baked::baked_error);
  EXPECT_THROW(bdg::genie::baked::decode_material(bytes.data(), bytes.size() - 2), bdg::genie::baked::baked_error);
  auto anim = bytes;
  anim[1] = 'A';
  EXPECT_THROW(bdg::genie::baked::decode_material(anim.data(), anim.size()), bdg::genie::baked::baked_error);
}

TEST_F(MaterialToolchainTest, MissingKeysGetDefaults) {
  ASSERT_TRUE(bake("{}")) << error;
  EXPECT_EQ(baked(), bdg::genie::baked::material_data{});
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
  EXPECT_FLOAT_EQ(baked().emissive, 0.25f);
  ASSERT_TRUE(bake(R"({"emissive": 1})")) << error; // JSON integer accepted
  EXPECT_FLOAT_EQ(baked().emissive, 1.0f);
  ASSERT_TRUE(bake("{}")) << error;
  EXPECT_FLOAT_EQ(baked().emissive, 0.0f);
}

TEST_F(MaterialToolchainTest, RejectsOutOfRangeOrNonNumericEmissive) {
  EXPECT_FALSE(bake(R"({"emissive": 1.5})"));
  EXPECT_NE(error.find("emissive"), std::string::npos);
  EXPECT_FALSE(bake(R"({"emissive": "bright"})"));
  EXPECT_NE(error.find("emissive"), std::string::npos);
}
