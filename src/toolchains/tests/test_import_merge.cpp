// MIT License © 2026 Binary Dice Games
/// @file test_import_merge.cpp
/// @brief Merging generated files with hand edits
///        (spec/65_import_pipeline/DESIGN.md section 7).
#include "src/toolchains/file_hash.hpp"
#include "src/toolchains/import_merge.hpp"
#include "src/toolchains/meta_merge.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <gtest/gtest.h>

#include <chrono>

namespace bdg::genie::toolchains {
namespace {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;
using test::read_file;
using test::write_file;

// ── merge_meta ───────────────────────────────────────────────────────────────

ojson merged(const char* base, const char* mine, const char* theirs, std::vector<std::string>* conflicts = nullptr) {
  std::vector<std::string> own;
  auto out = merge_meta(ojson::parse(base), ojson::parse(mine), ojson::parse(theirs), conflicts ? *conflicts : own);
  EXPECT_TRUE(own.empty());
  return out;
}

TEST(MetaMergeTest, ANewPointDoesNotFreezeTheGroundPivot) {
  EXPECT_EQ(merged(R"({"pivots":[{"image":"fox","pivot_px":[8,30]}]})",
                R"({"pivots":[{"image":"fox","pivot_px":[8,30]},{"image":"fox","name":"fist","pivot_px":[1,2]}]})",
                R"({"pivots":[{"image":"fox","pivot_px":[9,40]}]})"),
      ojson::parse(
          R"({"pivots":[{"image":"fox","pivot_px":[9,40]},{"image":"fox","name":"fist","pivot_px":[1,2]}]})"));
}

TEST(MetaMergeTest, APaintedPropertySurvivesNewStamps) {
  EXPECT_EQ(merged(R"({"stamps":[{"name":"tree","size":[1,2]}]})",
                R"({"stamps":[{"name":"tree","size":[1,2],"properties":{"collision":"Full"}}]})",
                R"({"stamps":[{"name":"tree","size":[2,2]},{"name":"rock","size":[1,1]}]})"),
      ojson::parse(
          R"({"stamps":[{"name":"tree","size":[2,2],"properties":{"collision":"Full"}},{"name":"rock","size":[1,1]}]})"));
}

TEST(MetaMergeTest, DeletionsAreChanges) {
  EXPECT_EQ(merged(R"({"a":1,"b":1,"c":1})", R"({"b":1,"c":1})", R"({"a":1,"c":1})"), ojson::parse(R"({"c":1})"));
}

TEST(MetaMergeTest, MineWinsWhereAllDiffer) {
  std::vector<std::string> conflicts;
  EXPECT_EQ(merged(R"({"padding":2,"pivots":[{"image":"a","pivot_px":[1,1]}]})",
                R"({"padding":3,"pivots":[{"image":"a","pivot_px":[2,2]}]})",
                R"({"padding":4,"pivots":[{"image":"a","pivot_px":[3,3]}]})", &conflicts),
      ojson::parse(R"({"padding":3,"pivots":[{"image":"a","pivot_px":[2,2]}]})"));
  EXPECT_EQ(conflicts, (std::vector<std::string>{"padding", "pivots[a].pivot_px"}));
}

TEST(MetaMergeTest, EntriesThatAreNotUniqueCompareWhole) {
  std::vector<std::string> conflicts;
  EXPECT_EQ(merged(R"({"x":[{"name":"a"}]})", R"({"x":[{"name":"a"},{"name":"a"}]})", R"({"x":[{"name":"b"}]})", &conflicts),
      ojson::parse(R"({"x":[{"name":"a"},{"name":"a"}]})"));
  EXPECT_EQ(conflicts, std::vector<std::string>{"x"});
}

// ── plan_import_merge / apply_import_merge ───────────────────────────────────

class ImportMergeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fs::create_directories(assets);
    fs::create_directories(staging);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  /// Merges what is staged and remembers it as the last import.
  import_merge_plan merge(bool overwrite = false) {
    import_merge_plan plan;
    std::string error;
    const import_merge_input in{staging, assets, "textures/a.meta", has_base ? &base : nullptr, overwrite};
    EXPECT_TRUE(plan_import_merge(in, plan, error)) << error;
    if (plan.conflicts.empty()) {
      EXPECT_TRUE(apply_import_merge(in, plan, error)) << error;
      base.outputs = plan.outputs;
      has_base = true;
    }
    return plan;
  }

  void stage(const std::string& path, const std::string& text) { write_file(staging / path, text); }
  std::string asset(const std::string& path) { return read_file(assets / path); }

