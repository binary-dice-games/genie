// MIT License © 2026 Binary Dice Games
/// @file test_vfs.cpp
/// @brief Tests for genie's virtual file system (spec/36_asset_packages).
#include "src/packaging/tests/memory_source.hpp"
#include "src/packaging/vfs.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace bdg::genie;
using bdg::genie::testing::memory_source;

namespace {

/// @brief Per-test scratch directory, removed on destruction.
struct scratch_dir {
  std::filesystem::path path;
  scratch_dir() {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    path = std::filesystem::temp_directory_path() /
        (std::string("genie_vfs_") + info->test_suite_name() + "_" + info->name() + "_" +
         std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
  }
  ~scratch_dir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  void write(const std::string& rel, const std::string& text) const {
    auto p = path / rel;
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
  }
};

} // namespace

// ── normalize ────────────────────────────────────────────────────────────────

TEST(VfsNormalize, CleansSeparatorsAndRejectsEscapes) {
  EXPECT_EQ(vfs::normalize("a/./b//c.txt"), "a/b/c.txt");
  EXPECT_EQ(vfs::normalize("a\\b.txt"), "a/b.txt");
  EXPECT_EQ(vfs::normalize("../x"), "");
  EXPECT_EQ(vfs::normalize("a/../x"), "");
  EXPECT_EQ(vfs::normalize("/etc/passwd"), "");
  EXPECT_EQ(vfs::normalize("C:/x"), "");
}

// ── Disk backend ─────────────────────────────────────────────────────────────

TEST(VfsDisk, ReadsSeeksAndLists) {
  scratch_dir dir;
  dir.write("textures/a.txt", "hello world");
  dir.write("b.txt", "b");
  auto fs = std::make_shared<file_system>(dir.path);

  EXPECT_EQ(fs->read_all("textures/a.txt").value_or(""), "hello world");
  auto r = fs->open("textures/a.txt");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->size(), 11U);
  ASSERT_TRUE(r->seek(6));
  char buf[5];
  EXPECT_EQ(r->read(buf, 5), 5U);
  EXPECT_EQ(std::string(buf, 5), "world");
  EXPECT_EQ(r->read(buf, 5), 0U);

  EXPECT_FALSE(fs->open("missing.txt"));
  EXPECT_FALSE(fs->open("../outside.txt"));
  EXPECT_TRUE(fs->exists("b.txt"));
  auto names = fs->list("");
  EXPECT_EQ(names, (std::vector<std::string>{"b.txt", "textures/"}));
}

// ── Mounts ───────────────────────────────────────────────────────────────────

TEST(VfsMounts, NewestMountFirstThenDisk) {
  scratch_dir dir;
  dir.write("a.txt", "disk");
  dir.write("only_disk.txt", "d");
  auto fs = std::make_shared<file_system>(dir.path);
  fs->mount(std::make_shared<memory_source>("old", std::map<std::string, std::string>{{"a.txt", "old"}, {"x.txt", "x"}}));
  fs->mount(std::make_shared<memory_source>("new", std::map<std::string, std::string>{{"a.txt", "new"}}));

  EXPECT_EQ(fs->read_all("a.txt").value_or(""), "new");
  EXPECT_EQ(fs->source_of("a.txt"), "new");
  EXPECT_EQ(fs->read_all("x.txt").value_or(""), "x");
  EXPECT_EQ(fs->read_all("only_disk.txt").value_or(""), "d");
  EXPECT_EQ(fs->source_of("only_disk.txt"), "");
  EXPECT_EQ(fs->mounted(), (std::vector<std::string>{"new", "old"}));

  EXPECT_TRUE(fs->unmount("new"));
  EXPECT_FALSE(fs->unmount("new"));
  EXPECT_EQ(fs->read_all("a.txt").value_or(""), "old");
  EXPECT_TRUE(fs->unmount("old"));
  EXPECT_EQ(fs->read_all("a.txt").value_or(""), "disk");
}

TEST(VfsMounts, OpenReaderSurvivesUnmount) {
  scratch_dir dir;
  auto fs = std::make_shared<file_system>(dir.path);
  fs->mount(std::make_shared<memory_source>("pkg", std::map<std::string, std::string>{{"m.ogg", "music"}}));
  auto r = fs->open("m.ogg");
  ASSERT_TRUE(r);
  fs->unmount("pkg");
  char buf[5];
  EXPECT_EQ(r->read(buf, 5), 5U);
  EXPECT_EQ(std::string(buf, 5), "music");
  EXPECT_FALSE(fs->open("m.ogg"));
}

TEST(VfsMounts, ListMergesMountsAndDisk) {
  scratch_dir dir;
  dir.write("scenes/disk.scene", "x");
  auto fs = std::make_shared<file_system>(dir.path);
  fs->mount(std::make_shared<memory_source>(
      "pkg", std::map<std::string, std::string>{{"scenes/a.scene", "a"}, {"scenes/sub/b.scene", "b"}}));
  EXPECT_EQ(fs->list("scenes"), (std::vector<std::string>{"a.scene", "disk.scene", "sub/"}));
}

