// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/tests/test_support.hpp"

#include <chrono>
#include <fstream>
#include <iterator>

namespace toolchains = bdg::genie::toolchains;

namespace {

struct AssetProcessorTest : public ::testing::Test {
  std::filesystem::path assets_dir;
  std::filesystem::path output_dir;
  toolchains::toolchain_registry registry;
  std::shared_ptr<toolchains::test::fake_toolchain> fake;

  void SetUp() override {
    std::string label =
        ::testing::UnitTest::GetInstance()->current_test_info()->name();
    assets_dir = toolchains::test::make_temp_dir(label + "_assets");
    output_dir = toolchains::test::make_temp_dir(label + "_output");
    fake = std::make_shared<toolchains::test::fake_toolchain>("fake");
    registry.register_toolchain(fake);
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(assets_dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  // Writes assets_dir/[subdir/]<name>.meta + a same-named ".src" source
  // file, wired to the "fake" toolchain via a single "fragment" role.
  void write_asset(const std::string& name, const std::string& subdir = "") {
    std::filesystem::path dir =
        subdir.empty() ? assets_dir : assets_dir / subdir;
    std::filesystem::create_directories(dir);

    std::ofstream src(dir / (name + ".src"), std::ios::trunc);
    src << "source contents";
    src.close();

    std::ofstream meta(dir / (name + ".meta"), std::ios::trunc);
    meta
        << "{\"toolchain\": \"fake\", \"sources\": [{\"role\": \"fragment\", \"path\": \""
        << name << ".src\"}]}";
  }

  toolchains::asset_processor make_processor(bool force = false) {
    toolchains::asset_processor_options options;
    options.assets_dir = assets_dir;
    options.output_dir = output_dir;
    options.worker_count = 4;
    options.force = force;
    return toolchains::asset_processor(std::move(options), registry);
  }

  // Advances @p path's mtime well into the future, guaranteeing a change
  // regardless of the filesystem's timestamp resolution.
  static void bump_mtime(const std::filesystem::path& path) {
    std::filesystem::last_write_time(
        path,
        std::filesystem::file_time_type::clock::now() +
            std::chrono::seconds(5));
  }
};

} // namespace

TEST_F(AssetProcessorTest, FreshAssetGetsProcessed) {
  write_asset("a");

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_TRUE(results[0].processed);
  EXPECT_TRUE(results[0].success) << results[0].error;
  EXPECT_EQ(fake->call_count(), 1);
  EXPECT_TRUE(std::filesystem::exists(output_dir / "a.fake"));
}

TEST_F(AssetProcessorTest, SecondRunSkipsUpToDateAsset) {
  write_asset("a");
  ASSERT_TRUE(make_processor().run()[0].success);
  ASSERT_EQ(fake->call_count(), 1);

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_FALSE(results[0].processed);
  EXPECT_TRUE(results[0].success);
  EXPECT_EQ(fake->call_count(), 1); // not called again
}

TEST_F(AssetProcessorTest, EditingSourceTriggersReprocess) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);

  std::ofstream(assets_dir / "a.src", std::ios::trunc) << "edited contents";
  bump_mtime(assets_dir / "a.src");

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_TRUE(results[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
}

TEST_F(AssetProcessorTest, EditingMetaFileTriggersReprocess) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);

  std::ofstream(assets_dir / "a.meta", std::ios::app) << " ";
  bump_mtime(assets_dir / "a.meta");

  auto results = make_processor().run();
  EXPECT_TRUE(results[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
}

// A fresh checkout or an unpacked release archive changes every timestamp
// but no byte: the bake stays up to date (docs/releases.md).
TEST_F(AssetProcessorTest, TouchingWithoutEditingKeepsTheBake) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);

  bump_mtime(assets_dir / "a.src");
  bump_mtime(assets_dir / "a.meta");

  auto second = make_processor().run();
  ASSERT_EQ(second.size(), 1u);
  EXPECT_TRUE(second[0].success) << second[0].error;
  EXPECT_FALSE(second[0].processed);
  EXPECT_EQ(fake->call_count(), 1);

