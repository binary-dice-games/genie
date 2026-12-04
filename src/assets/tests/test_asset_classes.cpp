// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/font_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

// register_engine_classes() is idempotent and safe to call from every test
// in this binary regardless of ordering (gtest_discover_tests runs each TEST
// in its own process, but within a process the registry is process-global).
class AssetClassesTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

} // namespace

// ── Registration ─────────────────────────────────────────────────────────────

TEST_F(AssetClassesTest, RegistrationIsIdempotent) {
  EXPECT_NO_THROW(genie::register_engine_classes());
  EXPECT_NO_THROW(genie::register_engine_classes());
}

// ── asset ─────────────────────────────────────────────────────────────────────

TEST_F(AssetClassesTest, InstantiateAssetDefaultsToUnloadedState) {
  dynamic obj = dynamic::instantiate("genie"_key, "Asset"_key);
  EXPECT_EQ(obj["state"_key].as<bdg::bison::key_t>().id, "unloaded"_key.id);
}

// ── texture_asset ─────────────────────────────────────────────────────────────

TEST_F(AssetClassesTest, TextureAssetHasStringPathField) {
  auto tex = dynamic::instantiate<genie::texture_asset>("genie"_key, "TextureAsset"_key);
  ASSERT_NE(tex, nullptr);
  EXPECT_TRUE((*tex)["path"_key].is<std::string>());
}

TEST_F(AssetClassesTest, TextureAssetClonePreservesConcreteType) {
  auto tex = dynamic::instantiate<genie::texture_asset>("genie"_key, "TextureAsset"_key);
  (*tex)["path"_key] = std::string{"sprites/hero.png"};

  dynamic_ptr cloned = tex->clone_ptr();
  auto* cloned_tex = dynamic_cast<genie::texture_asset*>(cloned.get());
  ASSERT_NE(cloned_tex, nullptr);
  EXPECT_EQ((*cloned_tex)["path"_key].as<std::string>(), "sprites/hero.png");
}

// ── material_asset ────────────────────────────────────────────────────────────

TEST_F(AssetClassesTest, MaterialAssetTintDefaultsToOne) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  ASSERT_NE(mat, nullptr);
  genie::color4 tint = static_cast<genie::color4>(genie::color4_field_view((*mat)["color"_key]));
  EXPECT_FLOAT_EQ(tint.r, 1.0f);
  EXPECT_FLOAT_EQ(tint.g, 1.0f);
  EXPECT_FLOAT_EQ(tint.b, 1.0f);
  EXPECT_FLOAT_EQ(tint.a, 1.0f);
}

TEST_F(AssetClassesTest, MaterialAssetImageFieldDefaultsToEmpty) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  ASSERT_NE(mat, nullptr);
  EXPECT_TRUE((*mat)["image"_key].is<std::string>());
  EXPECT_EQ((*mat)["image"_key].as<std::string>(), "");
  EXPECT_EQ(mat->image_name(), "");
  EXPECT_EQ(mat->atlas_path(), "");
}

TEST_F(AssetClassesTest, MaterialAssetImageFieldSplitsIntoAtlasPathAndImageName) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  (*mat)["image"_key] = std::string{"textures/props.atlas#chair"};
  EXPECT_EQ(mat->atlas_path(), "textures/props.atlas");
  EXPECT_EQ(mat->image_name(), "chair");
}

TEST_F(AssetClassesTest, MaterialAssetMalformedImageFieldYieldsEmptyParts) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  (*mat)["image"_key] = std::string{"textures/props.atlas"}; // no '#'
  EXPECT_EQ(mat->atlas_path(), "");
  EXPECT_EQ(mat->image_name(), "");
}

// ── material_asset: .mat files ───────────────────────────────────────────────

