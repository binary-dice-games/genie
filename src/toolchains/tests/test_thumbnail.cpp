// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/font_toolchain.hpp"
#include "src/toolchains/material_toolchain.hpp"
#include "src/toolchains/tests/test_support.hpp"
#include "src/toolchains/thumbnail.hpp"

#include <stb_image.h>

#include <fstream>

namespace toolchains = bdg::genie::toolchains;

namespace {

/// A fake toolchain that can render a (solid red) thumbnail.
class thumbnail_toolchain : public toolchains::test::fake_toolchain {
 public:
  thumbnail_toolchain() : fake_toolchain("thumb") {}
  bool make_thumbnail(const toolchains::toolchain_input&, toolchains::thumbnail_image& out) const override {
    out.width = 4;
    out.height = 4;
    out.rgba.assign(4 * 4 * 4, 0);
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
      out.rgba[i] = 255;
      out.rgba[i + 3] = 255;
    }
    return true;
  }
};

class no_thumbnail_toolchain : public thumbnail_toolchain {
 public:
  std::string name() const override {
    return "plain";
  }
  bool supports_thumbnail() const override {
    return false;
  }
};

struct ThumbnailTest : public ::testing::Test {
  std::filesystem::path assets_dir, output_dir;
  toolchains::toolchain_registry registry;

