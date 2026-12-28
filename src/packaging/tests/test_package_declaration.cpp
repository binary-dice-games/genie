// MIT License © 2026 Binary Dice Games
/// @file test_package_declaration.cpp
/// @brief Tests for package declarations and file assignment (spec/36 step 3).
#include "src/packaging/package_declaration.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/toolchains/asset_processor.hpp"

#include <gtest/gtest.h>

using namespace bdg::genie;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief Writes a minimal asset cache listing (meta, outputs) pairs.
void write_cache(const scratch_dir& dir, const std::vector<std::pair<std::string, std::vector<std::string>>>& recs) {
  std::string json = "{\"entries\": [";
  for (std::size_t i = 0; i < recs.size(); ++i) {
    if (i)
      json += ",";
    json += "{\"meta_path\": \"" + recs[i].first + "\", \"signature\": \"0\", \"outputs\": [";
    for (std::size_t k = 0; k < recs[i].second.size(); ++k)
      json += (k ? ",\"" : "\"") + recs[i].second[k] + "\"";
    json += "]}";
  }
  json += "]}";
  dir.write(std::string("resources/") + bdg::genie::toolchains::kAssetCacheFileName, json);
}

} // namespace

// ── Names, globs, editor-only files ──────────────────────────────────────────

TEST(PackageDeclaration, NameRules) {
  EXPECT_TRUE(valid_package_name("forest-1.v2_x"));
  EXPECT_FALSE(valid_package_name(""));
  EXPECT_FALSE(valid_package_name(".hidden"));
  EXPECT_FALSE(valid_package_name("a b"));
  EXPECT_FALSE(valid_package_name("a/b"));
}

TEST(PackageDeclaration, GlobMatching) {
  EXPECT_TRUE(glob_match("*.png", "a.png"));
  EXPECT_FALSE(glob_match("*.png", "sub/a.png"));
  EXPECT_TRUE(glob_match("**/*.png", "sub/deep/a.png"));
  EXPECT_TRUE(glob_match("**/*.png", "a.png"));
  EXPECT_TRUE(glob_match("debug/**", "debug/x/y.txt"));
  EXPECT_TRUE(glob_match("a?.txt", "ab.txt"));
  EXPECT_FALSE(glob_match("a?.txt", "a/.txt"));
}

TEST(PackageDeclaration, EditorOnlyFiles) {
  EXPECT_TRUE(is_editor_only_file("textures/a.png.thumbnail.png"));
  EXPECT_TRUE(is_editor_only_file("textures/demo.atlas.thumbnails/x.png"));
  EXPECT_TRUE(is_editor_only_file("textures/.thumbnails/x.png"));
  EXPECT_TRUE(is_editor_only_file("textures/a.png.info"));
  EXPECT_TRUE(is_editor_only_file(".genie_asset_cache.json"));
  EXPECT_TRUE(is_editor_only_file(".genie_import_cache.json"));
  EXPECT_TRUE(is_editor_only_file(".genie_import/assets/textures/x.png"));
  EXPECT_TRUE(is_editor_only_file("private/x"));
  EXPECT_TRUE(is_editor_only_file("scenes/cave.scene.preview.png"));
  EXPECT_TRUE(is_editor_only_file("scenes/cave.scene.preview.4.png"));
  EXPECT_FALSE(is_editor_only_file("textures/a.png"));
  EXPECT_FALSE(is_editor_only_file("textures/box.preview.png"));
}

// ── Parsing and scanning ─────────────────────────────────────────────────────