  // The new timestamps were recorded: a third run needs no content check
  // to agree, and an edit after that still rebakes.
  EXPECT_FALSE(make_processor().run()[0].processed);
  std::ofstream(assets_dir / "a.src", std::ios::trunc) << "edited contents";
  EXPECT_TRUE(make_processor().run()[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
}

TEST_F(
    AssetProcessorTest,
    DeletingOutputTriggersReprocessEvenWithUnchangedSignature) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);
  ASSERT_TRUE(std::filesystem::remove(output_dir / "a.fake"));

  auto results = make_processor().run();
  EXPECT_TRUE(results[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
  EXPECT_TRUE(std::filesystem::exists(output_dir / "a.fake"));
}

TEST_F(AssetProcessorTest, ForceReprocessesEvenWhenUpToDate) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);

  auto results = make_processor(/*force=*/true).run();
  EXPECT_TRUE(results[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
}

TEST_F(AssetProcessorTest, UnknownToolchainProducesCleanFailure) {
  std::filesystem::create_directories(assets_dir);
  std::ofstream src(assets_dir / "a.src", std::ios::trunc);
  src << "x";
  src.close();
  std::ofstream meta(assets_dir / "a.meta", std::ios::trunc);
  meta
      << R"({"toolchain": "does_not_exist", "sources": [{"role": "fragment", "path": "a.src"}]})";
  meta.close();

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_FALSE(results[0].success);
  EXPECT_FALSE(results[0].error.empty());
  EXPECT_EQ(fake->call_count(), 0);
}

TEST_F(AssetProcessorTest, MissingSourceFileProducesCleanFailure) {
  std::filesystem::create_directories(assets_dir);
  std::ofstream meta(assets_dir / "a.meta", std::ios::trunc);
  meta
      << R"({"toolchain": "fake", "sources": [{"role": "fragment", "path": "missing.src"}]})";
  meta.close();

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_FALSE(results[0].success);
  EXPECT_FALSE(results[0].error.empty());
  EXPECT_EQ(fake->call_count(), 0);
}

TEST_F(AssetProcessorTest, TwoIndependentAssetsBothProcessSuccessfully) {
  write_asset("a", "sub_a");
  write_asset("b", "sub_b");

  auto results = make_processor().run();
  ASSERT_EQ(results.size(), 2u);
  for (const auto& r : results) {
    EXPECT_TRUE(r.success) << r.error;
    EXPECT_TRUE(r.processed);
  }
  EXPECT_EQ(fake->call_count(), 2);
  EXPECT_TRUE(std::filesystem::exists(output_dir / "sub_a" / "a.fake"));
  EXPECT_TRUE(std::filesystem::exists(output_dir / "sub_b" / "b.fake"));
}

TEST_F(AssetProcessorTest, DirectorySourceTriggersReprocessWhenContentsChange) {
  // A .meta source role naming a whole directory (texture_atlas_toolchain's
  // "images" role shape) rather than a single file -- compute_signature()
  // must hash the directory's *contents*, not the directory itself
  // (std::filesystem::file_size() on a directory is undefined/throwing).
  std::filesystem::create_directories(assets_dir / "images");
  std::ofstream img1(assets_dir / "images" / "a.png", std::ios::trunc);
  img1 << "fake image bytes";
  img1.close();

  std::ofstream meta(assets_dir / "a.meta", std::ios::trunc);
  meta << R"({"toolchain": "fake", "sources": [{"role": "images", "path": "images"}]})";
  meta.close();

  auto first = make_processor().run();
  ASSERT_EQ(first.size(), 1u);
  EXPECT_TRUE(first[0].success) << first[0].error;
  ASSERT_EQ(fake->call_count(), 1);

  // Re-running with no change to the directory's contents is up to date.
  auto second = make_processor().run();
  EXPECT_TRUE(second[0].success) << second[0].error;
  EXPECT_FALSE(second[0].processed);
  EXPECT_EQ(fake->call_count(), 1);

  // Adding a new file inside the source directory (the .meta itself is
  // untouched) must still invalidate the cache.
  std::ofstream img2(assets_dir / "images" / "b.png", std::ios::trunc);
  img2 << "another fake image";
  img2.close();

  auto third = make_processor().run();
  EXPECT_TRUE(third[0].success) << third[0].error;
  EXPECT_TRUE(third[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
}

TEST_F(AssetProcessorTest, NoMetaFilesReturnsEmptyResults) {
  std::filesystem::create_directories(assets_dir);
  EXPECT_TRUE(make_processor().run().empty());
}

TEST_F(AssetProcessorTest, MissingAssetsDirReturnsEmptyResultsWithoutThrowing) {
  std::filesystem::remove_all(assets_dir);
  EXPECT_TRUE(make_processor().run().empty());
}

// A cache written before content hashes existed gains them on the next run,
// so a later timestamp-only change keeps the bake.
// The editor's Save writes the baked file and the source. Reverting the source
// brings back the bytes the cache knows, but the output is not their bake.
TEST_F(AssetProcessorTest, RevertedSourceRebakesAnOverwrittenOutput) {
  write_asset("a");
  make_processor().run();
  ASSERT_EQ(fake->call_count(), 1);

  std::ofstream(output_dir / "a.fake", std::ios::trunc) << "saved by the editor";
  bump_mtime(assets_dir / "a.src"); // saved, then reverted

  EXPECT_TRUE(make_processor().run()[0].processed);
  EXPECT_EQ(fake->call_count(), 2);
  EXPECT_FALSE(make_processor().run()[0].processed);
}

TEST_F(AssetProcessorTest, OldCacheEntriesGainAContentHash) {
  write_asset("a");
  make_processor().run();
  const auto cache_path = output_dir / toolchains::kAssetCacheFileName;
  std::string text;
  {
    std::ifstream in(cache_path);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  const auto at = text.find(", \"content\": \"");
  ASSERT_NE(at, std::string::npos) << text;
  text.erase(at, text.find('"', at + 14) + 1 - at); // drop the content field
  std::ofstream(cache_path, std::ios::trunc) << text;

  EXPECT_FALSE(make_processor().run()[0].processed); // signature still matches
  bump_mtime(assets_dir / "a.src");
  EXPECT_FALSE(make_processor().run()[0].processed); // checked by content
  EXPECT_EQ(fake->call_count(), 1);
}

// ── External folders ─────────────────────────────────────────────────────────

TEST_F(AssetProcessorTest, BakesFoldersUnderTheirNames) {
  const auto shared = toolchains::test::make_temp_dir("shared_folder");
  const auto run = [&] {
    toolchains::asset_processor_options options;
    options.assets_dir = assets_dir;
    options.folders = {{"common", shared}};
    options.output_dir = output_dir;
    return toolchains::asset_processor(std::move(options), registry).run();
  };
  write_asset("local");
  std::filesystem::create_directories(shared / "fx");
  std::ofstream(shared / "fx" / "rock.src") << "rock";
  std::ofstream(shared / "fx" / "rock.meta")
      << R"({"toolchain": "fake", "sources": [{"role": "fragment", "path": "rock.src"}]})";
  // A source in another folder of the tree, by resource path.
  std::ofstream(assets_dir / "borrowed.meta")
      << R"({"toolchain": "fake", "sources": [{"role": "fragment", "path": "common/fx/rock.src"}]})";

  const auto first = run();
  ASSERT_EQ(first.size(), 3u);
  for (const auto& r : first)
    EXPECT_TRUE(r.success) << r.error;
  const auto records = toolchains::read_asset_cache(output_dir);
  ASSERT_EQ(records.size(), 3u);
  EXPECT_EQ(records[1].meta_path, "common/fx/rock.meta");
  ASSERT_FALSE(records[1].outputs.empty());
  EXPECT_EQ(records[1].outputs.front().rfind("common/fx/", 0), 0u) << records[1].outputs.front();
  EXPECT_TRUE(std::filesystem::exists(output_dir / records[1].outputs.front()));

  for (const auto& r : run()) // nothing changed: the cache knows the folder
    EXPECT_FALSE(r.processed) << r.meta_path;
  std::filesystem::remove_all(shared);
}
