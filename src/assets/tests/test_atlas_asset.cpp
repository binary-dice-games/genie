// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <random>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

// ── split_atlas_reference() ─────────────────────────────────────────────────

TEST(SplitAtlasReference, SplitsPathAndImageName) {
  auto split = genie::split_atlas_reference("textures/props.atlas#chair");
  ASSERT_TRUE(split.has_value());
  EXPECT_EQ(split->first, "textures/props.atlas");
  EXPECT_EQ(split->second, "chair");
}

TEST(SplitAtlasReference, NoHashReturnsNullopt) {
  EXPECT_FALSE(genie::split_atlas_reference("textures/props.atlas").has_value());
}

TEST(SplitAtlasReference, EmptyStringReturnsNullopt) {
  EXPECT_FALSE(genie::split_atlas_reference("").has_value());
}

TEST(SplitAtlasReference, HashAtStartOrEndReturnsNullopt) {
  EXPECT_FALSE(genie::split_atlas_reference("#chair").has_value());
  EXPECT_FALSE(genie::split_atlas_reference("textures/props.atlas#").has_value());
}

// ── atlas_page_relative_path() ──────────────────────────────────────────────

TEST(AtlasPageRelativePath, DerivesFromAtlasStem) {
  EXPECT_EQ(
      genie::atlas_page_relative_path("textures/demo.atlas", genie::atlas_channel::Albedo, 0),
      "textures/demo.albedo.0.png");
  EXPECT_EQ(
      genie::atlas_page_relative_path("textures/demo.atlas", genie::atlas_channel::Normal, 2),
      "textures/demo.normal.2.png");
}

// ── atlas_asset::load_contents() ────────────────────────────────────────────

namespace {

/// @brief Writes raw @p contents (no baking) to a per-test temp file.
std::filesystem::path write_temp_raw(const std::string& contents) {
  static std::atomic<uint32_t> counter{0};
  // The test name keeps ctest's parallel per-test processes (each with its
  // own counter starting at 0) from writing the same file.
  auto path = std::filesystem::temp_directory_path() /
      ("genie_atlas_asset_test_" +
       std::string(
           ::testing::UnitTest::GetInstance()->current_test_info()->name()) +
       "_" + std::to_string(counter.fetch_add(1)) + ".atlas");
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << contents;
  return path;
}

/// @brief Bakes JSON manifest @p manifest to a per-test temp `.atlas`.
std::filesystem::path write_temp_atlas(const std::string& manifest) {
  return write_temp_raw(genie::test::baked_atlas(manifest));
}

constexpr const char* kValidManifest = R"({
  "page_size": 4096,
  "channels": {"albedo": 1, "normal": 1, "depth": 0},
  "images": [
    {"name": "chair", "page": 0, "x": 0, "y": 0, "w": 128, "h": 256},
    {"name": "enemy_attack_01", "page": 0, "x": 128, "y": 0, "w": 64, "h": 64, "anim": "enemy_attack", "frame": 1}
  ]
})";

// A richer manifest with two full animations ("attack": 3 frames, "walk": 2
// frames) on the same base image, used by the animation_names()/
// animation_frame_names() tests below.
constexpr const char* kAnimatedManifest = R"({
  "page_size": 4096,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "enemy_attack_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 1},
    {"name": "enemy_attack_03", "page": 0, "x": 64, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 3},
    {"name": "enemy_attack_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 2},
    {"name": "enemy_walk_01", "page": 0, "x": 0, "y": 32, "w": 32, "h": 32, "anim": "enemy_walk", "frame": 1},
    {"name": "enemy_walk_02", "page": 0, "x": 32, "y": 32, "w": 32, "h": 32, "anim": "enemy_walk", "frame": 2},
    {"name": "chair", "page": 0, "x": 0, "y": 64, "w": 32, "h": 32}
  ]
})";

} // namespace

