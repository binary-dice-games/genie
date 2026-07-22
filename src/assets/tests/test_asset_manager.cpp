// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

constexpr bison::key_t kTextureAsset = "TextureAsset"_key;
constexpr bison::key_t kFontAsset = "FontAsset"_key;

// A minimal, magic-number-valid TTF header -- font_asset::load_contents()
// only checks the leading 4-byte SFNT signature, never parses real tables,
// so this is enough to exercise the "valid" decode path.
std::string make_ttf() {
  return std::string("\x00\x01\x00\x00", 4) + std::string(8, '\0');
}

// Builds a binary PPM (P6) image of the given size -- the simplest format
// stb_image decodes, so tests need no external image library or fixture
// file. Every pixel is opaque red; content doesn't matter, only that it
// decodes.
std::string make_ppm(int width, int height) {
  std::string out = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
  out.append(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3, '\xFF');
  return out;
}

// One session's worth of state: a synchronized wish::context (providing a
// real sandboxed resource_dir) plus an asset_manager pointed at it -- the
// "in-memory or temp-dir session context" the plan calls for.
struct asset_manager_fixture : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr manager;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();

    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;

    manager = genie::asset_manager::instantiate(resource_dir, sync_sess);
  }

  // Writes @p contents to @p rel_path under the session sandbox, creating any
  // intermediate directories, and returns rel_path unchanged for convenience.
  std::string write_sandboxed_file(const std::string& rel_path, const std::string& contents) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::binary);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    return rel_path;
  }

  bison::key_t state_of(const genie::asset_ptr& asset) {
    return (*asset)["state"_key].as<bison::key_t>();
  }

  // Polls find(name) until its state stops being "loading" or @p timeout
  // elapses -- background decode completion has no other observable signal
  // from the test's own thread.
  genie::asset_ptr wait_until_settled(
      const std::string& name, std::chrono::milliseconds timeout, bison::key_t klass = kTextureAsset) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      if (auto found = manager->find(name, klass); found && state_of(found).id != "loading"_key.id)
        return found;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return manager->find(name, klass);
  }
};

} // namespace

// ── load() ────────────────────────────────────────────────────────────────────

TEST_F(asset_manager_fixture, LoadReturnsImmediatelyForALargeImage) {
  auto path = write_sandboxed_file("sprites/big.ppm", make_ppm(512, 512));

  auto start = std::chrono::steady_clock::now();
  auto asset = manager->load(path, kTextureAsset);
  auto elapsed = std::chrono::steady_clock::now() - start;

  ASSERT_NE(asset, nullptr);
  EXPECT_LT(elapsed, std::chrono::milliseconds(200));
}

TEST_F(asset_manager_fixture, StateIsLoadingImmediatelyAfterLoad) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(256, 256));

  auto asset = manager->load(path, kTextureAsset);

  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(state_of(asset).id, "loading"_key.id);
}

TEST_F(asset_manager_fixture, FindEventuallyObservesLoadedForAValidImage) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));

  manager->load(path, kTextureAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5));

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "loaded"_key.id);
}

TEST_F(asset_manager_fixture, OnCompleteCallbackFiresWithSuccessForAValidImage) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));

  std::promise<std::pair<genie::asset_ptr, bool>> callback_result;
  auto future = callback_result.get_future();
  auto loaded = manager->load(path, kTextureAsset, [&](const genie::asset_ptr& asset, bool success) {
    callback_result.set_value({asset, success});
  });

  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  auto [callback_asset, success] = future.get();
  EXPECT_TRUE(success);
  EXPECT_EQ(callback_asset, loaded);
  EXPECT_EQ(state_of(callback_asset).id, "loaded"_key.id);
}

TEST_F(asset_manager_fixture, LoadOutsideSandboxThrows) {
  EXPECT_THROW(manager->load("../outside.ppm", kTextureAsset), std::runtime_error);
}

TEST_F(asset_manager_fixture, ConcurrentLoadOfSamePathStartsOnlyOneDecode) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));

  genie::asset_ptr a, b;
  std::thread t1([&] { a = manager->load(path, kTextureAsset); });
  std::thread t2([&] { b = manager->load(path, kTextureAsset); });
  t1.join();
  t2.join();

  wait_until_settled(path, std::chrono::seconds(5));

  ASSERT_NE(a, nullptr);
  EXPECT_EQ(a, b);
  EXPECT_EQ(manager->debug_decode_count(), 1);
}

// ── unload() ──────────────────────────────────────────────────────────────────

TEST_F(asset_manager_fixture, UnloadRemovesAssetFromFind) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));
  manager->load(path, kTextureAsset);

  ASSERT_NE(manager->find(path, kTextureAsset), nullptr);
  manager->unload(path, kTextureAsset);
  EXPECT_EQ(manager->find(path, kTextureAsset), nullptr);
}

// ── per-class collections ────────────────────────────────────────────────────

TEST_F(asset_manager_fixture, FindWithADifferentClassDoesNotSeeAnotherClassesAsset) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));
  manager->load(path, kTextureAsset);

  ASSERT_NE(manager->find(path, kTextureAsset), nullptr);
  // Same resolved path, different (unregistered-for-this-purpose) class key:
  // must be treated as a distinct, empty collection, not the TextureAsset one.
  EXPECT_EQ(manager->find(path, "SoundAsset"_key), nullptr);
}

// ── font_asset load/find ─────────────────────────────────────────────────────

TEST_F(asset_manager_fixture, FindEventuallyObservesLoadedForAValidFont) {
  auto path = write_sandboxed_file("fonts/roboto.ttf", make_ttf());

  manager->load(path, kFontAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kFontAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "loaded"_key.id);
}

TEST_F(asset_manager_fixture, FindEventuallyObservesFailedForAnInvalidFont) {
  auto path = write_sandboxed_file("fonts/bad.ttf", std::string("not a font"));

  manager->load(path, kFontAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kFontAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "failed"_key.id);
}

TEST_F(asset_manager_fixture, FontAssetGetsItsOwnCollectionSeparateFromTextureAsset) {
  auto path = write_sandboxed_file("fonts/roboto.ttf", make_ttf());
  manager->load(path, kFontAsset);
  wait_until_settled(path, std::chrono::seconds(5), kFontAsset);

  ASSERT_NE(manager->find(path, kFontAsset), nullptr);
  EXPECT_EQ(manager->find(path, kTextureAsset), nullptr);
}
