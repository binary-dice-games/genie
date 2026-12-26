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

TEST_F(AssetMetaTest, ImportSectionWithAndWithoutAToolchain) {
  const std::string section = R"("import": {"importer": "aseprite", "sources": ["../art/a.ase"], "options": {"fps": 8}})";
  std::string error;
  auto meta = toolchains::parse_asset_meta(write("a.meta", "{" + section + "}"), error);
  ASSERT_TRUE(meta.has_value()) << error;
  ASSERT_TRUE(meta->import_section.has_value());
  EXPECT_EQ(meta->import_section->importer, "aseprite");
  EXPECT_EQ(meta->import_section->sources, std::vector<std::string>{"../art/a.ase"});
  EXPECT_EQ(meta->import_section->options, R"({"fps":8})");
  EXPECT_TRUE(meta->toolchain.empty());
  EXPECT_TRUE(meta->sources.empty());

  meta = toolchains::parse_asset_meta(
      write("b.meta", R"({"toolchain": "copy", "sources": [{"role": "file", "path": "b"}], )" + section + "}"), error);
  ASSERT_TRUE(meta.has_value()) << error;
  EXPECT_TRUE(meta->import_section.has_value());
  EXPECT_EQ(meta->toolchain, "copy");

  // Half an asset is still a mistake.
  EXPECT_FALSE(toolchains::parse_asset_meta(write("c.meta", R"({"toolchain": "copy", )" + section + "}"), error));
}

TEST_F(AssetMetaTest, MalformedImportSectionsFail) {
  for (const char* section : {"1", "{}", R"({"importer": "x"})", R"({"importer": "x", "sources": []})",
           R"({"importer": "x", "sources": [1]})", R"({"sources": ["a"]})",
           R"({"importer": "x", "sources": ["a"], "options": []})", R"({"importer": "x", "sources": ["a"], "option": {}})"}) {
    std::string error;
    EXPECT_FALSE(toolchains::parse_asset_meta(write("bad.meta", std::string{R"({"import": )"} + section + "}"), error))
        << section;
    EXPECT_NE(error.find("import"), std::string::npos) << error;
  }
}
