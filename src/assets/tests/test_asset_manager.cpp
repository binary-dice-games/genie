// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/color.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

constexpr bison::key_t kTextureAsset = "TextureAsset"_key;
constexpr bison::key_t kFontAsset = "FontAsset"_key;
constexpr bison::key_t kShaderAsset = "ShaderAsset"_key;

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

  // Writes a shader_asset JSON manifest (plus whichever of a dummy
  // fragment_spv/legacy fragment_es300 sibling file @p with_spv/@p with_es300
  // request -- content doesn't matter, shader_asset::load_contents() just
  // checks the file is non-empty) under @p dir, and returns the manifest's
  // own sandboxed path (what gets passed to manager->load()). @p params_json/
  // @p textures_json are the raw JSON array bodies (comma-separated object
  // literals, caller-supplied so each test can declare exactly the slots it
  // needs).
  std::string write_shader_manifest(const std::string& dir, bool with_spv, bool with_es300,
      const std::string& params_json = "", const std::string& textures_json = "") {
    std::string manifest = "{";
    if (with_spv) {
      write_sandboxed_file(dir + "/frag.spv", std::string("\x01\x02\x03\x04", 4));
      manifest += "\"fragment_spv\": \"frag.spv\",";
    }
    if (with_es300) {
      write_sandboxed_file(dir + "/frag.es300.glsl", std::string("#version 300 es\nvoid main() {}\n"));
      manifest += "\"fragment_es300\": \"frag.es300.glsl\",";
    }
    manifest += "\"params\": [" + params_json + "],";
    manifest += "\"textures\": [" + textures_json + "]";
    manifest += "}";
    return write_sandboxed_file(dir + "/test.shader", genie::test::baked_shader(manifest));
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
  // Every load thread is busy, so the load cannot finish before it is checked.
  std::promise<void> release;
  std::shared_future<void> released = release.get_future().share();
  for (unsigned i = 0; i < manager->pool().worker_count(); ++i)
    manager->pool().submit([released]() -> genie::load_pool::finisher {
      released.wait();
      return {};
    });

  auto asset = manager->load(path, kTextureAsset);
  const auto state = asset ? state_of(asset) : bison::key_t{0U};
  release.set_value();

  EXPECT_EQ(state.id, "loading"_key.id);
  auto settled = wait_until_settled(path, std::chrono::seconds(5));
  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "loaded"_key.id);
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

// More loads than the pool has workers, started while the session is locked: the
// loads must all settle, since only the finisher thread waits for that lock.
TEST_F(asset_manager_fixture, ManyLoadsSettleWhileTheSessionIsLocked) {
  std::vector<std::string> paths;
  for (int i = 0; i < 40; ++i)
    paths.push_back(write_sandboxed_file("sprites/many" + std::to_string(i) + ".ppm", make_ppm(4, 4)));
  std::vector<genie::asset_ptr> assets;
  {
    auto lock = wish::context_wlock{*sync_sess};
    for (const std::string& path : paths)
      assets.push_back(manager->load(path, kTextureAsset));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (const genie::asset_ptr& a : assets) {
      while (a->state() == "loading"_key && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      EXPECT_EQ(a->state(), "loaded"_key);
    }
  }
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

TEST_F(asset_manager_fixture, ARepeatedLoadFollowsUnloadAndAdd) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));
  const auto first = manager->load(path, kTextureAsset);
  EXPECT_EQ(manager->load(path, kTextureAsset), first);
  EXPECT_EQ(manager->load(path, kTextureAsset), first);

  wait_until_settled(path, std::chrono::seconds(5));
  manager->unload(path, kTextureAsset);
  const auto second = manager->load(path, kTextureAsset);
  EXPECT_NE(second, first);

  const auto replacement = std::static_pointer_cast<genie::asset>(
      bison::dynamic::create_instance("genie"_key, kTextureAsset));
  manager->add(path, replacement);
  EXPECT_EQ(manager->load(path, kTextureAsset), replacement);
}

TEST_F(asset_manager_fixture, EveryLoadAndReloadCountsAContentGeneration) {
  auto path = write_sandboxed_file("sprites/hero.ppm", make_ppm(4, 4));
  const auto a = manager->load(path, kTextureAsset);
  wait_until_settled(path, std::chrono::seconds(5));
  EXPECT_EQ(a->content_generation(), 1u);
  EXPECT_EQ(manager->reload_all(), 1u);
  EXPECT_EQ(a->content_generation(), 2u);
}

