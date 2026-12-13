// MIT License © 2026 Binary Dice Games
/**
 * @file test_pending_bakes.cpp
 * @brief Tests of the `.meta` edits waiting for a bake
 *        (spec/09_editor/DESIGN.md "Asset settings").
 */
#include "src/editor/pending_bakes.hpp"
#include "src/packaging/tests/scratch_dir.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace genie = bdg::genie;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

class PendingBakesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
        ("genie_pending_bakes_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(dir_);
    fs::create_directories(dir_);
    entry_ = {"textures/a.atlas", dir_ / "a.meta", dir_ / "a.atlas"};
    write(entry_.meta, "v1");
    write(entry_.baked, "baked");
    fs::last_write_time(entry_.baked, fs::file_time_type::clock::now() - 1h);
  }
  void TearDown() override {
    fs::remove_all(dir_);
  }

  static void write(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
  }
  /// Rewrites the `.meta` as an editor command does.
  void edit(const std::string& previous, const std::string& text) {
    write(entry_.meta, text);
    bakes_.note_edit(entry_, previous);
  }
  /// What a bake does to the outputs: write the baked file now.
  void write_baked() {
    fs::last_write_time(entry_.baked, fs::file_time_type::clock::now() + 1h);
  }

  fs::path dir_;
  genie::pending_bakes::entry entry_;
  genie::pending_bakes bakes_;
};

} // namespace

TEST_F(PendingBakesTest, AnEditIsPendingUntilTheTextIsRestored) {
  EXPECT_TRUE(bakes_.pending().empty());
  edit("v1", "v2");
  ASSERT_EQ(bakes_.pending().size(), 1u);
  EXPECT_TRUE(bakes_.contains("textures/a.atlas#hero"));
  edit("v2", "v3");
  EXPECT_EQ(bakes_.pending().size(), 1u);
  edit("v3", "v1");
  EXPECT_TRUE(bakes_.pending().empty());
}

TEST_F(PendingBakesTest, ABakeByAnyoneClearsIt) {
  edit("v1", "v2");
  write_baked();
  EXPECT_TRUE(bakes_.pending().empty());
}

TEST_F(PendingBakesTest, AFailedBakeKeepsIt) {
  edit("v1", "v2");
  bakes_.begin_bake();
  bakes_.end_bake();
  EXPECT_EQ(bakes_.pending().size(), 1u);
}

TEST_F(PendingBakesTest, AnEditMadeWhileBakingStaysPending) {
  edit("v1", "v2");
  bakes_.begin_bake();
  edit("v2", "v3");
  // The bake, which read "v2", writes its output after that edit.
  fs::last_write_time(entry_.baked, fs::file_time_type::clock::now());
  bakes_.end_bake();
  EXPECT_EQ(bakes_.pending().size(), 1u);
  // Restoring what that bake read leaves nothing to do.
  edit("v3", "v2");
  EXPECT_TRUE(bakes_.pending().empty());
}
