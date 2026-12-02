// MIT License © 2026 Binary Dice Games
/// @file test_package_scenes.cpp
/// @brief Scene load/unload and package references: acquire before
///        release, deferred unmount (spec/36 step 7).
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <thread>

using namespace bdg::genie;
using namespace bdg::bison;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief Packages `core` (startup), `shared`, `forest` and `cave`; scenes
///        `forest.scene` (needs forest + shared) and `cave.scene` (needs
///        cave + shared), each in its own package.
class PackageScenesTest : public ::testing::Test {
 protected:
  scratch_dir dir;
  package_catalog catalog;
  file_system_ptr files;
  package_manager_ptr pm;
  scene_manager_ptr scenes;

  void SetUp() override {
    register_engine_classes();
    const std::string empty_scene = scene_bytes();
    write_package("core", {{"main.scene", empty_scene}});
    write_package("shared", {{"shared/music.ogg", "music"}});
    write_package("forest", {{"forest.scene", empty_scene}});
    write_package("cave", {{"cave.scene", empty_scene}});
    catalog.startup_package = "core";
    catalog.scenes["main.scene"] = {};
    catalog.scenes["forest.scene"] = {"forest", "shared"};
    catalog.scenes["cave.scene"] = {"cave", "shared"};
    write_file_atomically(dir.path / "player/packages/catalog.json", catalog.to_json());

    project proj;
    proj.packaged = true;
    proj.packages_dir = dir.path / "player/packages";
    std::filesystem::create_directories(dir.path / "sandbox");
    files = std::make_shared<file_system>(dir.path / "sandbox");
    files->register_root();
    pm = package_manager::instantiate(files);
    pm->configure(proj);
    scenes = scene_manager::instantiate(dir.path / "sandbox");
    scenes->set_package_manager(pm);
  }

  std::string scene_bytes() {
    auto sc = dynamic::instantiate<bdg::genie::scene>("genie"_key, "Scene"_key);
    std::filesystem::create_directories(dir.path / "src");
    sc->save("tmp.scene", dir.path / "src");
    return dir.read("src/tmp.scene");
  }

  void write_package(const std::string& name, const std::vector<std::pair<std::string, std::string>>& entries) {
    const auto file = dir.path / "player/packages" / (name + ".package");
    std::filesystem::create_directories(file.parent_path());
    {
      package_writer w(file);
      for (const auto& [path, data] : entries)
        w.add(path, data, package_compression::deflate);
      w.finish(R"({"format": 1, "name": ")" + name + R"(", "build_id": "b"})");
      w.commit();
    }
    catalog.packages.push_back({name, name + ".package", std::filesystem::file_size(file), "b", {}});
    for (const auto& [path, data] : entries)
      catalog.files[path] = name;
  }

  bool is_mounted(const std::string& name) const { return files->find_mount(name) != nullptr; }
};

} // namespace

TEST_F(PackageScenesTest, SwitchingScenesKeepsTheSharedPackageOpen) {
  scenes->load("forest.scene", "level"_key);
  const auto shared = files->find_mount("shared");
  ASSERT_TRUE(shared);
  auto music = files->open("shared/music.ogg"); // a stream playing through the switch
  ASSERT_TRUE(music);
  scenes->load("cave.scene", "level"_key); // over the same (active) name
  pm->process_pending();
  EXPECT_EQ(files->find_mount("shared"), shared);
  EXPECT_FALSE(is_mounted("forest")); // used only by the old scene
  EXPECT_TRUE(is_mounted("cave"));
  std::string text(5, '\0');
  EXPECT_EQ(music->read(text.data(), 5), 5U);
}

TEST_F(PackageScenesTest, UnloadThenLoadInOneFrameKeepsItMounted) {
  scenes->load("forest.scene", "a"_key);
  const auto shared = files->find_mount("shared");
  scenes->unload("a"_key);
  EXPECT_EQ(pm->pending_unmounts(), (std::vector<std::string>{"forest", "shared"}));
  scenes->load("cave.scene", "b"_key);
  pm->process_pending();
  EXPECT_EQ(files->find_mount("shared"), shared);
  EXPECT_FALSE(is_mounted("forest"));
}

TEST_F(PackageScenesTest, DormantScenesKeepTheirPackages) {
  scenes->load("forest.scene", "a"_key);
  scenes->load("cave.scene", "b"_key);
  pm->process_pending();
  EXPECT_TRUE(is_mounted("forest"));
  EXPECT_TRUE(is_mounted("cave"));
  EXPECT_EQ(pm->references("shared"), 2);
  scenes->unload("a"_key);
  pm->process_pending();
  EXPECT_FALSE(is_mounted("forest"));
  EXPECT_TRUE(is_mounted("shared"));
}

TEST_F(PackageScenesTest, FailedLoadKeepsTheReplacedScenesPackages) {
  scenes->load("forest.scene", "level"_key);
  EXPECT_THROW(scenes->load("missing.scene", "level"_key), std::runtime_error);
  pm->process_pending();
  EXPECT_TRUE(is_mounted("forest"));
  EXPECT_EQ(pm->references("forest"), 1);
  ASSERT_TRUE(scenes->find("level"_key));
}

TEST_F(PackageScenesTest, AsyncLoadHoldsItsPackagesThenHandsThemToTheScene) {
  auto events = event_manager::instantiate();
  auto assets = asset_manager::instantiate(dir.path / "sandbox", nullptr);
  auto loader = scene_loader::instantiate(scenes, assets, events, dir.path / "sandbox");
  scenes->load("forest.scene", "level"_key);
  const auto shared = files->find_mount("shared");

  scene_load_request ok;
  ok.path = "cave.scene";
  ok.name = "level";
  const uint32_t id = loader->load_async(ok);
  scene_load_request bad;
  bad.path = "missing.scene";
  bad.name = "other";
  const uint32_t bad_id = loader->load_async(bad);
  for (int i = 0; i < 4000 && loader->pump(nullptr, 4.0f); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ASSERT_EQ(loader->status(id).state, scene_load_state::done) << loader->status(id).error;
  EXPECT_EQ(loader->status(bad_id).state, scene_load_state::failed);
  pm->process_pending();
  EXPECT_EQ(files->find_mount("shared"), shared);
  EXPECT_TRUE(is_mounted("cave"));
  EXPECT_FALSE(is_mounted("forest"));
  EXPECT_EQ(pm->references("cave"), 1); // the job's references moved to the scene
}

TEST_F(PackageScenesTest, ScriptMountKeepsAPackageAfterItsSceneUnloads) {
  scenes->load("forest.scene", "level"_key);
  pm->mount("forest"); // genie.packages.mount('forest')
  scenes->unload("level"_key);
  pm->process_pending();
  EXPECT_TRUE(is_mounted("forest"));
  EXPECT_FALSE(is_mounted("shared"));
  pm->unmount("forest");
  pm->process_pending();
  EXPECT_FALSE(is_mounted("forest"));
}