TEST(AtlasAssetLoadContents, ManifestWithDepthPagesStillLoads) {
  // Atlases baked before spec/28_unified_deferred_rendering list depth
  // pages; the channel no longer exists and is ignored.
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 1, "depth": 1},
  "images": [{"name": "chair", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32}]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  EXPECT_EQ(atlas->page_count(genie::atlas_channel::Albedo), 1);
  EXPECT_EQ(atlas->page_count(genie::atlas_channel::Normal), 1);
  EXPECT_TRUE(atlas->find_image("chair").has_value());
}

TEST(AtlasAssetLoadContents, ParsesPageSizeChannelsAndImages) {
  auto path = write_temp_atlas(kValidManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  EXPECT_EQ(atlas->page_size().x, 4096.0f);
  EXPECT_EQ(atlas->page_size().y, 4096.0f);
  EXPECT_EQ(atlas->page_count(genie::atlas_channel::Albedo), 1);
  EXPECT_EQ(atlas->page_count(genie::atlas_channel::Normal), 1);

  auto chair = atlas->find_image("chair");
  ASSERT_TRUE(chair.has_value());
  EXPECT_EQ(chair->page, 0);
  EXPECT_FLOAT_EQ(chair->uv.min.x, 0.0f);
  EXPECT_FLOAT_EQ(chair->uv.min.y, 0.0f);
  EXPECT_NEAR(chair->uv.max.x, 128.0f / 4096.0f, 1e-6f);
  EXPECT_NEAR(chair->uv.max.y, 256.0f / 4096.0f, 1e-6f);

  EXPECT_FALSE(atlas->find_image("does_not_exist").has_value());
}

TEST(AtlasAssetLoadContents, ReloadForgetsCachedPageTextures) {
  auto path = write_temp_atlas(kValidManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  atlas->set_cached_page_texture(genie::atlas_channel::Albedo, 0, ImTextureID{7});

  ASSERT_TRUE(atlas->load_contents(path)); // as after a rebake
  EXPECT_EQ(atlas->cached_page_texture(genie::atlas_channel::Albedo, 0), ImTextureID{});
}

TEST(AtlasAssetLoadContents, RectangularPagesScaleEachUvAxis) {
  auto path = write_temp_atlas(R"({"page_width": 128, "page_height": 64, "channels": {"albedo": 1},
    "images": [{"name": "a", "page": 0, "x": 32, "y": 32, "w": 32, "h": 16}]})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  const auto image = atlas->find_image("a");
  ASSERT_TRUE(image);
  EXPECT_EQ(image->uv.min.x, 0.25f);
  EXPECT_EQ(image->uv.min.y, 0.5f);
  EXPECT_EQ(image->uv.max.x, 0.5f);
  EXPECT_EQ(image->uv.max.y, 0.75f);
}

TEST(AtlasAssetLoadContents, FilterDefaultsToLinearWhenAbsent) {
  auto path = write_temp_atlas(kValidManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  EXPECT_EQ(atlas->filter(), genie::texture_filter::Linear);
}

TEST(AtlasAssetLoadContents, ParsesNearestFilter) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "filter": "nearest",
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [{"name": "tile", "page": 0, "x": 1, "y": 1, "w": 32, "h": 32}]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  EXPECT_EQ(atlas->filter(), genie::texture_filter::Nearest);
}

TEST(AtlasAssetLoadContents, ParsesPixelArtFilterAndMipmaps) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kValidManifest)));
  EXPECT_EQ(atlas->mip_levels(), 0);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(R"({
  "page_size": 64,
  "filter": "pixel_art",
  "mip_levels": 3,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [{"name": "tile", "page": 0, "x": 8, "y": 8, "w": 32, "h": 32}]
})")));
  EXPECT_EQ(atlas->filter(), genie::texture_filter::PixelArt);
  EXPECT_EQ(atlas->mip_levels(), 3);
}