TEST_F(asset_manager_fixture, ReloadAllCanTakeOnlyFilesWrittenSinceATime) {
  auto old_path = write_sandboxed_file("sprites/old.ppm", make_ppm(4, 4));
  auto new_path = write_sandboxed_file("sprites/new.ppm", make_ppm(4, 4));
  const auto old_asset = manager->load_sync(old_path, kTextureAsset);
  const auto new_asset = manager->load_sync(new_path, kTextureAsset);
  const auto now = std::filesystem::file_time_type::clock::now();
  std::filesystem::last_write_time(manager->file_path(old_path), now - std::chrono::hours(1));
  std::filesystem::last_write_time(manager->file_path(new_path), now);
  EXPECT_EQ(manager->reload_all(now - std::chrono::minutes(1)), 1u);
  EXPECT_EQ(old_asset->content_generation(), 1u);
  EXPECT_EQ(new_asset->content_generation(), 2u);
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

// ── shader_asset load ────────────────────────────────────────────────────────

TEST_F(asset_manager_fixture, ShaderAssetLoadsSpvAndParsesParamsAndTextures) {
  auto path = write_shader_manifest("shaders/a", /*with_spv=*/true, /*with_es300=*/true,
      R"({"name": "tint", "component_count": 3, "default_value": [1, 2, 3], "usage": "Custom"},)"
      R"({"name": "light_pos", "component_count": 3, "usage": "PrimaryLightPosition"})",
      R"({"name": "mask_tex"})");

  manager->load(path, kShaderAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kShaderAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "loaded"_key.id);
  auto* shader = dynamic_cast<genie::shader_asset*>(settled.get());
  ASSERT_NE(shader, nullptr);
  EXPECT_FALSE(shader->fragment_spv().empty());

  ASSERT_EQ(shader->param_count(), 2u);
  auto* tint = shader->param_at(0);
  ASSERT_NE(tint, nullptr);
  EXPECT_EQ(tint->get_as<std::string>("name"_key, ""), "tint");
  EXPECT_EQ(tint->get_as<int32_t>("component_count"_key, 0), 3);
  EXPECT_EQ(tint->get_as<int32_t>("usage"_key, -1), static_cast<int32_t>(genie::ShaderParamUsage::Custom));
  auto default_value = tint->get_as<std::vector<float>>("default_value"_key, {});
  ASSERT_EQ(default_value.size(), 3u);
  EXPECT_FLOAT_EQ(default_value[0], 1.0f);
  EXPECT_FLOAT_EQ(default_value[2], 3.0f);

  auto* light_pos = shader->param_at(1);
  ASSERT_NE(light_pos, nullptr);
  EXPECT_EQ(
      light_pos->get_as<int32_t>("usage"_key, -1), static_cast<int32_t>(genie::ShaderParamUsage::PrimaryLightPosition));

  ASSERT_EQ(shader->texture_count(), 1u);
  auto* mask = shader->texture_at(0);
  ASSERT_NE(mask, nullptr);
  EXPECT_EQ(mask->get_as<std::string>("name"_key, ""), "mask_tex");
}

TEST_F(asset_manager_fixture, ShaderAssetWithOnlyLegacyEs300SourceFails) {
  // The GLSL ES 3.00 stage only fed the removed web renderer
  // (spec/28_unified_deferred_rendering): without SPIR-V nothing can run it.
  auto path = write_shader_manifest("shaders/web_only", /*with_spv=*/false, /*with_es300=*/true);

  manager->load(path, kShaderAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kShaderAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "failed"_key.id);
}

TEST_F(asset_manager_fixture, ShaderAssetFailsWhenNeitherStageProvided) {
  auto path = write_shader_manifest("shaders/empty", /*with_spv=*/false, /*with_es300=*/false);

  manager->load(path, kShaderAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kShaderAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "failed"_key.id);
}

TEST_F(asset_manager_fixture, ShaderAssetRejectsFragmentPathEscapingManifestDirectory) {
  std::string path = write_sandboxed_file(
      "shaders/escape/test.shader",
      genie::test::baked_shader(R"({"fragment_spv": "../../outside.spv", "params": [], "textures": []})"));

  manager->load(path, kShaderAsset);
  auto settled = wait_until_settled(path, std::chrono::seconds(5), kShaderAsset);

  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(state_of(settled).id, "failed"_key.id);
}

// ── PrefabAsset and load_sync (spec/24_prefabs step 3) ───────────────────────

namespace {

constexpr bison::key_t kPrefabAsset = "PrefabAsset"_key;

const char* kPrefabText = R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Crate"},
    "components": [], "children": []}})";

} // namespace

