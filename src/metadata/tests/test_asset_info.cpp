// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/metadata/asset_info.hpp"
#include "src/metadata/info_paths.hpp"

#include <fstream>

using namespace bdg::genie::metadata;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("md_" + std::to_string(std::rand()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

void write(const fs::path& p, const std::string& t) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << t;
}

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), {});
}

} // namespace

TEST(AssetInfoTest, PatchReplacesAddsRemovesClearsAndLeavesAbsentKeys) {
  asset_info i;
  EXPECT_TRUE(apply_patch(i, {{"description", "Pirate tiles"}, {"tags", {"Theme:Pirate", "kind:tileset"}}, {"notes", "16 px"}}));
  EXPECT_EQ(i.tags, (std::vector<std::string>{"theme:pirate", "kind:tileset"}));
  EXPECT_TRUE(apply_patch(i, {{"add_tags", {"biome:coast", "theme:pirate"}}, {"remove_tags", {"kind:tileset"}}}));
  EXPECT_EQ(i.tags, (std::vector<std::string>{"theme:pirate", "biome:coast"}));
  EXPECT_EQ(i.notes, "16 px"); // untouched
  EXPECT_FALSE(apply_patch(i, {{"notes", "16 px"}})); // no change reported
  EXPECT_TRUE(apply_patch(i, {{"notes", ""}, {"tags", json::array()}}));
  EXPECT_TRUE(i.notes.empty());
  EXPECT_TRUE(i.tags.empty());
  EXPECT_EQ(i.description, "Pirate tiles");
}

TEST(AssetInfoTest, BadPatchChangesNothing) {
  asset_info i;
  apply_patch(i, {{"description", "keep"}});
  EXPECT_THROW(apply_patch(i, {{"description", "new"}, {"tags", {"ok", "!!!"}}}), std::invalid_argument);
  EXPECT_EQ(i.description, "keep");
  EXPECT_THROW(apply_patch(i, {{"description", std::string(2001, 'x')}}), std::invalid_argument);
  EXPECT_THROW(apply_patch(i, {{"authored_by", "robot"}}), std::invalid_argument);
  EXPECT_THROW(apply_patch(i, {{"related", std::vector<std::string>(17, "a")}}), std::invalid_argument);
  EXPECT_THROW(apply_patch(i, json::array()), std::invalid_argument);
}

TEST(AssetInfoTest, PartPatchesAndPrunesEmptyParts) {
  asset_info i;
  apply_patch(i, {{"description", "Hull"}, {"tags", {"kind:ship"}}}, "hull");
  ASSERT_EQ(i.parts.size(), 1u);
  EXPECT_EQ(i.parts["hull"].description, "Hull");
  EXPECT_TRUE(i.description.empty());
  apply_patch(i, {{"description", ""}, {"tags", json::array()}}, "hull");
  EXPECT_TRUE(i.parts.empty());
}

TEST(AssetInfoTest, RoundTripKeepsUnknownKeysAndOrder) {
  const std::string text = R"({"format":1,"description":"d","future_key":{"a":1},"tags":["x"],"authored_by":"human"})";
  auto info = parse_asset_info(text);
  EXPECT_EQ(info.extra["future_key"]["a"], 1);
  auto out = serialize_asset_info(info);
  EXPECT_NE(out.find("future_key"), std::string::npos);
  EXPECT_EQ(parse_asset_info(out).description, "d");
  EXPECT_LT(out.find("description"), out.find("future_key")); // known keys first, extras last
}

TEST(AssetInfoTest, AtomicWriteRemovesTempAndEmptyRecordDeletesTheFile) {
  TempDir t;
  asset_info i;
  apply_patch(i, {{"description", "d"}});
  write_asset_info(t.path / "a" / "x.info", i);
  EXPECT_TRUE(fs::exists(t.path / "a" / "x.info"));
  EXPECT_FALSE(fs::exists(t.path / "a" / "x.info.tmp"));
  EXPECT_EQ(read_asset_info(t.path / "a" / "x.info").description, "d");
  apply_patch(i, {{"description", ""}});
  write_asset_info(t.path / "a" / "x.info", i);
  EXPECT_FALSE(fs::exists(t.path / "a" / "x.info"));
  EXPECT_TRUE(read_asset_info(t.path / "nope.info").empty());
}

TEST(AssetInfoTest, CorruptAndNewerFormatAreReportedNotOverwritten) {
  TempDir t;
  write(t.path / "bad.info", "{ not json");
  EXPECT_THROW(read_asset_info(t.path / "bad.info"), info_error);
  write(t.path / "new.info", R"({"format":2})");
  EXPECT_THROW(read_asset_info(t.path / "new.info"), info_error);
  EXPECT_EQ(slurp(t.path / "bad.info"), "{ not json");
}

TEST(InfoPathsTest, ResolvesByStrippingExtensionsAndRejectsEscapes) {
  TempDir t;
  write(t.path / "atlases" / "pirate.meta", "{}");
  write(t.path / "single.png.meta", "{}");
  auto atlas = resolve_info_path(t.path, "atlases/pirate.atlas");
  ASSERT_TRUE(atlas);
  EXPECT_EQ(atlas->filename(), "pirate.info");
  auto page = resolve_info_path(t.path, "atlases/pirate.atlas.0.png");
  ASSERT_TRUE(page);
  EXPECT_EQ(page->filename(), "pirate.info");
  auto single = resolve_info_path(t.path, "single.png");
  ASSERT_TRUE(single);
  EXPECT_EQ(single->filename(), "single.png.info");
  EXPECT_FALSE(resolve_info_path(t.path, "unknown.png"));
  EXPECT_FALSE(resolve_info_path(t.path, "../outside.png"));
  EXPECT_FALSE(resolve_info_path(t.path, "/abs.png"));
  EXPECT_FALSE(folder_info_path(t.path, "../x"));
  EXPECT_EQ(folder_info_path(t.path, "atlases")->filename(), "_folder.info");
  auto a = split_address("atlases/pirate.atlas#hull");
  EXPECT_EQ(a.path, "atlases/pirate.atlas");
  EXPECT_EQ(a.part, "hull");
}