TEST(AtlasAssetLoadContents, PivotDefaultsToCentre) {
  auto path = write_temp_atlas(kValidManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto chair = atlas->find_image("chair");
  ASSERT_TRUE(chair.has_value());
  EXPECT_FLOAT_EQ(chair->pivot.x, 0.5f);
  EXPECT_FLOAT_EQ(chair->pivot.y, 0.5f);
}

TEST(AtlasAssetLoadContents, ReadsImagePivot) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "tree", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "pivot": [0.5, 0.9375]},
    {"name": "sign", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16, "pivot": [0, 1]}
  ]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto tree = atlas->find_image("tree");
  ASSERT_TRUE(tree.has_value());
  EXPECT_FLOAT_EQ(tree->pivot.x, 0.5f);
  EXPECT_FLOAT_EQ(tree->pivot.y, 0.9375f);
  auto sign = atlas->find_image("sign"); // all-integer array
  ASSERT_TRUE(sign.has_value());
  EXPECT_FLOAT_EQ(sign->pivot.x, 0.0f);
  EXPECT_FLOAT_EQ(sign->pivot.y, 1.0f);
}

TEST(AtlasAssetLoadContents, ReadsPixelSizeAndBorder) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "panel", "page": 0, "x": 0, "y": 0, "w": 32, "h": 16, "border": [4, 5, 6, 7]},
    {"name": "plain", "page": 0, "x": 32, "y": 0, "w": 8, "h": 8}
  ]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto panel = atlas->find_image("panel");
  ASSERT_TRUE(panel.has_value());
  EXPECT_FLOAT_EQ(panel->pixel_size.x, 32.0f);
  EXPECT_FLOAT_EQ(panel->pixel_size.y, 16.0f);
  EXPECT_EQ(panel->border, (std::array<float, 4>{4.0f, 5.0f, 6.0f, 7.0f}));
  EXPECT_EQ(atlas->find_image("plain")->border, (std::array<float, 4>{}));
}

TEST(AtlasAssetLoadContents, MalformedPivotFallsBackToCentre) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [{"name": "tree", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "pivot": [0.25]}]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto tree = atlas->find_image("tree");
  ASSERT_TRUE(tree.has_value());
  EXPECT_FLOAT_EQ(tree->pivot.x, 0.5f);
  EXPECT_FLOAT_EQ(tree->pivot.y, 0.5f);
}

// ── Slices (spec/30_tilemaps step 3) ───────────────────────────────────────

namespace {

const char* kSlicedManifest = R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0},
  "images": [
    {"name": "house@1,0", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16, "slice": {"source": "house", "col": 1, "row": 0, "cols": 2, "rows": 2}},
    {"name": "house@0,0", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16, "slice": {"source": "house", "col": 0, "row": 0, "cols": 2, "rows": 2}},
    {"name": "house@0,1", "page": 0, "x": 0, "y": 16, "w": 16, "h": 16, "slice": {"source": "house", "col": 0, "row": 1, "cols": 2, "rows": 2}},
    {"name": "well@0,0", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16, "slice": {"source": "well", "col": 0, "row": 0, "cols": 1, "rows": 1}},
    {"name": "rock", "page": 0, "x": 48, "y": 0, "w": 16, "h": 16},
    {"name": "bad", "page": 0, "x": 48, "y": 16, "w": 16, "h": 16, "slice": {"source": "bad", "col": 3, "row": 0, "cols": 2, "rows": 1}}
  ]
})";

} // namespace

TEST(AtlasAssetLoadContents, ImageWithoutSliceHasNone) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  auto rock = atlas->find_image("rock");
  ASSERT_TRUE(rock.has_value());
  EXPECT_FALSE(rock->slice.has_value());
}

TEST(AtlasAssetLoadContents, ReadsSliceMetadata) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  auto piece = atlas->find_image("house@0,1");
  ASSERT_TRUE(piece.has_value());
  ASSERT_TRUE(piece->slice.has_value());
  EXPECT_EQ(piece->slice->source, "house");
  EXPECT_EQ(piece->slice->col, 0);
  EXPECT_EQ(piece->slice->row, 1);
  EXPECT_EQ(piece->slice->cols, 2);
  EXPECT_EQ(piece->slice->rows, 2);
}