TEST(PackageDeclaration, ParsesKeysWithDefaults) {
  scratch_dir dir;
  dir.write("assets/levels/forest/forest.package.meta",
      R"({"exclude": ["debug/**"], "include": ["fonts/ui.ttf"], "compression": "store", "description": "Forest"})");
  dir.write("assets/common/common.package.meta", "");
  std::vector<std::string> errors;
  auto decls = scan_package_declarations(dir.path / "assets", errors);
  ASSERT_TRUE(errors.empty()) << errors.front();
  ASSERT_EQ(decls.size(), 2U);
  EXPECT_EQ(decls[0].name, "common");
  EXPECT_EQ(decls[0].dir, "common");
  EXPECT_EQ(decls[0].compression, "auto");
  EXPECT_EQ(decls[1].name, "forest");
  EXPECT_EQ(decls[1].dir, "levels/forest");
  EXPECT_EQ(decls[1].exclude, (std::vector<std::string>{"debug/**"}));
  EXPECT_EQ(decls[1].include, (std::vector<std::string>{"fonts/ui.ttf"}));
  EXPECT_EQ(decls[1].compression, "store");
  EXPECT_EQ(decls[1].description, "Forest");
}

TEST(PackageDeclaration, ReportsBadFilesAndDuplicateNames) {
  scratch_dir dir;
  dir.write("assets/a/x.package.meta", "{}");
  dir.write("assets/b/x.package.meta", "{}");
  dir.write("assets/c/bad.package.meta", "{not json");
  dir.write("assets/d/typed.package.meta", R"({"exclude": "nope"})");
  dir.write("assets/e/comp.package.meta", R"({"compression": "zstd"})");
  std::vector<std::string> errors;
  auto decls = scan_package_declarations(dir.path / "assets", errors);
  EXPECT_EQ(decls.size(), 1U);
  EXPECT_EQ(errors.size(), 4U);
}

TEST(PackageDeclaration, AssetProcessorSkipsPackageMetas) {
  EXPECT_TRUE(toolchains::is_package_meta("assets/levels/forest.package.meta"));
  EXPECT_FALSE(toolchains::is_package_meta("assets/levels/forest.meta"));
  EXPECT_FALSE(toolchains::is_package_meta("assets/.package.meta"));
}

// ── File assignment ──────────────────────────────────────────────────────────

TEST(PackageAssignment, NearestDeclarationOwnsAndNestedCarvesOut) {
  scratch_dir dir;
  dir.write("assets/levels/levels.package.meta", R"({"exclude": ["**/*.dbg"]})");
  dir.write("assets/levels/forest/forest.package.meta", "{}");
  write_cache(dir, {
                       {"levels/hub.meta", {"levels/hub.scene", "levels/hub.scene.thumbnail.png"}},
                       {"levels/trace.meta", {"levels/trace.dbg"}},
                       {"levels/forest/forest.meta", {"levels/forest/forest.scene"}},
                       {"levels/forest/trees/trees.meta", {"levels/forest/trees/trees.atlas", "levels/forest/trees/trees_0.png"}},
                       {"audio/theme.meta", {"audio/theme.ogg"}},
                   });
  std::vector<std::string> errors;
  auto decls = scan_package_declarations(dir.path / "assets", errors);
  auto a = assign_files(decls, dir.path / "assets", dir.path / "resources");
  EXPECT_TRUE(a.errors.empty());
  EXPECT_EQ(a.files["levels"], (std::vector<std::string>{"levels/hub.scene"}));
  EXPECT_EQ(a.files["forest"], (std::vector<std::string>{"levels/forest/forest.scene", "levels/forest/trees/trees.atlas",
                                    "levels/forest/trees/trees_0.png"}));
  EXPECT_EQ(a.unassigned, (std::vector<std::string>{"audio/theme.ogg", "levels/trace.dbg"}));
  EXPECT_EQ(a.owner["levels/forest/trees/trees.atlas"], "forest");
}

TEST(PackageAssignment, IncludeAddsAndDoubleClaimIsAnError) {
  scratch_dir dir;
  dir.write("assets/a/a.package.meta", R"({"include": ["shared/*.ttf"]})");
  dir.write("assets/b/b.package.meta", R"({"include": ["a/x.txt"]})");
  write_cache(dir, {{"shared/ui.meta", {"shared/ui.ttf"}}, {"a/x.meta", {"a/x.txt"}}});
  std::vector<std::string> errors;
  auto decls = scan_package_declarations(dir.path / "assets", errors);
  auto a = assign_files(decls, dir.path / "assets", dir.path / "resources");
  EXPECT_EQ(a.owner["shared/ui.ttf"], "a");
  ASSERT_EQ(a.errors.size(), 1U);
  EXPECT_NE(a.errors[0].find("a/x.txt"), std::string::npos);
}

TEST(PackageAssignment, LookupFindsOwnerWithoutBuild) {
  scratch_dir dir;
  dir.write("assets/a/a.package.meta", "{}");
  write_cache(dir, {{"a/x.meta", {"a/x.txt"}}, {"b/y.meta", {"b/y.txt"}}});
  package_lookup lookup;
  lookup.refresh(dir.path / "assets", dir.path / "resources");
  EXPECT_EQ(lookup.find("a/x.txt"), "a");
  EXPECT_EQ(lookup.find("b/y.txt"), "");
  ASSERT_TRUE(lookup.declaration("a"));
  EXPECT_EQ(lookup.files_of("a"), (std::vector<std::string>{"a/x.txt"}));
}

TEST(PackageAssignment, ExternalFoldersBelongToTheDeclarationsAboveAndInThem) {
  scratch_dir dir;
  dir.write("assets/core.package.meta", "{}");
  dir.write("shared/art/art.package.meta", "{}");
  write_cache(dir, {{"common/ui.meta", {"common/ui.ttf"}}, {"common/art/rock.meta", {"common/art/rock.png"}}});
  std::vector<std::string> errors;
  const bdg::genie::source_tree assets{dir.path / "assets", {{"common", dir.path / "shared"}}};
  auto decls = scan_package_declarations(assets, errors);
  ASSERT_EQ(decls.size(), 2U);
  EXPECT_EQ(decls[0].dir, "common/art");
  EXPECT_EQ(decls[1].dir, "");
  auto a = assign_files(decls, assets, dir.path / "resources");
  EXPECT_EQ(a.owner["common/ui.ttf"], "core");
  EXPECT_EQ(a.owner["common/art/rock.png"], "art");
}