TEST(VfsMounts, FilterRefusesReadsWithMessage) {
  scratch_dir dir;
  dir.write("a.txt", "a");
  auto fs = std::make_shared<file_system>(dir.path);
  fs->set_filter([](const std::string& rel) -> std::optional<std::string> {
    if (rel == "a.txt")
      return std::string("a.txt is not linked");
    return std::nullopt;
  });
  EXPECT_FALSE(fs->open("a.txt"));
  EXPECT_EQ(fs->last_filter_error(), "a.txt is not linked");
  EXPECT_TRUE(fs->exists("a.txt"));
  fs->set_filter({});
  EXPECT_TRUE(fs->open("a.txt"));
}

TEST(VfsMounts, ConcurrentReadsDuringMountChanges) {
  scratch_dir dir;
  auto fs = std::make_shared<file_system>(dir.path);
  fs->mount(std::make_shared<memory_source>("base", std::map<std::string, std::string>{{"f.txt", "base"}}));
  std::atomic<bool> stop{false};
  std::atomic<int> bad{0};
  std::vector<std::thread> readers;
  for (int t = 0; t < 4; ++t)
    readers.emplace_back([&] {
      while (!stop.load()) {
        auto v = fs->read_all("f.txt");
        if (!v || (*v != "base" && *v != "top"))
          ++bad;
      }
    });
  for (int i = 0; i < 500; ++i) {
    fs->mount(std::make_shared<memory_source>("top", std::map<std::string, std::string>{{"f.txt", "top"}}));
    fs->unmount("top");
  }
  stop = true;
  for (auto& t : readers)
    t.join();
  EXPECT_EQ(bad.load(), 0);
}

// ── Routing by registered root ───────────────────────────────────────────────

TEST(VfsRouting, AbsolutePathsUnderARegisteredRootUseItsMounts) {
  scratch_dir dir;
  dir.write("disk.txt", "disk");
  auto fs = std::make_shared<file_system>(dir.path);
  fs->register_root();
  fs->mount(std::make_shared<memory_source>("pkg", std::map<std::string, std::string>{{"sub/m.txt", "mounted"}}));

  EXPECT_EQ(vfs::read_all(dir.path / "sub" / "m.txt").value_or(""), "mounted");
  EXPECT_EQ(vfs::read_all(dir.path / "disk.txt").value_or(""), "disk");
  EXPECT_TRUE(vfs::exists(dir.path / "sub/m.txt"));
  EXPECT_EQ(vfs::file_size(dir.path / "sub/m.txt").value_or(0), 7U);
  char head[3];
  EXPECT_EQ(vfs::read_prefix(dir.path / "sub/m.txt", head, 3), 3U);

  fs->unregister_root();
  EXPECT_FALSE(vfs::read_all(dir.path / "sub" / "m.txt"));
  EXPECT_EQ(vfs::read_all(dir.path / "disk.txt").value_or(""), "disk");
}

TEST(VfsRouting, DestroyedFileSystemFallsBackToDisk) {
  scratch_dir dir;
  dir.write("f.txt", "disk");
  {
    auto fs = std::make_shared<file_system>(dir.path);
    fs->register_root();
    fs->mount(std::make_shared<memory_source>("pkg", std::map<std::string, std::string>{{"f.txt", "pkg"}}));
    EXPECT_EQ(vfs::read_all(dir.path / "f.txt").value_or(""), "pkg");
  }
  EXPECT_EQ(vfs::read_all(dir.path / "f.txt").value_or(""), "disk");
}

TEST(VfsMounts, DirectoriesComeFromEntryPrefixesAndDisk) {
  scratch_dir dir;
  dir.write("disk_dir/x.txt", "x");
  auto fs = std::make_shared<file_system>(dir.path);
  fs->mount(std::make_shared<memory_source>("pkg", std::map<std::string, std::string>{{"scripts/common/a.py", "a"}}));
  EXPECT_TRUE(fs->is_directory("scripts"));
  EXPECT_TRUE(fs->is_directory("scripts/common"));
  EXPECT_FALSE(fs->is_directory("scripts/common/a.py"));
  EXPECT_FALSE(fs->is_directory("scripts/com"));
  EXPECT_TRUE(fs->is_directory("disk_dir"));
  fs->register_root();
  EXPECT_TRUE(vfs::is_directory(dir.path / "scripts" / "common"));
}

TEST(VfsMounts, DescribeMissingUsesTheFilterThenTheHint) {
  scratch_dir dir;
  auto fs = std::make_shared<file_system>(dir.path);
  fs->register_root();
  EXPECT_EQ(vfs::describe_missing(dir.path / "a.png"), "");
  fs->set_missing_hint([](const std::string& rel) { return "in package \"p\" (" + rel + ")"; });
  EXPECT_EQ(vfs::describe_missing(dir.path / "a.png"), " (in package \"p\" (a.png))");
  fs->set_filter([](const std::string&) { return std::optional<std::string>{"not linked"}; });
  EXPECT_EQ(fs->describe_missing("a.png"), "not linked");
}