TEST(AtlasAssetLoadContents, SlicesOfListsPiecesRowMajor) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  auto pieces = atlas->slices_of("house");
  ASSERT_EQ(pieces.size(), 3u);  // house@1,1 was transparent and skipped
  EXPECT_EQ(pieces[0].first, "house@0,0");
  EXPECT_EQ(pieces[1].first, "house@1,0");
  EXPECT_EQ(pieces[2].first, "house@0,1");
  EXPECT_TRUE(atlas->slices_of("rock").empty());
}

TEST(AtlasAssetLoadContents, SliceSourcesAreDeduplicated) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  EXPECT_EQ(atlas->slice_sources(), (std::vector<std::string>{"house", "well"}));
}

TEST(AtlasAssetLoadContents, MalformedSliceIsIgnored) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  auto bad = atlas->find_image("bad");
  ASSERT_TRUE(bad.has_value());
  EXPECT_FALSE(bad->slice.has_value());
}

TEST(AtlasAssetLoadContents, ImageNamesAreSorted) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kSlicedManifest)));
  auto names = atlas->image_names();
  ASSERT_EQ(names.size(), 6u);
  EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));
}

TEST(AtlasAssetLoadContents, MissingFileFails) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  EXPECT_FALSE(atlas->load_contents("/does/not/exist.atlas"));
}

TEST(AtlasAssetLoadContents, NonBakedFilesFail) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  EXPECT_FALSE(atlas->load_contents(write_temp_raw("not json at all {{{")));
  // A JSON manifest is not a baked atlas (spec/40_binary_baked_assets).
  EXPECT_FALSE(atlas->load_contents(write_temp_raw(kValidManifest)));
  auto truncated = genie::test::baked_atlas(kValidManifest);
  truncated.resize(truncated.size() - 3);
  EXPECT_FALSE(atlas->load_contents(write_temp_raw(truncated)));
}

TEST(AtlasAssetLoadContents, BakedRoundTripKeepsPivotsAnimationsAndSlices) {
  const auto data = bdg::genie::baked::atlas_from_json(R"({"page_size": 64, "filter": "nearest",
      "channels": {"albedo": 2, "normal": 2}, "images": [
      {"name": "a", "page": 1, "x": 1, "y": 2, "w": 3, "h": 4, "anim": "a_run", "frame": 2, "pivot": [0.25, 1.0]},
      {"name": "h@1,0", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8,
       "slice": {"source": "h", "col": 1, "row": 0, "cols": 2, "rows": 1}}]})");
  const auto bytes = bdg::genie::baked::encode_atlas(data);
  EXPECT_EQ(bdg::genie::baked::decode_atlas(bytes.data(), bytes.size()), data);
  ASSERT_EQ(data.images.size(), 2u);
  EXPECT_FLOAT_EQ(data.images[0].pivot_x, 0.25f);
  ASSERT_TRUE(data.images[1].slice.has_value());
  EXPECT_EQ(data.images[1].slice->cols, 2);
}

TEST(AtlasAssetLoadContents, BakedRoundTripKeepsPointsAndCollider) {
  const auto data = bdg::genie::baked::atlas_from_json(R"({"page_size": 64, "channels": {"albedo": 1}, "images": [
      {"name": "hero", "page": 0, "x": 0, "y": 0, "w": 16, "h": 8,
       "points": [{"name": "fist", "pivot": [1.25, -0.5]}], "collider": {"shape": "box", "values": [1, 2, 3, 4]}},
      {"name": "coin", "page": 0, "x": 16, "y": 0, "w": 8, "h": 8}]})");
  const auto bytes = bdg::genie::baked::encode_atlas(data);
  EXPECT_EQ(bdg::genie::baked::decode_atlas(bytes.data(), bytes.size()), data);
  ASSERT_EQ(data.images[0].points.size(), 1u);
  EXPECT_FALSE(data.images[1].collider.has_value());
}

