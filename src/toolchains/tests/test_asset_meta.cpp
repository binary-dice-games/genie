// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <fstream>

namespace toolchains = bdg::genie::toolchains;

namespace {

struct AssetMetaTest : public ::testing::Test {
  std::filesystem::path dir;

  void SetUp() override {
    dir = toolchains::test::make_temp_dir(
        ::testing::UnitTest::GetInstance()->current_test_info()->name());
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }

  std::filesystem::path write(
      const std::string& name,
      const std::string& contents) {
    auto p = dir / name;
    std::ofstream f(p, std::ios::trunc);
    f << contents;
    return p;
  }
};

} // namespace

TEST_F(AssetMetaTest, ParsesValidMetaWithExplicitOutputName) {
  auto p = write("a.meta", R"({
    "toolchain": "shader",
    "sources": [{"role": "fragment", "path": "a.frag.glsl"}],
    "output_name": "custom_name"
  })");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  ASSERT_TRUE(meta.has_value()) << error;
  EXPECT_EQ(meta->toolchain, "shader");
  ASSERT_EQ(meta->sources.size(), 1u);
  EXPECT_EQ(meta->sources[0].role, "fragment");
  EXPECT_EQ(meta->sources[0].relative_path, "a.frag.glsl");
  EXPECT_EQ(meta->output_name, "custom_name");
  ASSERT_NE(meta->raw, nullptr);
}

TEST_F(AssetMetaTest, DefaultsOutputNameToMetaStem) {
  auto p = write("demo_tint.meta", R"({
    "toolchain": "shader",
    "sources": [{"role": "fragment", "path": "x.glsl"}]
  })");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  ASSERT_TRUE(meta.has_value()) << error;
  EXPECT_EQ(meta->output_name, "demo_tint");
}

TEST_F(AssetMetaTest, ParsesMultipleSourceRoles) {
  auto p = write("multi.meta", R"({
    "toolchain": "shader",
    "sources": [
      {"role": "fragment", "path": "f.glsl"},
      {"role": "fragment_es300", "path": "f.es300.glsl"}
    ]
  })");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  ASSERT_TRUE(meta.has_value()) << error;
  ASSERT_EQ(meta->sources.size(), 2u);
  EXPECT_EQ(meta->sources[0].role, "fragment");
  EXPECT_EQ(meta->sources[1].role, "fragment_es300");
}

TEST_F(AssetMetaTest, MissingToolchainFails) {
  auto p = write("bad.meta", R"({
    "sources": [{"role": "fragment", "path": "a.glsl"}]
  })");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
  EXPECT_FALSE(error.empty());
}

TEST_F(AssetMetaTest, MissingSourcesFails) {
  auto p = write("bad.meta", R"({"toolchain": "shader"})");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
  EXPECT_FALSE(error.empty());
}

TEST_F(AssetMetaTest, EmptySourcesArrayFails) {
  auto p = write("bad.meta", R"({"toolchain": "shader", "sources": []})");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
}

TEST_F(AssetMetaTest, SourceEntryMissingRoleFails) {
  auto p = write(
      "bad.meta",
      R"({"toolchain": "shader", "sources": [{"path": "a.glsl"}]})");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
  EXPECT_FALSE(error.empty());
}

TEST_F(AssetMetaTest, SourceEntryMissingPathFails) {
  auto p = write(
      "bad.meta",
      R"({"toolchain": "shader", "sources": [{"role": "fragment"}]})");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
}

TEST_F(AssetMetaTest, UnreadableFileFails) {
  std::string error;
  auto meta = toolchains::parse_asset_meta(dir / "does_not_exist.meta", error);
  EXPECT_FALSE(meta.has_value());
  EXPECT_FALSE(error.empty());
}

TEST_F(AssetMetaTest, InvalidJsonFails) {
  auto p = write("bad.meta", "not json{{{");

  std::string error;
  auto meta = toolchains::parse_asset_meta(p, error);
  EXPECT_FALSE(meta.has_value());
  EXPECT_FALSE(error.empty());
}
