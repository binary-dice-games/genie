// MIT License © 2026 Binary Dice Games
/// @file test_import_lock.cpp
/// @brief Import locks and change detection
///        (spec/65_import_pipeline/DESIGN.md section 5).
#include "src/toolchains/file_hash.hpp"
#include "src/toolchains/import_lock.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <gtest/gtest.h>

#include <chrono>

namespace bdg::genie::toolchains {
namespace {

namespace fs = std::filesystem;
using test::write_file;

/// A project with one finished import: `art/hero.ase`, which names
/// `art/palette.txt`, gave `textures/hero/a.png` and `textures/hero.meta`.
class ImportLockTest : public ::testing::Test {
 protected:
  void SetUp() override {
    write_file(root / "art/hero.ase", "hero");
    write_file(root / "art/palette.txt", "red\n");
    write_file(assets / "textures/hero/a.png", "pixels");
    write_file(assets / "textures/hero.meta", "{}");
    section.importer = "fake";
    section.sources = {"../../art/hero.ase"};
    lock.importer = "fake";
    lock.version = 1;
    lock.settings = import_settings_hash(section, "hero");
    for (const char* path : {"art/palette.txt", "art/hero.ase"})
      lock.inputs.push_back({path, portable_file_hash(root / path)});
    lock.outputs = {{"textures/hero/a.png", portable_file_hash(assets / "textures/hero/a.png"), ""},
        {"textures/hero.meta", "", "{}"}};
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  import_state check(std::optional<uint32_t> version = 1) {
    file_hash_cache hashes;
    return check_import(assets / "textures/hero.meta", section, &lock, version, root, assets, hashes);
  }

  fs::path root = test::make_temp_dir("import_lock");
  fs::path assets = root / "assets";
  asset_import section;
  import_lock lock;
};

TEST_F(ImportLockTest, TextRoundTripsInAStableOrder) {
  const std::string text = import_lock_text(lock);
  EXPECT_LT(text.find("art/hero.ase"), text.find("art/palette.txt")); // sorted
  EXPECT_NE(text.find("\n    {\"path\":\"textures/hero.meta\",\"document\":{}},\n"), std::string::npos) << text;
  const fs::path file = import_lock_path(assets / "textures/hero.meta");
  EXPECT_EQ(file.filename(), "hero.import.lock");
  write_file(file, text);
  const auto read = read_import_lock(file);
  ASSERT_TRUE(read);
  EXPECT_EQ(import_lock_text(*read), text);
  EXPECT_EQ(read->version, 1u);
}

TEST_F(ImportLockTest, UnreadableLocksCountAsNone) {
  const fs::path file = root / "x.import.lock";
  EXPECT_FALSE(read_import_lock(file));
  std::string newer = import_lock_text(lock);
  newer.replace(newer.find("\"format\": 1"), 11, "\"format\": 9");
  std::string climbing = import_lock_text(lock);
  climbing.replace(climbing.find("textures/hero/a.png"), 8, "../../..");
  for (const std::string& text : {std::string{"<<<<<<< HEAD\n{"}, std::string{"{}"}, newer, climbing}) {
    write_file(file, text);
    EXPECT_FALSE(read_import_lock(file)) << text;
  }
}

TEST_F(ImportLockTest, NothingChanged) {
  EXPECT_FALSE(check().stale);
  EXPECT_FALSE(check(std::nullopt).stale);
  // New times, other line ends and edited results are no reason to import.
  fs::last_write_time(root / "art/hero.ase", fs::file_time_type::clock::now() + std::chrono::hours(1));
  write_file(root / "art/palette.txt", "red\r\n");
  write_file(assets / "textures/hero/a.png", "edited");
  const auto state = check();
  EXPECT_FALSE(state.stale) << state.reason;
  EXPECT_TRUE(state.outputs_exist);
}

TEST_F(ImportLockTest, EveryReasonToImport) {
  file_hash_cache hashes;
  EXPECT_TRUE(check_import(assets / "textures/hero.meta", section, nullptr, 1, root, assets, hashes).stale);
  EXPECT_TRUE(check(2).stale); // a newer importer

  section.options = R"({"no_prefab":true})";
  EXPECT_TRUE(check().stale);
  section.options = "{}";

  write_file(root / "art/palette.txt", "blue\n"); // only named by the source
  auto state = check();
  EXPECT_TRUE(state.stale);
  EXPECT_EQ(state.reason, "art/palette.txt changed");
  EXPECT_TRUE(state.missing_input.empty());
  write_file(root / "art/palette.txt", "red\n");

  fs::remove(assets / "textures/hero/a.png");
  state = check();
  EXPECT_TRUE(state.stale);
  EXPECT_FALSE(state.outputs_exist);
}

TEST_F(ImportLockTest, ArtThatIsNotOnThisMachine) {
  fs::remove(root / "art/palette.txt");
  EXPECT_EQ(check().missing_input, "art/palette.txt");
  // The source changed too, and may no longer name it: the importer decides.
  write_file(root / "art/hero.ase", "hero 2");
  EXPECT_TRUE(check().stale);
  EXPECT_TRUE(check().missing_input.empty());
  fs::remove(root / "art/hero.ase");
  EXPECT_EQ(check().missing_input, "../../art/hero.ase");
  // A new path that does not exist is a mistake, not missing art.
  section.sources = {"../../art/typo.ase"};
  EXPECT_TRUE(check().missing_input.empty());
}

TEST_F(ImportLockTest, AFileThatDidNotExistIsWaitedFor) {
  lock.inputs.push_back({"art/later.png", ""});
  EXPECT_FALSE(check().stale);
  write_file(root / "art/later.png", "here");
  EXPECT_TRUE(check().stale);
}

TEST_F(ImportLockTest, PathsInside) {
  EXPECT_EQ(path_inside(root, root / "art/../art/hero.ase"), "art/hero.ase");
  EXPECT_EQ(path_inside(root, root / "art/new.ase"), "art/new.ase");
  EXPECT_FALSE(path_inside(root, root / "../other"));
  EXPECT_FALSE(path_inside(root, root));
  std::error_code ec;
  fs::create_directory_symlink(root.parent_path(), root / "link", ec);
  if (!ec) // Windows needs a privilege
    EXPECT_FALSE(path_inside(root, root / "link/file"));
}

TEST_F(ImportLockTest, HashCacheFollowsTheFiles) {
  const fs::path file = root / "hashes.json";
  const std::string hash = portable_file_hash(root / "art/hero.ase");
  {
    file_hash_cache hashes(file);
    EXPECT_EQ(hashes.hash(root / "art/hero.ase"), hash);
    EXPECT_EQ(hashes.hash(root / "none"), "");
    hashes.save();
  }
  // Same time and size: answered from the cache, without reading the file.
  const auto time = fs::last_write_time(root / "art/hero.ase");
  write_file(root / "art/hero.ase", "HERO");
  fs::last_write_time(root / "art/hero.ase", time);
  EXPECT_EQ(file_hash_cache(file).hash(root / "art/hero.ase"), hash);
  fs::last_write_time(root / "art/hero.ase", time + std::chrono::seconds(5));
  EXPECT_NE(file_hash_cache(file).hash(root / "art/hero.ase"), hash);
}

} // namespace
} // namespace bdg::genie::toolchains