// Named pivots and colliders (spec/27_sprite_sorting sections 3.6, 3.7).
TEST(AtlasAssetLoadContents, ReadsNamedPointsAndColliders) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0},
  "images": [
    {"name": "hero", "page": 0, "x": 0, "y": 0, "w": 16, "h": 8,
     "points": [{"name": "head", "pivot": [0.5, 0]}, {"name": "fist", "pivot": [1.25, -0.5]}],
     "collider": {"shape": "box", "values": [2, 1, 12, 7]}},
    {"name": "coin", "page": 0, "x": 16, "y": 0, "w": 8, "h": 8,
     "collider": {"shape": "circle", "values": [4, 4, 3]}},
    {"name": "bad", "page": 0, "x": 24, "y": 0, "w": 8, "h": 8,
     "collider": {"shape": "box", "values": [0, 0, -1, 4]}}
  ]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto hero = atlas->find_image("hero");
  ASSERT_TRUE(hero.has_value());
  ASSERT_EQ(hero->points.size(), 2u); // sorted by name
  EXPECT_EQ(hero->points[0].name, "fist");
  EXPECT_FLOAT_EQ(hero->points[0].pos.x, 1.25f);
  EXPECT_FLOAT_EQ(hero->points[0].pos.y, -0.5f);
  EXPECT_EQ(hero->points[1].name, "head");
  // Event payloads key points by name: the name must read back.
  EXPECT_EQ(lookup_registered_key_name(bdg::bison::key_t{std::string{"fist"}}.id), std::optional<std::string>{"fist"});
  ASSERT_TRUE(hero->collider.has_value());
  EXPECT_EQ(hero->collider->shape, genie::atlas_collider::kind::Box);
  EXPECT_FLOAT_EQ(hero->collider->box.min.x, 2.0f);
  EXPECT_FLOAT_EQ(hero->collider->box.max.x, 14.0f);
  EXPECT_FLOAT_EQ(hero->collider->box.max.y, 8.0f);
  auto coin = atlas->find_image("coin");
  ASSERT_TRUE(coin->collider.has_value());
  EXPECT_EQ(coin->collider->shape, genie::atlas_collider::kind::Circle);
  EXPECT_FLOAT_EQ(coin->collider->radius, 3.0f);
  EXPECT_FALSE(atlas->find_image("bad")->collider.has_value()); // malformed: dropped
}

// Light occluders: a box or circle like the collider (spec/50_light_occlusion DESIGN 3.2.1).
TEST(AtlasAssetLoadContents, ReadsOccluders) {
  auto path = write_temp_atlas(R"({
  "page_size": 64,
  "channels": {"albedo": 1, "normal": 0},
  "images": [
    {"name": "crate", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16,
     "occluder": {"shape": "box", "values": [2, 8, 12, 8]}},
    {"name": "post", "page": 0, "x": 16, "y": 0, "w": 8, "h": 8,
     "occluder": {"shape": "circle", "values": [4, 4, 3]}},
    {"name": "bad", "page": 0, "x": 24, "y": 0, "w": 8, "h": 8,
     "occluder": {"shape": "box", "values": [0, 0, 0, 8]}},
    {"name": "plain", "page": 0, "x": 32, "y": 0, "w": 8, "h": 8}
  ]
})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));
  auto crate = atlas->find_image("crate");
  ASSERT_TRUE(crate->occluder.has_value());
  EXPECT_EQ(crate->occluder->shape, genie::atlas_collider::kind::Box);
  EXPECT_FLOAT_EQ(crate->occluder->box.min.y, 8.0f);
  EXPECT_FLOAT_EQ(crate->occluder->box.max.x, 14.0f);
  auto post = atlas->find_image("post");
  ASSERT_TRUE(post->occluder.has_value());
  EXPECT_EQ(post->occluder->shape, genie::atlas_collider::kind::Circle);
  EXPECT_FLOAT_EQ(post->occluder->radius, 3.0f);
  EXPECT_FALSE(atlas->find_image("bad")->occluder.has_value()); // empty box: dropped
  EXPECT_FALSE(atlas->find_image("plain")->occluder.has_value());
}

