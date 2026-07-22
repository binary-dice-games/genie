// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/font_asset.hpp"
#include "src/assets/material_asset.hpp"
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
  EXPECT_FLOAT_EQ((*mat)["r"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*mat)["g"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*mat)["b"_key].as<float>(), 1.0f);
  EXPECT_FLOAT_EQ((*mat)["a"_key].as<float>(), 1.0f);
}

TEST_F(AssetClassesTest, MaterialAssetTextureFieldAcceptsTextureAsset) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  auto tex = dynamic::instantiate<genie::texture_asset>("genie"_key, "TextureAsset"_key);

  (*mat)["texture"_key] = tex;

  ASSERT_TRUE((*mat)["texture"_key].is<dynamic_ptr>());
  auto* stored_tex = dynamic_cast<genie::texture_asset*>((*mat)["texture"_key].as<dynamic_ptr>().get());
  EXPECT_NE(stored_tex, nullptr);
}

TEST_F(AssetClassesTest, MaterialAssetNormalAndDepthTexturesDefaultToNull) {
  // Like "texture" (see the dynamic_ptr default-construction note on
  // dynamic_ptr(key_t klass = 0U) in bison_common.hpp), a fresh field{
  // dynamic_ptr{}, ...} default is a non-null pointer to an empty, plain
  // (class-0) dynamic -- not a null shared_ptr. render_viewport_deferred()
  // (and render_viewport_forward()'s identical "texture" handling) detects
  // "unset" via dynamic_cast<texture_asset*> failing on that plain dynamic,
  // not via null-checking the dynamic_ptr itself -- so that's what this test
  // asserts too, matching the actual "is this set" convention used
  // everywhere else in this codebase.
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  ASSERT_NE(mat, nullptr);
  EXPECT_EQ(dynamic_cast<genie::texture_asset*>((*mat)["normal_texture"_key].as<dynamic_ptr>().get()), nullptr);
  EXPECT_EQ(dynamic_cast<genie::texture_asset*>((*mat)["depth_texture"_key].as<dynamic_ptr>().get()), nullptr);
}

TEST_F(AssetClassesTest, MaterialAssetNormalAndDepthTextureFieldsAcceptTextureAsset) {
  auto mat = dynamic::instantiate<genie::material_asset>("genie"_key, "MaterialAsset"_key);
  auto normal_tex = dynamic::instantiate<genie::texture_asset>("genie"_key, "TextureAsset"_key);
  auto depth_tex = dynamic::instantiate<genie::texture_asset>("genie"_key, "TextureAsset"_key);

  (*mat)["normal_texture"_key] = normal_tex;
  (*mat)["depth_texture"_key] = depth_tex;

  auto* stored_normal = dynamic_cast<genie::texture_asset*>((*mat)["normal_texture"_key].as<dynamic_ptr>().get());
  auto* stored_depth = dynamic_cast<genie::texture_asset*>((*mat)["depth_texture"_key].as<dynamic_ptr>().get());
  EXPECT_NE(stored_normal, nullptr);
  EXPECT_NE(stored_depth, nullptr);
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