TEST_F(asset_manager_fixture, LoadSyncReturnsALoadedPrefab) {
  write_sandboxed_file("p/crate.prefab", bdg::genie::test::baked_prefab(kPrefabText));
  auto a = manager->load_sync("p/crate.prefab", kPrefabAsset);
  ASSERT_TRUE(a);
  EXPECT_EQ(a->state(), "loaded"_key);
  auto* prefab = dynamic_cast<genie::prefab_asset*>(a.get());
  ASSERT_NE(prefab, nullptr);
  auto root = prefab->root_copy();
  ASSERT_TRUE(root);
  EXPECT_EQ(root->get_as<std::string>("name"_key), "Crate");
  EXPECT_EQ(manager->find("p/crate.prefab", kPrefabAsset), a) << "same cached instance";
}

TEST_F(asset_manager_fixture, LoadSyncAfterAsyncLoadSettlesToLoaded) {
  write_sandboxed_file("p/crate.prefab", bdg::genie::test::baked_prefab(kPrefabText));
  auto async_a = manager->load("p/crate.prefab", kPrefabAsset);
  auto sync_a = manager->load_sync("p/crate.prefab", kPrefabAsset);
  EXPECT_EQ(async_a, sync_a);
  EXPECT_EQ(sync_a->state(), "loaded"_key);
  auto settled = wait_until_settled("p/crate.prefab", std::chrono::seconds(5), kPrefabAsset);
  EXPECT_EQ(settled->state(), "loaded"_key) << "the async completion leaves it loaded";
}

TEST_F(asset_manager_fixture, LoadSyncOfAnInvalidPrefabFails) {
  write_sandboxed_file("p/bad.prefab", "{nope");
  auto a = manager->load_sync("p/bad.prefab", kPrefabAsset);
  EXPECT_EQ(a->state(), "failed"_key);
  // A JSON source is not a baked prefab.
  write_sandboxed_file("p/source.prefab", kPrefabText);
  EXPECT_EQ(manager->load_sync("p/source.prefab", kPrefabAsset)->state(), "failed"_key);
  EXPECT_THROW(manager->load_sync("../escape.prefab", kPrefabAsset), std::runtime_error);
}

TEST_F(asset_manager_fixture, AMissingFileIsNoErrorWhileImportsRun) {
  const auto errors = [] { return genie::log_snapshot({.min_level = genie::log_level::error}).size(); };
  write_sandboxed_file("p/bad.prefab", "{nope");
  genie::log_clear();
  manager->set_import_on_open(true);
  manager->load_sync("p/later.prefab", kPrefabAsset);
  manager->load("p/later_too.prefab", kPrefabAsset);
  wait_until_settled("p/later_too.prefab", std::chrono::seconds(5), kPrefabAsset);
  EXPECT_EQ(errors(), 0u);
  manager->load_sync("p/bad.prefab", kPrefabAsset);
  EXPECT_GE(errors(), 1u) << "a broken one is";

  genie::log_clear();
  manager->end_import_on_open();
  manager->load_sync("p/gone.prefab", kPrefabAsset);
  EXPECT_EQ(errors(), 1u);
}

TEST_F(asset_manager_fixture, PrefabRevisionChangesWithContent) {
  write_sandboxed_file("p/crate.prefab", bdg::genie::test::baked_prefab(kPrefabText));
  auto a = manager->load_sync("p/crate.prefab", kPrefabAsset);
  auto* prefab = dynamic_cast<genie::prefab_asset*>(a.get());
  const std::string rev1 = prefab->revision();
  EXPECT_FALSE(rev1.empty());
  EXPECT_EQ(a->get_as<std::string>("revision"_key), rev1);
  EXPECT_EQ(rev1, genie::prefab_content_hash(bdg::genie::test::baked_prefab(kPrefabText)))
      << "the revision hashes the baked bytes";
  std::string renamed = kPrefabText;
  renamed.replace(renamed.find("Crate"), 5, "Box");
  write_sandboxed_file("p/crate.prefab", bdg::genie::test::baked_prefab(renamed));
  manager->reload_all();
  EXPECT_NE(prefab->revision(), rev1);
}

// ── sprite_component surface (spec/42_sprite_surface) ──────────────────────────

TEST_F(asset_manager_fixture, MeshResolvedAtlasFollowsCurrentImageAndCachesPerAtlas) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(mesh->resolved_atlas(*manager), nullptr); // no image

  mesh->set_image("textures/a.atlas#one");
  auto* first = mesh->resolved_atlas(*manager);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first, manager->find("textures/a.atlas", "AtlasAsset"_key).get());
  EXPECT_EQ(mesh->current_image_name(), "one");
  EXPECT_EQ(mesh->current_atlas_path(), "textures/a.atlas");

  // Another image of the same atlas keeps the cached atlas.
  mesh->set_frame_image("textures/a.atlas#two");
  EXPECT_EQ(mesh->resolved_atlas(*manager), first);
  EXPECT_EQ(mesh->current_image_name(), "two");

  // A raw field write (RMI, undo, prefab sync) is picked up without a setter.
  mesh->clear_frame_image();
  (*mesh)["image"_key] = std::string{"textures/b.atlas#one"};
  auto* second = mesh->resolved_atlas(*manager);
  ASSERT_NE(second, nullptr);
  EXPECT_NE(second, first);
  EXPECT_EQ(second, manager->find("textures/b.atlas", "AtlasAsset"_key).get());
}