TEST(ImagePointLocal, MapsNormalizedPointOntoQuadAroundPivot) {
  const genie::vec2 p = genie::image_point_local({1.25f, -0.5f}, {0.5f, 1.0f}, {32.0f, 16.0f});
  EXPECT_FLOAT_EQ(p.x, 24.0f);
  EXPECT_FLOAT_EQ(p.y, -24.0f);
}

TEST(AtlasAssetLoadContents, MissingChannelsFails) {
  auto path = write_temp_atlas(R"({"page_size": 4096, "images": [{"name": "a", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8}]})");
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  EXPECT_FALSE(atlas->load_contents(path));
}

TEST(AtlasAssetLoadContents, ParsesAnimAndFrameFields) {
  auto path = write_temp_atlas(kValidManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  auto frame = atlas->find_image("enemy_attack_01");
  ASSERT_TRUE(frame.has_value());
  EXPECT_EQ(frame->anim, "enemy_attack");
  EXPECT_EQ(frame->frame, 1);

  auto chair = atlas->find_image("chair");
  ASSERT_TRUE(chair.has_value());
  EXPECT_TRUE(chair->anim.empty());
  EXPECT_EQ(chair->frame, -1);
}

// ── atlas_asset::animation_names()/animation_frame_names() ─────────────────

TEST(AtlasAssetAnimations, AnimationNamesListsDistinctSuffixesForBaseName) {
  auto path = write_temp_atlas(kAnimatedManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  auto names = atlas->animation_names("enemy");
  EXPECT_EQ(names, (std::vector<std::string>{"attack", "walk"}));
}

TEST(AtlasAssetAnimations, AnimationNamesEmptyForUnknownBaseName) {
  auto path = write_temp_atlas(kAnimatedManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  EXPECT_TRUE(atlas->animation_names("chair").empty());
  EXPECT_TRUE(atlas->animation_names("does_not_exist").empty());
}

TEST(AtlasAssetAnimations, AnimationFrameNamesSortedByFrameNumber) {
  auto path = write_temp_atlas(kAnimatedManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  auto attack_frames = atlas->animation_frame_names("enemy", "attack");
  EXPECT_EQ(attack_frames, (std::vector<std::string>{"enemy_attack_01", "enemy_attack_02", "enemy_attack_03"}));

  auto walk_frames = atlas->animation_frame_names("enemy", "walk");
  EXPECT_EQ(walk_frames, (std::vector<std::string>{"enemy_walk_01", "enemy_walk_02"}));
}

TEST(AtlasAssetAnimations, AnimationFrameNamesEmptyForUnknownAnimation) {
  auto path = write_temp_atlas(kAnimatedManifest);
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(path));

  EXPECT_TRUE(atlas->animation_frame_names("enemy", "does_not_exist").empty());
  EXPECT_TRUE(atlas->animation_frame_names("does_not_exist", "attack").empty());
}

// ── Image numbers and handles (spec/64_directional_sprites section 5) ──────

TEST(AtlasAssetHandles, FramesOfAnAnimationAreConsecutiveImagesInFrameOrder) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  EXPECT_EQ(atlas->generation(), 0u); // nothing loaded yet
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kAnimatedManifest)));

  const auto attack = atlas->find_animation("enemy_attack");
  ASSERT_EQ(attack.sequence.count, 3);
  EXPECT_EQ(attack.generation, atlas->generation());
  for (int32_t frame = 0; frame < 3; ++frame) {
    const auto* image = atlas->image_of(attack, frame);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->name, "enemy_attack_0" + std::to_string(frame + 1));
  }
  EXPECT_EQ(atlas->image_of(attack, 3), atlas->image_of(attack, 2)) << "clamped";
  EXPECT_EQ(atlas->image_of(attack, -1), atlas->image_of(attack, 0));

  const auto chair = atlas->find_still("chair");
  EXPECT_EQ(chair.sequence.count, 1);
  ASSERT_NE(atlas->image_of(chair, 0), nullptr);
  EXPECT_EQ(atlas->image_of(chair, 0)->name, "chair");
  // A frame is an image too, and an animation is not.
  EXPECT_EQ(atlas->find_still("enemy_walk_02").sequence.count, 1);
  EXPECT_EQ(atlas->find_still("enemy_walk").sequence.count, 0);
  EXPECT_EQ(atlas->find_animation("chair").sequence.count, 0);
}

