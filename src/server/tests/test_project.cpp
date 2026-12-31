// MIT License © 2026 Binary Dice Games
/**
 * @file test_project.cpp
 * @brief genie::project manifests and project-rooted sessions
 *        (spec/26_genie_app_and_demos/DESIGN.md sections 3.1 and 3.4).
 */
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/new_project.hpp"
#include "src/server/project.hpp"
#include "src/baked/baked_scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;
namespace fs = std::filesystem;

namespace {

/// A fresh project directory named after the running test.
fs::path make_project_dir() {
  auto dir = fs::temp_directory_path() /
      ("genie_project_test_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  fs::remove_all(dir);
  fs::create_directories(dir / "assets" / "scenes");
  return dir;
}

void write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

std::string read(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// A project with a placeholder startup scene file and @p manifest.
fs::path project_with(const std::string& manifest) {
  auto dir = make_project_dir();
  write(dir / "assets" / "scenes" / "start.scene", "x");
  write(dir / "genie.project", manifest);
  return dir;
}

std::string open_error(const fs::path& path) {
  try {
    genie::project::open(path);
  } catch (const std::runtime_error& e) {
    return e.what();
  }
  return "";
}

} // namespace

// ── Manifest ─────────────────────────────────────────────────────────────────

TEST(ProjectTest, OpensDirectoryWithDefaults) {
  auto dir = project_with(R"({"startup_scene": "scenes/start.scene"})");
  auto p = genie::project::open(dir);
  EXPECT_EQ(p.name, dir.filename().string());
  EXPECT_EQ(p.version, "0.0.0");
  EXPECT_EQ(p.startup_scene, "scenes/start.scene");
  EXPECT_EQ(p.assets_dir, (dir / "assets").lexically_normal());
  EXPECT_EQ(p.resources_dir, (dir / "resources").lexically_normal());
  EXPECT_TRUE(p.input_maps.empty());
  ASSERT_TRUE(p.settings);
  EXPECT_EQ(p.resolution(), (std::pair{1280, 720}));
  fs::remove_all(dir);
}

TEST(ProjectTest, OpensManifestFileWithEveryKey) {
  auto dir = project_with(R"({"name": "Demo", "version": "1.2.0", "format": 1,
      "startup_scene": "scenes/start.scene", "assets_dir": "assets", "resources_dir": "baked",
      "input_maps": ["input/player.inputmap", "input/menu.inputmap"],
      "settings": {"video": {"width": 1600}}, "packages_url": "https://example.invalid/game/"})");
  auto p = genie::project::open(dir / "genie.project");
  EXPECT_EQ(p.name, "Demo");
  EXPECT_EQ(p.version, "1.2.0");
  EXPECT_EQ(p.packages_url, "https://example.invalid/game/");
  EXPECT_EQ(p.resources_dir, (dir / "baked").lexically_normal());
  EXPECT_EQ(p.input_maps, (std::vector<std::string>{"input/player.inputmap", "input/menu.inputmap"}));
  EXPECT_EQ(p.resolution(), (std::pair{1600, 720})); // height: the default
  auto* video = p.settings->findField<dynamic_ptr>("video"_key);
  ASSERT_TRUE(video && *video);
  EXPECT_EQ((*video)->get_as<int32_t>("width"_key, 0), 1600);
  fs::remove_all(dir);
}

TEST(ProjectTest, PlatformGroupsNeedKnownTags) {
  auto dir = project_with(
      R"({"startup_scene": "scenes/start.scene", "platforms": {"low": {"render": {"fps": 30}}, "touch": {}}})");
  const auto p = genie::project::open(dir);
  ASSERT_TRUE(p.platforms);
  EXPECT_TRUE(p.platforms->findField<dynamic_ptr>("low"_key));
  fs::remove_all(dir);

  auto unknown = project_with(R"({"startup_scene": "scenes/start.scene", "platforms": {"phone": {}}})");
  EXPECT_NE(open_error(unknown).find("unknown tag \"phone\""), std::string::npos);
  EXPECT_NE(open_error(unknown).find("mobile"), std::string::npos); // names the ones there are
  fs::remove_all(unknown);

  auto wrong_type = project_with(R"({"startup_scene": "scenes/start.scene", "platforms": {"low": 3}})");
  EXPECT_NE(open_error(wrong_type).find("\"low\" must be an object"), std::string::npos);
  fs::remove_all(wrong_type);
}

TEST(ProjectTest, RejectsMissingWrongTypedAndFutureManifests) {
  auto missing = make_project_dir();
  EXPECT_NE(open_error(missing).find("no such project manifest"), std::string::npos);
  fs::remove_all(missing);

  auto no_scene = project_with(R"({"name": "x"})");
  EXPECT_NE(open_error(no_scene).find("\"startup_scene\" is required"), std::string::npos);
  fs::remove_all(no_scene);

  auto wrong_type = project_with(R"({"startup_scene": "scenes/start.scene", "name": 3})");
  EXPECT_NE(open_error(wrong_type).find("\"name\" must be a string"), std::string::npos);
  fs::remove_all(wrong_type);

  auto bad_maps = project_with(R"({"startup_scene": "scenes/start.scene", "input_maps": [1, 2]})");
  EXPECT_NE(open_error(bad_maps).find("\"input_maps\""), std::string::npos);
  fs::remove_all(bad_maps);

  auto future = project_with(R"({"startup_scene": "scenes/start.scene", "format": 99})");
  EXPECT_NE(open_error(future).find("newer than this engine"), std::string::npos);
  fs::remove_all(future);

  auto not_json = project_with("{nope");
  EXPECT_NE(open_error(not_json).find("not valid JSON"), std::string::npos);
  fs::remove_all(not_json);
}

TEST(ProjectTest, PackageKeysHaveDefaultsAndResolveAgainstTheRoot) {
  auto dir = project_with(R"({"startup_scene": "scenes/start.scene"})");
  auto p = genie::project::open(dir);
  EXPECT_TRUE(p.startup_package.empty());
  EXPECT_FALSE(p.packaged);
  EXPECT_EQ(p.build_dir, (dir / "build").lexically_normal());
  fs::remove_all(dir);

  dir = project_with(R"({"startup_scene": "scenes/start.scene", "startup_package": "core",
      "build_dir": "out/player"})");
  p = genie::project::open(dir);
  EXPECT_EQ(p.startup_package, "core");
  EXPECT_EQ(p.build_dir, (dir / "out" / "player").lexically_normal());
  fs::remove_all(dir);
}