  fs::path root = test::make_temp_dir("import_merge");
  fs::path assets = root / "assets", staging = root / "staging";
  import_lock base;
  bool has_base = false;
};

TEST_F(ImportMergeTest, FirstImportFillsInTheOwner) {
  write_file(assets / "textures/a.meta", R"({"import":{"importer":"fake"}})");
  stage("textures/a.meta", R"({"toolchain":"fake"})");
  stage("textures/a/x.png", "1");
  stage("textures/a.info", "{}");
  const auto plan = merge();
  EXPECT_TRUE(plan.conflicts.empty());
  EXPECT_EQ(ojson::parse(asset("textures/a.meta")),
      ojson::parse(R"({"import":{"importer":"fake"},"toolchain":"fake"})"));
  EXPECT_EQ(asset("textures/a/x.png"), "1");
  EXPECT_EQ(asset("textures/a.info"), "{}");
  EXPECT_EQ(plan.outputs.size(), 2u); // an .info is the user's
}

TEST_F(ImportMergeTest, OnlyWhatChangedIsWritten) {
  stage("textures/a/x.png", "1");
  stage("textures/a/y.png", "1");
  stage("textures/a.meta", R"({"toolchain":"fake"})");
  merge();
  const auto old = fs::file_time_type::clock::now() - std::chrono::hours(1);
  for (const char* file : {"textures/a/x.png", "textures/a/y.png", "textures/a.meta"})
    fs::last_write_time(assets / file, old);
  stage("textures/a/y.png", "2");
  merge();
  EXPECT_EQ(fs::last_write_time(assets / "textures/a/x.png"), old);
  EXPECT_EQ(fs::last_write_time(assets / "textures/a.meta"), old);
  EXPECT_EQ(asset("textures/a/y.png"), "2");
}

TEST_F(ImportMergeTest, EditedFiles) {
  stage("prefabs/a.prefab", "1");
  stage("prefabs/b.prefab", "1");
  merge();
  write_file(assets / "prefabs/a.prefab", "mine");
  EXPECT_TRUE(merge().conflicts.empty()); // the import did not change it
  EXPECT_EQ(asset("prefabs/a.prefab"), "mine");

  stage("prefabs/a.prefab", "2");
  stage("prefabs/b.prefab", "2");
  EXPECT_EQ(merge().conflicts, std::vector<std::string>{"prefabs/a.prefab"});
  EXPECT_EQ(asset("prefabs/a.prefab"), "mine");
  EXPECT_EQ(asset("prefabs/b.prefab"), "1"); // nothing was written

  merge(/*overwrite=*/true);
  EXPECT_EQ(asset("prefabs/a.prefab"), "2");
  EXPECT_EQ(asset("prefabs/b.prefab"), "2");
}

TEST_F(ImportMergeTest, AnInterruptedMergeIsNoConflict) {
  stage("prefabs/a.prefab", "1");
  merge();
  stage("prefabs/a.prefab", "2");
  write_file(assets / "prefabs/a.prefab", "2"); // written, but the lock was not
  EXPECT_TRUE(merge().conflicts.empty());
}

TEST_F(ImportMergeTest, FilesNoLongerGenerated) {
  stage("textures/a/x.png", "1");
  stage("prefabs/a.prefab", "1");
  stage("prefabs/a.meta", R"({"toolchain":"prefab"})");
  stage("prefabs/b.prefab", "1");
  stage("prefabs/b.meta", R"({"toolchain":"prefab"})");
  stage("textures/a.meta", R"({"toolchain":"fake"})");
  merge();
  write_file(assets / "textures/a/own.png", "own");
  write_file(assets / "textures/a.meta", R"({"import":{},"toolchain":"fake"})");
  write_file(assets / "prefabs/b.prefab", "mine");
  write_file(assets / "prefabs/b.meta", R"({"toolchain":"prefab","thumbnail":false})");
  fs::remove_all(staging);
  stage("tilesets/a.tileset.json", "{}");
  const auto plan = merge();
  EXPECT_FALSE(fs::exists(assets / "textures/a/x.png"));
  EXPECT_TRUE(fs::exists(assets / "textures/a/own.png")); // in no lock
  EXPECT_FALSE(fs::exists(assets / "prefabs/a.prefab"));
  EXPECT_FALSE(fs::exists(assets / "prefabs/a.meta"));
  EXPECT_EQ(asset("prefabs/b.prefab"), "mine");
  EXPECT_EQ(asset("prefabs/b.meta"), R"({"toolchain":"prefab","thumbnail":false})");
  EXPECT_EQ(plan.warnings.size(), 2u);
  EXPECT_EQ(ojson::parse(asset("textures/a.meta")), ojson::parse(R"({"import":{}})")); // the owner keeps its section
}

TEST_F(ImportMergeTest, FirstImportOverExistingFiles) {
  write_file(assets / "textures/a.meta", R"({"import":{},"toolchain":"fake","padding":1})");
  write_file(assets / "textures/a/x.png", "1");
  stage("textures/a.meta", R"({"toolchain":"fake","padding":1})");
  stage("textures/a/x.png", "1");
  EXPECT_TRUE(merge().conflicts.empty()); // the same: adopted

  has_base = false;
  stage("textures/a.meta", R"({"toolchain":"fake","padding":2})");
  stage("textures/a/x.png", "2");
  EXPECT_EQ(merge().conflicts, (std::vector<std::string>{"textures/a.meta (padding)", "textures/a/x.png"}));
  merge(/*overwrite=*/true);
  EXPECT_EQ(ojson::parse(asset("textures/a.meta")),
      ojson::parse(R"({"import":{},"toolchain":"fake","padding":2})")); // the section always stays
}

TEST_F(ImportMergeTest, InfoFilesAreTheUsers) {
  write_file(assets / "textures/a.info", "mine");
  stage("textures/a.info", "generated");
  stage("textures/a/x.png", "1");
  EXPECT_TRUE(merge(/*overwrite=*/true).conflicts.empty());
  EXPECT_EQ(asset("textures/a.info"), "mine");
}

TEST_F(ImportMergeTest, NothingIsWrittenThroughALinkOutside) {
  std::error_code ec;
  fs::create_directories(root / "outside");
  fs::create_directory_symlink(root / "outside", assets / "textures", ec);
  if (ec)
    GTEST_SKIP() << "no permission to create links";
  stage("textures/x.png", "1");
  import_merge_plan plan;
  std::string error;
  EXPECT_FALSE(plan_import_merge({staging, assets, "a.meta", nullptr, false}, plan, error));
  EXPECT_NE(error.find("outside"), std::string::npos);
}

} // namespace
} // namespace bdg::genie::toolchains