TEST(AtlasAssetHandles, EveryImageIsFoundByItsName) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kAnimatedManifest)));
  ASSERT_EQ(atlas->image_count(), 6);
  for (int32_t i = 0; i < atlas->image_count(); ++i)
    EXPECT_EQ(atlas->image_index(atlas->image(i).name), i);
  EXPECT_EQ(atlas->image_index(""), -1);
  EXPECT_EQ(atlas->image_index("aaa"), -1);
  EXPECT_EQ(atlas->image_index("zzz"), -1);
}

TEST(AtlasAssetHandles, ASetKnowsWhichDirectionsWereDrawn) {
  const auto members = [](const std::string& directions, bool mirror) {
    std::string images;
    for (size_t at = 0; at < directions.size();) {
      const size_t end = std::min(directions.find(' ', at), directions.size());
      images += (images.empty() ? "" : ",") + ("{\"name\": \"x-" + directions.substr(at, end - at)) +
          R"(", "page": 0, "x": 0, "y": 0, "w": 4, "h": 4})";
      at = end + 1;
    }
    const auto data = genie::baked::atlas_from_json(R"({"page_size": 8, "channels": {"albedo": 1}, "images": [)" + images +
        R"(], "directions": [{"image": "x", "mirror": )" + (mirror ? "true" : "false") + "}]}");
    const auto bytes = genie::baked::encode_atlas(data);
    return genie::baked::decode_atlas(bytes.data(), bytes.size()).sets.at(0).members;
  };
  EXPECT_EQ(members("down-left", false), 1u << 14);
  EXPECT_EQ(members("down-left", true), 1u << 14 | 1u << 2);
  EXPECT_EQ(members("down right up left", false), 0x1111u);
  EXPECT_EQ(members("down right up", true), 0x1111u);
  EXPECT_EQ(members("down down-right right up-right up up-left left down-left", false), 0x5555u);
}

TEST(AtlasAssetHandles, HandlesOfAnOlderLoadShowNothing) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kAnimatedManifest)));
  const auto old = atlas->find_still("chair");
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(kValidManifest)));
  EXPECT_NE(old.generation, atlas->generation());
  EXPECT_EQ(atlas->image_of(old, 0), nullptr);
  EXPECT_NE(atlas->image_of(atlas->find_still("chair"), 0), nullptr);
}