TEST(ProjectTest, PackagedProjectNeedsItsCatalogNotTheStartupScene) {
  auto dir = make_project_dir();
  write(dir / "genie.project", R"({"startup_scene": "scenes/packed.scene", "packaged": true})");
  EXPECT_NE(open_error(dir).find("catalog"), std::string::npos);
  write(dir / "packages" / "catalog.json", "{}");
  auto p = genie::project::open(dir);
  EXPECT_TRUE(p.packaged);
  EXPECT_EQ(p.catalog_file(), (dir / "packages" / "catalog.json").lexically_normal());
  fs::remove_all(dir);
}

TEST(ProjectTest, StartupSceneMayExistOnlyAsABakedResource) {
  auto dir = make_project_dir();
  write(dir / "genie.project", R"({"startup_scene": "scenes/baked.scene"})");
  EXPECT_NE(open_error(dir).find("not found"), std::string::npos);
  write(dir / "resources" / "scenes" / "baked.scene", "x");
  EXPECT_NO_THROW(genie::project::open(dir));
  fs::remove_all(dir);
}

// ── New projects (docs/releases.md, "Making a game") ────────────────────────

TEST(ProjectTest, CreateProjectWritesAProjectThatOpens) {
  auto dir = make_project_dir() / "my_game";
  const auto manifest = genie::create_project(dir);
  EXPECT_EQ(manifest, dir / "genie.project");
  auto p = genie::project::open(dir);
  EXPECT_EQ(p.name, "my_game");
  EXPECT_EQ(p.startup_scene, genie::kNewProjectScene);
  EXPECT_EQ(p.startup_package, genie::kNewProjectPackage);
  EXPECT_EQ(p.list_scenes(), (std::vector<std::string>{genie::kNewProjectScene}));
  EXPECT_TRUE(fs::exists(dir / "assets" / "main.package.meta"));
  EXPECT_TRUE(fs::exists(dir / "assets" / "scenes" / "main.meta"));
  for (const char* ignored : {"\nresources/\n", "\nbuild/\n", "\n.genie/\n"})
    EXPECT_NE(read(dir / ".gitignore").find(ignored), std::string::npos) << ignored;

  // The scene is source text the scene toolchain bakes.
  EXPECT_NE(read(dir / "assets" / "scenes" / "main.meta").find("\"toolchain\": \"scene\""), std::string::npos);
  const auto doc = genie::baked::scene_document_from_text(read(dir / "assets" / genie::kNewProjectScene));
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  int layers = 0;
  sc->for_each_layer_ordered([&layers](bdg::bison::key_t, genie::layer&) { ++layers; });
  EXPECT_EQ(layers, 1);
  fs::remove_all(dir.parent_path());
}

