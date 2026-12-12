// MIT License © 2026 Binary Dice Games
/// @file test_package_scenes.cpp
/// @brief Scene load/unload and package references: acquire before
///        release, deferred unmount (spec/36 step 7).
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/package_fetcher.hpp"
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

/// @brief A fetcher the test drives: nothing arrives until deliver().
class fake_fetcher : public package_fetcher {
 public:
  std::map<std::filesystem::path, package_download> jobs;
  std::vector<std::string> urls;

  void start(const std::string& url, const std::filesystem::path& destination) override {
    urls.push_back(url);
    jobs[destination] = {package_download::state::downloading, 0, {}};
  }
  package_download status(const std::filesystem::path& destination) const override {
    auto it = jobs.find(destination);
    return it == jobs.end() ? package_download{} : it->second;
  }
};

/// @brief The same project, its `cave` package on a server instead.
class PackageDownloadTest : public PackageScenesTest {
 protected:
  std::shared_ptr<fake_fetcher> fetcher = std::make_shared<fake_fetcher>();
  std::filesystem::path cave, server_copy;

  void SetUp() override {
    PackageScenesTest::SetUp();
    cave = dir.path / "player/packages/cave.package";
    server_copy = dir.path / "server.package";
    std::filesystem::rename(cave, server_copy);
    project proj;
    proj.packaged = true;
    proj.packages_dir = dir.path / "player/packages";
    proj.packages_url = "http://host/game";
    pm = package_manager::instantiate(files);
    pm->configure(proj);
    scenes->set_package_manager(pm);
    package_fetcher::set_instance(fetcher);
  }

  void TearDown() override { package_fetcher::set_instance(nullptr); }

  void deliver() {
    std::filesystem::copy_file(server_copy, cave);
    fetcher->jobs.erase(cave);
  }
};

} // namespace

TEST_F(PackageDownloadTest, AsyncLoadDownloadsThenLoads) {
  auto events = event_manager::instantiate();
  auto assets = asset_manager::instantiate(dir.path / "sandbox", nullptr);
  auto loader = scene_loader::instantiate(scenes, assets, events, dir.path / "sandbox");
  scene_load_request request;
  request.path = "cave.scene";
  request.name = "level";
  const uint32_t id = loader->load_async(request);
  for (int i = 0; i < 4; ++i)
    EXPECT_TRUE(loader->pump(nullptr, 4.0f));
  EXPECT_EQ(loader->status(id).state, scene_load_state::downloading);
  ASSERT_EQ(fetcher->urls.size(), 1U); // shared is on disk already
  EXPECT_EQ(fetcher->urls[0], "http://host/game/cave.package?build=b");
  fetcher->jobs[cave].received = std::filesystem::file_size(server_copy) / 2;
  loader->pump(nullptr, 4.0f);
  EXPECT_GT(loader->status(id).progress, 0.2f);
  EXPECT_LT(loader->status(id).progress, 0.3f);
  EXPECT_FALSE(is_mounted("cave"));

  deliver();
  for (int i = 0; i < 4000 && loader->pump(nullptr, 4.0f); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  EXPECT_EQ(loader->status(id).state, scene_load_state::done) << loader->status(id).error;
  EXPECT_TRUE(is_mounted("cave"));
}

TEST_F(PackageDownloadTest, FailedDownloadFailsTheLoadAndIsRetried) {
  auto events = event_manager::instantiate();
  auto assets = asset_manager::instantiate(dir.path / "sandbox", nullptr);
  auto loader = scene_loader::instantiate(scenes, assets, events, dir.path / "sandbox");
  scene_load_request request;
  request.path = "cave.scene";
  request.name = "level";
  const uint32_t id = loader->load_async(request);
  loader->pump(nullptr, 4.0f);
  fetcher->jobs[cave] = {package_download::state::failed, 0, "HTTP status 404"};
  EXPECT_FALSE(loader->pump(nullptr, 4.0f));
  EXPECT_EQ(loader->status(id).state, scene_load_state::failed);
  EXPECT_NE(loader->status(id).error.find("404"), std::string::npos);
  EXPECT_EQ(pm->references("cave"), 0);

  loader->load_async(request);
  loader->pump(nullptr, 4.0f);
  EXPECT_EQ(fetcher->urls.size(), 2U);
}

TEST_F(PackageDownloadTest, SynchronousUseNamesTheMissingDownload) {
  try {
    scenes->load("cave.scene", "level"_key);
    FAIL() << "loaded a scene whose package is not there";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("not downloaded yet"), std::string::npos) << e.what();
  }
  EXPECT_EQ(pm->download_status("cave").status, package_download::state::idle);
  EXPECT_EQ(pm->download("cave").status, package_download::state::downloading);
  EXPECT_THROW(pm->mount("cave"), std::runtime_error);
  deliver();
  EXPECT_EQ(pm->download_status("cave").status, package_download::state::ready);
  EXPECT_NO_THROW(pm->mount("cave"));
  EXPECT_THROW(pm->download("nope"), std::runtime_error);
}

TEST_F(PackageDownloadTest, AFileFromAnotherBuildIsNotAccepted) {
  write_package("cave", {{"cave.scene", "rebuilt since"}});
  pm->download("cave");
  fetcher->jobs.erase(cave); // "finished"
  EXPECT_EQ(pm->download_status("cave").status, package_download::state::failed);
}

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