TEST(AtlasAssetHandles, NamingADirectionSetGivesASlotPerDirection) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(write_temp_atlas(R"({
    "page_size": 64, "channels": {"albedo": 1},
    "directions": [{"image": "tree", "mirror": true}],
    "images": [
      {"name": "tree-down", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8},
      {"name": "tree-right", "page": 0, "x": 8, "y": 0, "w": 8, "h": 8},
      {"name": "hero_walk-up_01", "page": 0, "x": 0, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-up", "frame": 1},
      {"name": "hero_walk-up_02", "page": 0, "x": 8, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-up", "frame": 2},
      {"name": "hero_walk-down_01", "page": 0, "x": 16, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-down", "frame": 1},
      {"name": "hero_walk-down_02", "page": 0, "x": 24, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-down", "frame": 2}
    ]})")));
  const auto tree = atlas->find_still("tree");
  ASSERT_TRUE(tree);
  ASSERT_GE(tree.set, 0);
  EXPECT_EQ(atlas->image_of(tree, 0, 0)->name, "tree-down");
  EXPECT_EQ(atlas->image_of(tree, 0, 12)->name, "tree-right");
  EXPECT_EQ(atlas->direction_set(tree.set).mirrored, 1u << 9 | 1u << 10 | 1u << 11 | 1u << 12 | 1u << 13);
  EXPECT_EQ(atlas->direction_set(tree.set).directions, 8);

  const auto walk = atlas->find_animation("hero_walk");
  ASSERT_GE(walk.set, 0);
  EXPECT_EQ(walk.sequence.count, 2);
  EXPECT_EQ(atlas->image_of(walk, 1, 8)->name, "hero_walk-up_02");
  EXPECT_EQ(atlas->image_of(walk, 1)->name, "hero_walk-down_02");

  // A member is a single image or animation, whatever the slot.
  const auto up = atlas->find_animation("hero_walk-up");
  EXPECT_EQ(up.set, -1);
  EXPECT_EQ(atlas->image_of(up, 0, 0)->name, "hero_walk-up_01");

  // Users that know no directions get slot 0.
  ASSERT_TRUE(atlas->find_image("tree"));
  EXPECT_EQ(atlas->find_image("tree")->name, "tree-down");
  EXPECT_EQ(atlas->animation_frame_names("hero", "walk"),
      (std::vector<std::string>{"hero_walk-down_01", "hero_walk-down_02"}));
  EXPECT_EQ(atlas->animation_names("hero"), (std::vector<std::string>{"walk", "walk-down", "walk-up"}));
  EXPECT_FALSE(atlas->find_still("hero_walk"));
}

// ── sprite_component::resolved_atlas() end-to-end (spec/42_sprite_surface) ───

namespace {

// Mirrors test_asset_manager.cpp's asset_manager_fixture: a real
// wish::context (sandboxed resource_dir) + asset_manager, so
// sprite_component::resolved_atlas() exercises its real asset_manager::load()
// path, not a hand-constructed dynamic_ptr.
struct MeshAtlasResolutionTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    // A random id range, not 1: ctest runs test processes in parallel and
    // the context's resource_dir is /tmp/wish_<id>.
    static std::atomic<uint32_t> next_id{std::random_device{}() | 0x80000000u};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    manager = genie::asset_manager::instantiate(resource_dir, sync_sess);
  }

  std::string write_atlas(const std::string& rel_path, const std::string& contents) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    genie::test::write_baked_atlas(full, contents);
    return rel_path;
  }

  genie::atlas_asset* wait_for_atlas(const std::string& path, std::chrono::milliseconds timeout) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      auto found = manager->find(path, "AtlasAsset"_key);
      if (found && found->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id != "loading"_key.id)
        return dynamic_cast<genie::atlas_asset*>(found.get());
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return dynamic_cast<genie::atlas_asset*>(manager->find(path, "AtlasAsset"_key).get());
  }
};

} // namespace

TEST_F(MeshAtlasResolutionTest, ResolvedAtlasLoadsAndCachesReferencedAtlas) {
  write_atlas("textures/props.atlas", kValidManifest);

  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/props.atlas#chair");

  genie::atlas_asset* resolved = nullptr;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    resolved = mesh->resolved_atlas(*manager);
    if (resolved && resolved->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id == "loaded"_key.id)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_NE(resolved, nullptr);
  EXPECT_EQ(resolved->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id, "loaded"_key.id);
  EXPECT_TRUE(resolved->find_image("chair").has_value());
  EXPECT_EQ(mesh->current_image_name(), "chair");
}

TEST_F(MeshAtlasResolutionTest, UnresolvableImageNameReturnsNullopt) {
  write_atlas("textures/props.atlas", kValidManifest);
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/props.atlas#does_not_exist");
  mesh->resolved_atlas(*manager); // starts the load
  wait_for_atlas("textures/props.atlas", std::chrono::seconds(2));

  genie::atlas_asset* atlas = mesh->resolved_atlas(*manager);
  ASSERT_NE(atlas, nullptr);
  EXPECT_FALSE(atlas->find_image(mesh->current_image_name()).has_value());
}
