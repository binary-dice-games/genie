// MIT License © 2026 Binary Dice Games
// Tests for the script debugger's path mapping
// (spec/58_script_debugger/DESIGN.md section 4.4).
#include "src/script_debug/script_paths.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

using bdg::genie::project_script_paths;
namespace fs = std::filesystem;

namespace {

// ── Fixture: a project source tree, a baked tree and a client checkout ──

class ScriptDebugPathsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    root_ = fs::temp_directory_path() /
        ("genie_dbg_paths_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
         ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root_);
    touch(root_ / "engine" / "assets" / "scripts" / "a.py");
    touch(root_ / "baked" / "scripts" / "b.py");
    touch(root_ / "client" / "assets" / "scripts" / "a.py");
    touch(root_ / "client" / "assets" / "scripts" / "b.py");
  }
  void TearDown() override {
    fs::remove_all(root_);
  }
  static void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream{p} << "x = 1\n";
  }
  project_script_paths make() {
    return project_script_paths(root_ / "engine" / "assets", root_ / "baked",
                                [](const std::string& asset) -> std::optional<std::string> {
                                  if (asset == "scripts/packed.py")
                                    return std::string{"y = 2\n"};
                                  return std::nullopt;
                                });
  }
  static std::string norm(const fs::path& p) {
    return p.lexically_normal().string();
  }
  fs::path root_;
};

}  // namespace

TEST_F(ScriptDebugPathsTest, PrefersTheClientCheckoutThenSourceThenBaked) {
  auto paths = make();
  EXPECT_EQ(paths.to_source("scripts/a.py")["path"], norm(root_ / "engine" / "assets" / "scripts" / "a.py"));
  EXPECT_EQ(paths.to_source("scripts/b.py")["path"], norm(root_ / "baked" / "scripts" / "b.py"));
  paths.set_client_root(root_ / "client");
  EXPECT_EQ(paths.to_source("scripts/a.py")["path"], norm(root_ / "client" / "assets" / "scripts" / "a.py"));
  // Only baked on the engine side: the client's copy is still the one shown.
  EXPECT_EQ(paths.to_source("scripts/b.py")["path"], norm(root_ / "client" / "assets" / "scripts" / "b.py"));
}

TEST_F(ScriptDebugPathsTest, MapsClientPathsBackToAssetPaths) {
  auto paths = make();
  paths.set_client_root(root_ / "client");
  nlohmann::json source = {{"path", (root_ / "client" / "assets" / "scripts" / "a.py").string()}};
  EXPECT_EQ(paths.to_asset(source), "scripts/a.py");
  source["path"] = (root_ / "baked" / "scripts" / "b.py").string();
  EXPECT_EQ(paths.to_asset(source), "scripts/b.py");
  source["path"] = (root_ / "elsewhere" / "c.py").string();
  EXPECT_EQ(paths.to_asset(source), std::nullopt);
}

TEST_F(ScriptDebugPathsTest, PackagedScriptsBecomeSourceReferences) {
  auto paths = make();
  auto source = paths.to_source("scripts/packed.py");
  ASSERT_TRUE(source.contains("sourceReference"));
  EXPECT_FALSE(source.contains("path"));
  const int ref = source["sourceReference"];
  EXPECT_EQ(paths.to_source("scripts/packed.py")["sourceReference"], ref);
  EXPECT_EQ(paths.source_text(ref), "y = 2\n");
  EXPECT_EQ(paths.to_asset(source), "scripts/packed.py");
  EXPECT_EQ(paths.source_text(ref + 1), std::nullopt);
}