TEST(ProjectTest, CreateProjectEscapesTheNameAndRefusesAnExistingProject) {
  auto dir = make_project_dir();
  genie::create_project(dir / "game/", "My \"Quoted\" Game");
  EXPECT_EQ(genie::project::open(dir / "game").name, "My \"Quoted\" Game");
  try {
    genie::create_project(dir / "game");
    FAIL() << "created a project over an existing one";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("already holds a genie.project"), std::string::npos);
  }
  fs::remove_all(dir);
}

TEST(ProjectTest, ListScenesMergesSourceAndBakedTrees) {
  auto dir = project_with(R"({"startup_scene": "scenes/start.scene"})");
  write(dir / "assets" / "scenes" / "demos" / "b.scene", "x");
  write(dir / "resources" / "scenes" / "start.scene", "x");
  write(dir / "resources" / "scenes" / "only_baked.scene", "x");
  write(dir / "assets" / "scenes" / "notes.txt", "x");
  EXPECT_EQ(genie::project::open(dir).list_scenes(),
      (std::vector<std::string>{"scenes/demos/b.scene", "scenes/only_baked.scene", "scenes/start.scene"}));
  fs::remove_all(dir);
}

// ── Project-rooted sessions ─────────────────────────────────────────────────

namespace {

class ProjectSessionTest : public test::GenieServerTest {
 protected:
  void configure_server(genie::server& srv) override {
    genie::register_engine_classes();
    dir_ = project_with(R"({"startup_scene": "scenes/start.scene"})");
    // A real scene file in the baked tree, as a rebake would leave it.
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    fs::create_directories(dir_ / "resources" / "scenes");
    sc->save("scenes/level.scene", dir_ / "resources");
    srv.set_project(genie::project::open(dir_));
  }
  void TearDown() override {
    test::GenieServerTest::TearDown();
    fs::remove_all(dir_);
  }
  fs::path dir_;
};

} // namespace

TEST_F(ProjectSessionTest, SessionWorksInTheProjectsResourcesWithoutUploads) {
  with_context([&](genie::context& gs) {
    EXPECT_EQ(gs.resource_dir, (dir_ / "resources").lexically_normal());
    EXPECT_EQ(gs.project_dir, dir_.lexically_normal());
    EXPECT_EQ(gs.asset_manager->source_dir(), (dir_ / "assets").lexically_normal());
  });
  auto scenes = client_->find_manager("scene_manager").get();
  dynamic params;
  params["path"_key] = std::string{"scenes/level.scene"};
  params["name"_key] = "Level"_key;
  scenes.call("load"_key, std::move(params)).get();
  with_context([](genie::context& gs) { EXPECT_NE(gs.scene_manager->find("Level"_key), nullptr); });
}

// The app loads the scene before it creates the editor shell: an editor session
// has to be in edit mode already, or the scene's scripts run on it meanwhile.
class EditorSessionTest : public ProjectSessionTest {
 protected:
  void configure_server(genie::server& srv) override {
    ProjectSessionTest::configure_server(srv);
    srv.set_editor_mode(true);
  }
};

TEST_F(EditorSessionTest, StartsInEditModeBeforeAnyShell) {
  with_context([](genie::context& gs) {
    EXPECT_EQ(gs.simulation_now(), genie::context::simulation_state::stopped);
  });
}

