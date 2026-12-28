// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/source_tree/source_tree.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using bdg::genie::parse_source_folders;
using bdg::genie::read_source_tree;
using bdg::genie::source_tree;

namespace {

void write(const fs::path& p, const std::string& text = "x") {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

/// A workspace holding a project `game` and a sibling folder `shared`.
class SourceTreeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    root_ = fs::temp_directory_path() /
        ("genie_source_tree_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(root_);
    project_ = root_ / "game";
    assets_ = project_ / "assets";
    shared_ = root_ / "shared";
    write(assets_ / "scenes" / "a.scene");
    write(shared_ / "textures" / "rock.png");
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  std::vector<bdg::genie::source_folder> parse(const std::string& folders) {
    return parse_source_folders("{\"folders\": " + folders + "}", project_, assets_, project_ / "resources");
  }

  source_tree tree() { return {assets_, parse(R"(["../shared"])")}; }

  fs::path root_, project_, assets_, shared_;
};

} // namespace

// ── Mapping ──────────────────────────────────────────────────────────────────

TEST_F(SourceTreeTest, ResolvesResourcePathsIntoFolders) {
  const source_tree t = tree();
  EXPECT_EQ(t.resolve("scenes/a.scene"), assets_ / "scenes" / "a.scene");
  EXPECT_EQ(t.resolve("shared/textures/rock.png"), shared_ / "textures" / "rock.png");
  EXPECT_EQ(t.resolve("shared"), shared_);
  EXPECT_EQ(t.resolve("shared/textures/../textures/rock.png"), shared_ / "textures" / "rock.png");
  EXPECT_EQ(t.locate("shared/textures/rock.png").prefix, "shared/");
  EXPECT_EQ(t.locate("scenes/a.scene").prefix, "");
}

TEST_F(SourceTreeTest, MapsFilesBackToResourcePaths) {
  const source_tree t = tree();
  EXPECT_EQ(t.relative(shared_ / "textures" / "rock.png").generic_string(), "shared/textures/rock.png");
  EXPECT_EQ(t.relative(shared_).generic_string(), "shared");
  EXPECT_EQ(t.relative(assets_ / "scenes" / "a.scene").generic_string(), "scenes/a.scene");
  EXPECT_TRUE(t.relative(assets_).empty());
  EXPECT_TRUE(t.relative(root_ / "elsewhere.png").empty());
}

TEST_F(SourceTreeTest, VisitsEveryFolder) {
  std::vector<std::string> all, under;
  tree().for_each_file([&](const fs::path&, const std::string& rel) { all.push_back(rel); });
  std::sort(all.begin(), all.end());
  EXPECT_EQ(all, (std::vector<std::string>{"scenes/a.scene", "shared/textures/rock.png"}));
  tree().for_each_file([&](const fs::path&, const std::string& rel) { under.push_back(rel); }, "shared/textures");
  EXPECT_EQ(under, (std::vector<std::string>{"shared/textures/rock.png"}));
}

TEST_F(SourceTreeTest, APlainPathIsATreeWithoutFolders) {
  const source_tree t = assets_;
  EXPECT_EQ(t.resolve("shared/x"), assets_ / "shared/x");
  EXPECT_TRUE(source_tree{}.empty());
}

// ── Manifest ─────────────────────────────────────────────────────────────────

TEST_F(SourceTreeTest, ReadsNamesAndPaths) {
  const auto folders = parse(R"([{"path": "../shared/", "name": "common"}])");
  ASSERT_EQ(folders.size(), 1u);
  EXPECT_EQ(folders[0].name, "common");
  EXPECT_EQ(folders[0].dir, shared_);
  EXPECT_EQ(parse(R"(["../shared/"])")[0].name, "shared");
  EXPECT_TRUE(parse_source_folders("{}", project_, assets_, project_ / "resources").empty());
}

TEST_F(SourceTreeTest, RejectsBadFolders) {
  fs::create_directories(root_ / "other" / "shared");
  fs::create_directories(shared_ / "inner");
  for (const char* bad : {
           R"("../shared")",                                  // not an array
           R"([1])",                                          // not a path
           R"(["../missing"])",                               // no such folder
           R"(["assets/scenes"])",                            // inside the assets
           R"([".."])",                                       // holds the project
           R"([{"path": "../shared", "name": "genie"}])",     // reserved
           R"([{"path": "../shared", "name": "a/b"}])",       // not a name
           R"([{"path": "../shared", "name": "scenes"}])",    // already in assets
           R"(["../shared", "../other/shared"])",             // same name twice
           R"(["../shared", {"path": "../shared/inner"}])",   // nested
       })
    EXPECT_THROW(parse(bad), std::runtime_error) << bad;
}

TEST_F(SourceTreeTest, ReadsTheManifestBesideItsAssets) {
  write(project_ / "genie.project", R"({"startup_scene": "scenes/a.scene", "folders": ["../shared"]})");
  ASSERT_EQ(read_source_tree(assets_).folders().size(), 1u);
  ASSERT_EQ(read_source_tree(assets_, project_).folders().size(), 1u);
  // Another folder's assets are none of that project's.
  fs::create_directories(project_ / "scratch");
  EXPECT_TRUE(read_source_tree(project_ / "scratch").folders().empty());

  write(project_ / "genie.project", R"({"folders": ["../missing"]})");
  EXPECT_THROW(read_source_tree(assets_), std::runtime_error);
}