TEST_F(asset_manager_fixture, MeshShaderSynthesizesParamsAndCarriesValuesForward) {
  auto shader_path = write_shader_manifest("shaders/mesh_a", /*with_spv=*/true, /*with_es300=*/false,
      R"({"name": "tint", "component_count": 2, "default_value": [5, 6], "usage": "Custom"})",
      R"({"name": "mask"})");
  manager->load(shader_path, kShaderAsset);
  wait_until_settled(shader_path, std::chrono::seconds(5), kShaderAsset);

  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  dynamic params;
  params["name"_key] = shader_path;
  static_cast<dynamic&>(*mesh).call("set_shader_name"_key, params); // generic bison dispatch
  ASSERT_NE(mesh->resolved_shader(*manager), nullptr);

  auto shader_params = (*mesh)["shader_params"_key].as<dynamic_ptr>();
  ASSERT_NE(shader_params, nullptr);
  auto* tint = shader_params->findField<std::vector<float>>("tint"_key);
  ASSERT_NE(tint, nullptr);
  EXPECT_EQ(*tint, (std::vector<float>{5.0f, 6.0f}));
  auto textures = (*mesh)["shader_textures"_key].as<dynamic_ptr>();
  ASSERT_NE(textures, nullptr);
  // Texture slots hold paths, never asset pointers (spec/04 "Referencing
  // assets from the scene tree").
  ASSERT_NE(textures->findField<std::string>("mask"_key), nullptr);

  // An edited value survives save/load-style serialization and clone.
  (*shader_params)["tint"_key] = std::vector<float>{9.0f, 8.0f};
  auto clone = std::static_pointer_cast<genie::sprite_component>(mesh->clone_ptr());
  ASSERT_NE(clone, nullptr);
  ASSERT_NE(clone->resolved_shader(*manager), nullptr);
  auto clone_params = (*clone)["shader_params"_key].as<dynamic_ptr>();
  ASSERT_NE(clone_params, nullptr);
  EXPECT_NE(clone_params.get(), shader_params.get()); // per-instance values
  EXPECT_EQ(clone_params->get_as<std::vector<float>>("tint"_key), (std::vector<float>{9.0f, 8.0f}));

  // Clearing the shader clears the slots.
  mesh->set_shader_name("");
  EXPECT_EQ(mesh->resolved_shader(*manager), nullptr);
  auto cleared = (*mesh)["shader_params"_key].as<dynamic_ptr>();
  ASSERT_NE(cleared, nullptr);
  EXPECT_EQ(cleared->findField<std::vector<float>>("tint"_key), nullptr);
}

TEST_F(asset_manager_fixture, MeshShaderIsLoadedByTheSpriteThatNamesIt) {
  auto shader_path = write_shader_manifest("shaders/mesh_b", /*with_spv=*/true, /*with_es300=*/false,
      R"({"name": "tint", "component_count": 2, "default_value": [5, 6], "usage": "Custom"})");
  ASSERT_EQ(manager->find(shader_path, kShaderAsset), nullptr);
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["shader_name"_key] = shader_path;
  ASSERT_NE(mesh->resolved_shader(*manager), nullptr);
  wait_until_settled(shader_path, std::chrono::seconds(5), kShaderAsset);
  ASSERT_NE(mesh->resolved_shader(*manager), nullptr);
  EXPECT_EQ((*mesh)["shader_params"_key].as<dynamic_ptr>()->get_as<std::vector<float>>("tint"_key),
      (std::vector<float>{5.0f, 6.0f}));
}

TEST_F(asset_manager_fixture, MeshShaderParamsSurviveAShaderThatIsMissing) {
  // The saved values must not be replaced by an empty slot list.
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  dynamic_ptr saved{std::make_shared<dynamic>()};
  (*saved)["tint"_key] = std::vector<float>{3.0f, 4.0f};
  (*mesh)["shader_params"_key] = saved;
  (*mesh)["shader_name"_key] = std::string{"shaders/missing.shader"};
  mesh->resolved_shader(*manager);
  wait_until_settled("shaders/missing.shader", std::chrono::seconds(5), kShaderAsset);
  mesh->resolved_shader(*manager);
  EXPECT_EQ((*mesh)["shader_params"_key].as<dynamic_ptr>()->get_as<std::vector<float>>("tint"_key),
      (std::vector<float>{3.0f, 4.0f}));
}