/// A project with player settings of an earlier run, where saves go.
class ProjectSettingsTest : public ProjectSessionTest {
 protected:
  void configure_server(genie::server& srv) override {
    ProjectSessionTest::configure_server(srv);
    srv.set_editor_mode(true);
    fs::create_directories(file().parent_path());
    std::ofstream(file()) << R"({"game.difficulty": 3})";
  }
  fs::path file() const {
    return dir_ / ".genie" / "saves" / "settings.json";
  }
};

TEST_F(ProjectSettingsTest, PlayerSettingsLiveWithTheSavesNotInTheResources) {
  with_context([&](genie::context& gs) {
    EXPECT_EQ(gs.save_manager->directory(), file().parent_path());
    auto loaded = gs.settings_store->get("game.difficulty");
    ASSERT_TRUE(loaded.has_value()) << "the earlier run's settings are read";
    EXPECT_EQ(loaded->as<int32_t>(), 3);
    gs.settings_store->set("game.difficulty", field{int32_t{4}});
    EXPECT_TRUE(gs.settings_store->flush());
  });
  std::ifstream in(file());
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("4"), std::string::npos) << text;
  EXPECT_FALSE(fs::exists(dir_ / "resources" / "genie" / "saves" / "settings.json"));
}

TEST_F(ProjectSessionTest, WriteBackOfASceneWritesItsJsonSourceAndSceneMeta) {
  with_context([&](genie::context& gs) {
    gs.scene_manager->load("scenes/level.scene", "Level"_key);
    gs.scene_manager->save("Level"_key, "scenes/saved.scene");
    ASSERT_TRUE(gs.asset_manager->write_back_copy("scenes/saved.scene"));
  });
  EXPECT_TRUE(fs::exists(dir_ / "assets" / "scenes" / "saved.scene"));
  std::ifstream source(dir_ / "assets" / "scenes" / "saved.scene");
  EXPECT_EQ(source.peek(), '{') << "a scene's source is JSON, not the baked bytes";
  std::ifstream meta(dir_ / "assets" / "scenes" / "saved.meta");
  std::string text((std::istreambuf_iterator<char>(meta)), std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("\"scene\""), std::string::npos);
  EXPECT_NE(text.find("saved.scene"), std::string::npos);
}

TEST_F(ProjectSessionTest, WriteBackRejectsMissingAndEscapingPaths) {
  with_context([](genie::context& gs) {
    EXPECT_FALSE(gs.asset_manager->write_back_copy("scenes/none.scene"));
    EXPECT_FALSE(gs.asset_manager->write_back_copy("../outside.scene"));
    EXPECT_FALSE(gs.asset_manager->write_back_copy(""));
  });
}

TEST_F(ProjectSessionTest, ProjectResourcesOutliveTheSession) {
  client_->disconnect();
  client_.reset();
  server_->stop();
  EXPECT_TRUE(fs::exists(dir_ / "resources" / "scenes" / "level.scene"));
}

// ── External folders ─────────────────────────────────────────────────────────

TEST(ProjectTest, MountsExternalFolders) {
  auto dir = make_project_dir();
  const fs::path game = dir / "game";
  write(game / "assets" / "scenes" / "local.scene", "x");
  write(dir / "shared" / "levels" / "intro.scene", "x");
  write(game / "genie.project", R"({"startup_scene": "shared/levels/intro.scene", "folders": ["../shared"]})");
  auto p = genie::project::open(game);
  ASSERT_EQ(p.folders.size(), 1u);
  EXPECT_EQ(p.folders[0].name, "shared");
  EXPECT_EQ(p.sources().resolve("shared/levels/intro.scene"), (dir / "shared" / "levels" / "intro.scene").lexically_normal());
  EXPECT_EQ(p.list_scenes(), (std::vector<std::string>{"scenes/local.scene", "shared/levels/intro.scene"}));

  write(game / "genie.project", R"({"startup_scene": "scenes/local.scene", "folders": ["../nowhere"]})");
  EXPECT_NE(open_error(game).find("\"folders\""), std::string::npos) << open_error(game);
  fs::remove_all(dir);
}
