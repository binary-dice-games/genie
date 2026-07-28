// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/font_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/server/genie_registry.hpp"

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