namespace {

// Writes @p text to a per-test temp file and loads it into a fresh material.
std::shared_ptr<genie::material_asset> load_mat(
    const std::string& text,
    bool* ok) {
  auto dir = std::filesystem::temp_directory_path() /
      ("genie_mat_" +
       std::string(
           ::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::create_directories(dir);
  auto path = dir / "m.mat";
  std::ofstream(path, std::ios::binary) << text;
  auto mat = dynamic::instantiate<genie::material_asset>(
      "genie"_key, "MaterialAsset"_key);
  {
    auto lk = mat->write_lock(); // as asset_manager's loader holds it
    *ok = mat->load_contents(path);
  }
  std::filesystem::remove_all(dir);
  return mat;
}

} // namespace

TEST_F(AssetClassesTest, MaterialAssetLoadsFieldsFromMatFile) {
  bool ok = false;
  auto mat = load_mat(genie::test::baked_material(
      R"({"image": "textures/demo.atlas#Genie", "color": [0.5, 0.25, 1.0, 0.75], "shader_name": "s.shader"})"),
      &ok);
  ASSERT_TRUE(ok);
  EXPECT_EQ(mat->atlas_path(), "textures/demo.atlas");
  EXPECT_EQ(mat->image_name(), "Genie");
  EXPECT_EQ((*mat)["shader_name"_key].as<std::string>(), "s.shader");
  genie::color4 tint =
      static_cast<genie::color4>(genie::color4_field_view((*mat)["color"_key]));
  EXPECT_FLOAT_EQ(tint.r, 0.5f);
  EXPECT_FLOAT_EQ(tint.g, 0.25f);
  EXPECT_FLOAT_EQ(tint.b, 1.0f);
  EXPECT_FLOAT_EQ(tint.a, 0.75f);
}

TEST_F(
    AssetClassesTest,
    MaterialAssetMatFileAcceptsIntegerColorAndKeepsDefaults) {
  bool ok = false;
  auto mat = load_mat(genie::test::baked_material(R"({"color": [0, 1, 0, 1]})"), &ok);
  ASSERT_TRUE(ok);
  EXPECT_EQ((*mat)["image"_key].as<std::string>(), "");
  genie::color4 tint =
      static_cast<genie::color4>(genie::color4_field_view((*mat)["color"_key]));
  EXPECT_FLOAT_EQ(tint.r, 0.0f);
  EXPECT_FLOAT_EQ(tint.g, 1.0f);
}

TEST_F(AssetClassesTest, MaterialAssetRejectsMalformedMatFile) {
  bool ok = true;
  load_mat("not a baked material", &ok);
  EXPECT_FALSE(ok);
  // JSON is a source format, never a baked .mat.
  load_mat(R"({"color": [1, 1, 1, 1]})", &ok);
  EXPECT_FALSE(ok);
  load_mat("", &ok);
  EXPECT_FALSE(ok);
  auto truncated = genie::test::baked_material(R"({"color": [1, 1, 1, 1]})");
  truncated.pop_back();
  load_mat(truncated, &ok);
  EXPECT_FALSE(ok);
}

TEST_F(AssetClassesTest, MaterialAssetSaveContentsRoundTrips) {
  auto dir = std::filesystem::temp_directory_path() /
      ("genie_mat_save_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  auto src = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  (*src)["image"_key] = std::string{"a.atlas#b"};
  (*src)["emissive"_key] = 0.5f;
  src->set_color(genie::color4{0.1f, 0.2f, 0.3f, 0.4f});
  ASSERT_TRUE(src->save_contents(dir / "m.mat"));
  ASSERT_TRUE(src->save_source(dir / "m.material"));
  std::ifstream in(dir / "m.material");
  const std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_EQ(bdg::genie::baked::material_from_json(source), src->to_data());

  auto dst = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  {
    auto lk = dst->write_lock();
    ASSERT_TRUE(dst->load_contents(dir / "m.mat"));
  }
  EXPECT_EQ(dst->to_data(), src->to_data());
  std::filesystem::remove_all(dir);
}

// ── font_asset ────────────────────────────────────────────────────────────────

TEST_F(AssetClassesTest, FontAssetHasPathAndSizeFields) {
  auto font = dynamic::instantiate<genie::font_asset>("genie"_key, "FontAsset"_key);
  ASSERT_NE(font, nullptr);
  EXPECT_TRUE((*font)["path"_key].is<std::string>());
  EXPECT_TRUE((*font)["size"_key].is<float>());
}

TEST_F(AssetClassesTest, FontAssetSizeDefaultsToSixteen) {
  auto font = dynamic::instantiate<genie::font_asset>("genie"_key, "FontAsset"_key);
  ASSERT_NE(font, nullptr);
  EXPECT_FLOAT_EQ((*font)["size"_key].as<float>(), 16.0f);
}

TEST_F(AssetClassesTest, FontAssetClonePreservesConcreteType) {
  auto font = dynamic::instantiate<genie::font_asset>("genie"_key, "FontAsset"_key);
  (*font)["path"_key] = std::string{"fonts/roboto.ttf"};
  (*font)["size"_key] = 24.0f;

  dynamic_ptr cloned = font->clone_ptr();
  auto* cloned_font = dynamic_cast<genie::font_asset*>(cloned.get());
  ASSERT_NE(cloned_font, nullptr);
  EXPECT_EQ((*cloned_font)["path"_key].as<std::string>(), "fonts/roboto.ttf");
  EXPECT_FLOAT_EQ((*cloned_font)["size"_key].as<float>(), 24.0f);
}