  void SetUp() override {
    assets_dir = toolchains::test::make_temp_dir("thumb_assets");
    output_dir = toolchains::test::make_temp_dir("thumb_out");
    registry.register_toolchain(std::make_shared<thumbnail_toolchain>());
    registry.register_toolchain(std::make_shared<no_thumbnail_toolchain>());
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(assets_dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  /// Writes a.meta (+ a.src) for @p toolchain with @p extra meta fields.
  void write_asset(const std::string& toolchain = "thumb", const std::string& extra = "") {
    std::ofstream(assets_dir / "a.src") << "x";
    std::ofstream(assets_dir / "a.meta")
        << "{\"toolchain\": \"" << toolchain << "\", \"sources\": [{\"role\": \"s\", \"path\": \"a.src\"}]" << extra
        << "}";
  }
  bool run_ok() {
    toolchains::asset_processor_options options;
    options.assets_dir = assets_dir;
    options.output_dir = output_dir;
    options.worker_count = 2;
    auto results = toolchains::asset_processor(std::move(options), registry).run();
    return results.size() == 1 && results[0].success;
  }
  std::filesystem::path sidecar() const {
    return output_dir / "a.fake.thumbnail.png";
  }
};

bool is_png_of_size(const std::filesystem::path& p, int w, int h) {
  int x = 0, y = 0, n = 0;
  unsigned char* px = stbi_load(p.string().c_str(), &x, &y, &n, 4);
  if (!px)
    return false;
  stbi_image_free(px);
  return x == w && y == h;
}

} // namespace

// ── asset_meta "thumbnail" flag ───────────────────────────────────────────────

TEST_F(ThumbnailTest, MetaThumbnailDefaultsToTrue) {
  write_asset();
  std::string error;
  auto meta = toolchains::parse_asset_meta(assets_dir / "a.meta", error);
  ASSERT_TRUE(meta) << error;
  EXPECT_TRUE(meta->thumbnail);
}

TEST_F(ThumbnailTest, MetaThumbnailFalseIsParsed) {
  write_asset("thumb", ", \"thumbnail\": false");
  std::string error;
  auto meta = toolchains::parse_asset_meta(assets_dir / "a.meta", error);
  ASSERT_TRUE(meta) << error;
  EXPECT_FALSE(meta->thumbnail);
}

TEST_F(ThumbnailTest, MetaThumbnailMustBeBool) {
  write_asset("thumb", ", \"thumbnail\": \"yes\"");
  std::string error;
  EXPECT_FALSE(toolchains::parse_asset_meta(assets_dir / "a.meta", error));
  EXPECT_NE(error.find("thumbnail"), std::string::npos);
}

// ── asset_processor policy ────────────────────────────────────────────────────

TEST_F(ThumbnailTest, GeneratesSidecarByDefault) {
  write_asset();
  ASSERT_TRUE(run_ok());
  EXPECT_TRUE(is_png_of_size(sidecar(), 4, 4));
}

TEST_F(ThumbnailTest, FlagFalseSkipsGeneration) {
  write_asset("thumb", ", \"thumbnail\": false");
  ASSERT_TRUE(run_ok());
  EXPECT_FALSE(std::filesystem::exists(sidecar()));
}

TEST_F(ThumbnailTest, ManualThumbnailWinsEvenWhenFlagFalse) {
  write_asset("thumb", ", \"thumbnail\": false");
  toolchains::thumbnail_image manual;
  manual.width = manual.height = 2;
  manual.rgba.assign(2 * 2 * 4, 255);
  ASSERT_TRUE(toolchains::write_thumbnail_png(assets_dir / "a.thumbnail.png", manual));
  ASSERT_TRUE(run_ok());
  EXPECT_TRUE(is_png_of_size(sidecar(), 2, 2));
}

TEST_F(ThumbnailTest, ManualThumbnailOverridesGenerated) {
  write_asset();
  toolchains::thumbnail_image manual;
  manual.width = manual.height = 2;
  manual.rgba.assign(2 * 2 * 4, 255);
  ASSERT_TRUE(toolchains::write_thumbnail_png(assets_dir / "a.thumbnail.png", manual));
  ASSERT_TRUE(run_ok());
  EXPECT_TRUE(is_png_of_size(sidecar(), 2, 2));
}

TEST_F(ThumbnailTest, AddingManualThumbnailRebakesAnUpToDateAsset) {
  write_asset();
  ASSERT_TRUE(run_ok());
  ASSERT_TRUE(is_png_of_size(sidecar(), 4, 4));

  toolchains::thumbnail_image manual;
  manual.width = manual.height = 2;
  manual.rgba.assign(2 * 2 * 4, 255);
  ASSERT_TRUE(toolchains::write_thumbnail_png(assets_dir / "a.thumbnail.png", manual));
  ASSERT_TRUE(run_ok());
  EXPECT_TRUE(is_png_of_size(sidecar(), 2, 2));
}

TEST_F(ThumbnailTest, UnsupportedToolchainGetsNoSidecar) {
  write_asset("plain");
  ASSERT_TRUE(run_ok());
  EXPECT_FALSE(std::filesystem::exists(sidecar()));
}

// ── built-in renderers ────────────────────────────────────────────────────────

TEST(ThumbnailRenderTest, TextThumbnailDrawsGlyphsOverTheBackground) {
  toolchains::thumbnail_image image;
  ASSERT_TRUE(toolchains::render_text_thumbnail(GENIE_TEST_FONT, "Abc", image));
  ASSERT_EQ(image.width, toolchains::kAssetThumbnailSize);
  ASSERT_EQ(image.rgba.size(), static_cast<size_t>(image.width) * image.height * 4);
  const unsigned char corner = image.rgba[0];
  bool drew = false;
  for (size_t i = 0; i < image.rgba.size(); i += 4)
    drew = drew || image.rgba[i] != corner;
  EXPECT_TRUE(drew);
}

TEST(ThumbnailRenderTest, TextThumbnailRejectsNonFont) {
  auto dir = toolchains::test::make_temp_dir("thumb_notfont");
  std::ofstream(dir / "x.ttf") << "not a font";
  toolchains::thumbnail_image image;
  EXPECT_FALSE(toolchains::render_text_thumbnail(dir / "x.ttf", "Abc", image));
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(ThumbnailRenderTest, FontToolchainRendersAbc) {
  toolchains::toolchain_input input{"f", nullptr, {{"font", GENIE_TEST_FONT}}, {}};
  toolchains::thumbnail_image image;
  EXPECT_TRUE(toolchains::font_toolchain{}.make_thumbnail(input, image));
  EXPECT_FALSE(image.rgba.empty());
}

TEST(ThumbnailRenderTest, MaterialThumbnailUsesTheColor) {
  auto dir = toolchains::test::make_temp_dir("thumb_mat");
  std::ofstream(dir / "m.material") << "{\"color\": [1.0, 0.0, 0.0, 1.0]}";
  toolchains::toolchain_input input{"m", nullptr, {{"material", dir / "m.material"}}, {}};
  toolchains::thumbnail_image image;
  ASSERT_TRUE(toolchains::material_toolchain{}.make_thumbnail(input, image));
  ASSERT_FALSE(image.rgba.empty());
  EXPECT_EQ(image.rgba[0], 255); // opaque red, so no checkerboard shows through
  EXPECT_EQ(image.rgba[1], 0);
  EXPECT_EQ(image.rgba[2], 0);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(ThumbnailRenderTest, TexturedOrShadedMaterialGetsNoSwatch) {
  auto dir = toolchains::test::make_temp_dir("thumb_mat_textured");
  toolchains::toolchain_input input{"m", nullptr, {{"material", dir / "m.material"}}, {}};
  for (const char* source : {"{\"image\": \"a.png\"}", "{\"shader_name\": \"tint\"}"}) {
    std::ofstream(dir / "m.material", std::ios::trunc) << source;
    toolchains::thumbnail_image image;
    EXPECT_FALSE(toolchains::material_toolchain{}.make_thumbnail(input, image)) << source;
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
