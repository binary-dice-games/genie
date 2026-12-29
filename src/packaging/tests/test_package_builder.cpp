// MIT License © 2026 Binary Dice Games
/// @file test_package_builder.cpp
/// @brief Tests for scene link checking and the package build (spec/36
///        steps 4 and 5).
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_builder.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/package_links.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/package_manager.hpp"
#include "src/toolchains/asset_processor.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>

using namespace bdg::genie;
using namespace bdg::bison;
using bdg::genie::testing::scratch_dir;

// ── check_scene_links (pure) ─────────────────────────────────────────────────

namespace {

const std::map<std::string, std::string> kOwner = {{"lvl/a.scene", "lvl"}, {"lvl/a.ttf", "lvl"},
    {"ui/font.ttf", "core"}, {"forest/tree.ttf", "forest"}, {"cave/rock.ttf", "cave"}};
const std::set<std::string> kKnown = {"core", "lvl", "forest", "cave"};

bool has_issue(const std::vector<link_issue>& issues, bool error, const std::string& needle) {
  for (const auto& i : issues)
    if (i.error == error && i.message.find(needle) != std::string::npos)
      return true;
  return false;
}

} // namespace

TEST(PackageLinks, VisibleSetIsOwnStartupThenLinkedWithoutDuplicates) {
  EXPECT_EQ(visible_set("lvl", "core", {"forest", "core", "lvl", "cave"}),
      (std::vector<std::string>{"lvl", "core", "forest", "cave"}));
  EXPECT_EQ(visible_set("", "core", {}), (std::vector<std::string>{"core"}));
}

TEST(PackageLinks, OwnStartupAndLinkedPackagesAreVisible) {
  auto issues = check_scene_links("lvl/a.scene", {"forest"},
      {{"lvl/a.ttf", ""}, {"ui/font.ttf", ""}, {"forest/tree.ttf", ""}}, kOwner, kKnown, "core");
  EXPECT_TRUE(issues.empty());
}

TEST(PackageLinks, UnlinkedPackageNamesFileDependencyAndPackage) {
  auto issues = check_scene_links("lvl/a.scene", {}, {{"cave/rock.ttf", "lvl/a.ttf"}}, kOwner, kKnown, "core");
  ASSERT_EQ(issues.size(), 1U);
  EXPECT_TRUE(issues[0].error);
  EXPECT_EQ(issues[0].package, "cave");
  EXPECT_NE(issues[0].message.find("cave/rock.ttf"), std::string::npos);
  EXPECT_NE(issues[0].message.find("via lvl/a.ttf"), std::string::npos);
}

TEST(PackageLinks, FileInNoPackageAndUnknownLinkAreErrors) {
  auto issues = check_scene_links("lvl/a.scene", {"nope"}, {{"loose.png", ""}}, kOwner, kKnown, "core");
  EXPECT_TRUE(has_issue(issues, true, "unknown package \"nope\""));
  EXPECT_TRUE(has_issue(issues, true, "\"loose.png\", which is in no package"));
}

TEST(PackageLinks, UnusedLinkIsOnlyAWarning) {
  auto issues = check_scene_links("lvl/a.scene", {"cave"}, {{"lvl/a.ttf", ""}}, kOwner, kKnown, "core");
  ASSERT_EQ(issues.size(), 1U);
  EXPECT_FALSE(issues[0].error);
}

// ── package_builder ──────────────────────────────────────────────────────────

namespace {

/// @brief A small project: package `core` (startup: main.scene, hero.ttf)
///        and package `level` (level.scene, tree.ttf, big.txt).
class PackageBuilderTest : public ::testing::Test {
 protected:
  scratch_dir dir;
  project proj;

  void SetUp() override {
    register_engine_classes();
    dir.write("genie.project", R"({"format": 1, "name": "t", "startup_scene": "core/main.scene",
                                   "startup_package": "core", "packages_url": "https://example.invalid/g/"})");
    dir.write("assets/core/core.package.meta", R"({"description": "boot"})");
    dir.write("assets/level/level.package.meta", "{}");
    dir.write("resources/core/hero.ttf", "not really a font");
    dir.write("resources/level/tree.ttf", "a tree");
    dir.write("resources/level/big.txt", std::string(20000, 'x'));
    save_scene("core/main.scene", "core/hero.ttf", {});
    save_scene("level/level.scene", "level/tree.ttf", {});
    write_cache();
    proj.root = dir.path;
    proj.manifest = dir.path / "genie.project";
    proj.name = "t";
    proj.startup_scene = "core/main.scene";
    proj.startup_package = "core";
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.build_dir = dir.path / "build";
    proj.packages_dir = dir.path / "build" / "packages";
  }

  void write_cache() {
    dir.write(std::string("resources/") + toolchains::kAssetCacheFileName, R"({"entries": [
      {"meta_path": "core/main.meta", "signature": "0", "outputs": ["core/main.scene", "core/hero.ttf"]},
      {"meta_path": "level/level.meta", "signature": "0",
       "outputs": ["level/level.scene", "level/tree.ttf", "level/big.txt"]}]})");
  }

  /// @brief A scene with one object whose text uses font @p font.
  void save_scene(const std::string& path, const std::string& font, const std::vector<std::string>& links) {
    auto sc = dynamic::instantiate<bdg::genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
    sc->add_layer(bdg::bison::key_t{"Layer"}, lyr);
    auto obj = bdg::genie::object::create("thing");
    auto text = dynamic::create_instance("genie"_key, "TextComponent"_key);
    (*text)["font_name"_key] = font;
    obj->set_component("TextComponent"_key, text);
    dynamic_cast<bdg::genie::layer*>(lyr.get())->add_object(
        bdg::bison::key_t{"thing"}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    sc->set_packages(links);
    sc->save(path, dir.path / "resources");
  }

  package_build_result build(bool clean = false, bool cancel_now = false) {
    package_build_options o;
    o.source = proj;
    o.clean = clean;
    o.workers = 2;
    std::atomic<bool> cancel{cancel_now};
    lines.clear();
    package_builder b(o, [this](const package_build_progress& p) {
      EXPECT_GE(p.fraction, last_fraction);
      last_fraction = p.fraction;
      lines.insert(lines.end(), p.lines.begin(), p.lines.end());
    });
    last_fraction = 0.0f;
    return b.run(cancel);
  }

  bool logged(const std::string& needle) const {
    for (const auto& l : lines)
      if (l.find(needle) != std::string::npos)
        return true;
    return false;
  }

  std::vector<std::string> lines;
  float last_fraction = 0.0f;
};

std::string errors_of(const package_build_result& r) {
  std::string out;
  for (const auto& e : r.errors)
    out += e + "\n";
  return out;
}

} // namespace

TEST_F(PackageBuilderTest, FirstBuildWritesPackagesCatalogAndPlayerProject) {
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(r.packages_written, 2);
  EXPECT_EQ(r.files_compressed, 5);
  EXPECT_DOUBLE_EQ(last_fraction, 1.0);
  EXPECT_TRUE(logged("+ level/big.txt (deflate"));

  auto core = package_archive::open_file(dir.path / "build/packages/core.package");
  ASSERT_TRUE(core);
  EXPECT_EQ(core->name(), "core");
  EXPECT_TRUE(core->contains("core/hero.ttf"));
  EXPECT_TRUE(core->contains("core/main.scene"));
  EXPECT_FALSE(core->contains("level/tree.ttf"));

  auto cat = package_catalog::read(dir.path / "build/packages/catalog.json");
  EXPECT_EQ(cat.startup_package, "core");
  EXPECT_EQ(cat.package_of("level/big.txt"), "level");
  EXPECT_EQ(cat.scenes["level/level.scene"], (std::vector<std::string>{"level"}));
  EXPECT_TRUE(cat.scenes["core/main.scene"].empty());
  ASSERT_TRUE(cat.find_package("core"));
  EXPECT_EQ(cat.find_package("core")->build_id, core->build_id());
  EXPECT_EQ(cat.find_package("core")->description, "boot");

  auto player = nlohmann::json::parse(dir.read("build/genie.project"));
  EXPECT_TRUE(player["packaged"].get<bool>());
  EXPECT_EQ(player["packages_dir"], "packages");
  EXPECT_EQ(player["packages_url"], "https://example.invalid/g/");
  EXPECT_EQ(player["startup_scene"], "core/main.scene");
  EXPECT_FALSE(player.contains("assets_dir"));
  EXPECT_FALSE(player.contains("folders"));
  EXPECT_NO_THROW(project::open(dir.path / "build"));
}

TEST_F(PackageBuilderTest, UnchangedRebuildSkipsEveryPackage) {
  ASSERT_EQ(build().state, package_build_state::succeeded);
  const auto before = std::filesystem::last_write_time(dir.path / "build/packages/level.package");
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(r.packages_written, 0);
  EXPECT_EQ(r.packages_skipped, 2);
  EXPECT_TRUE(logged("skip level (up to date)"));
  EXPECT_EQ(std::filesystem::last_write_time(dir.path / "build/packages/level.package"), before);
}

TEST_F(PackageBuilderTest, ChangedFileRewritesOnlyItsPackageAndReusesTheRest) {
  ASSERT_EQ(build().state, package_build_state::succeeded);
  dir.write("resources/level/tree.ttf", "a much taller tree");
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(r.packages_written, 1);
  EXPECT_EQ(r.packages_skipped, 1);
  EXPECT_EQ(r.files_compressed, 1);
  EXPECT_EQ(r.files_reused, 2);
  EXPECT_TRUE(logged("= level/big.txt (reused)"));
  auto level = package_archive::open_file(dir.path / "build/packages/level.package");
  ASSERT_TRUE(level);
  auto reader = level->open("level/tree.ttf");
  ASSERT_TRUE(reader);
  std::string text(static_cast<std::size_t>(reader->size()), '\0');
  reader->read(text.data(), text.size());
  EXPECT_EQ(text, "a much taller tree");
  // The catalog names the new build for the rewritten package only.
  auto cat = package_catalog::read(dir.path / "build/packages/catalog.json");
  EXPECT_EQ(cat.find_package("level")->build_id, cat.build_id);
  EXPECT_NE(cat.find_package("core")->build_id, cat.build_id);
}

TEST_F(PackageBuilderTest, CleanBuildRecompressesEverything) {
  ASSERT_EQ(build().state, package_build_state::succeeded);
  auto r = build(true);
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(r.packages_written, 2);
  EXPECT_EQ(r.files_compressed, 5);
  EXPECT_EQ(r.files_reused, 0);
}

TEST_F(PackageBuilderTest, CancelledBuildKeepsThePreviousBuild) {
  ASSERT_EQ(build().state, package_build_state::succeeded);
  const std::string catalog = dir.read("build/packages/catalog.json");
  dir.write("resources/level/tree.ttf", "changed");
  auto r = build(false, true);
  EXPECT_EQ(r.state, package_build_state::cancelled);
  EXPECT_EQ(dir.read("build/packages/catalog.json"), catalog);
  EXPECT_TRUE(package_archive::open_file(dir.path / "build/packages/level.package"));
}

TEST_F(PackageBuilderTest, UnlinkedUseFailsBeforeWritingAnything) {
  save_scene("core/main.scene", "level/tree.ttf", {});
  auto r = build();
  EXPECT_EQ(r.state, package_build_state::failed);
  EXPECT_NE(errors_of(r).find("from package \"level\", which is not linked"), std::string::npos) << errors_of(r);
  EXPECT_FALSE(std::filesystem::exists(dir.path / "build/packages/core.package"));
}

TEST_F(PackageBuilderTest, LinkedUseBuildsAndListsThePackageForTheScene) {
  save_scene("core/main.scene", "level/tree.ttf", {"level"});
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  auto cat = package_catalog::read(dir.path / "build/packages/catalog.json");
  EXPECT_EQ(cat.scenes["core/main.scene"], (std::vector<std::string>{"level"}));
}

TEST_F(PackageBuilderTest, StartupSceneOutsideTheStartupPackageFails) {
  proj.startup_scene = "level/level.scene";
  auto r = build();
  EXPECT_EQ(r.state, package_build_state::failed);
  EXPECT_NE(errors_of(r).find("must be in the startup package"), std::string::npos) << errors_of(r);
}

TEST_F(PackageBuilderTest, MissingStartupPackageFails) {
  proj.startup_package.clear();
  EXPECT_EQ(build().state, package_build_state::failed);
  proj.startup_package = "nope";
  auto r = build();
  EXPECT_EQ(r.state, package_build_state::failed);
  EXPECT_NE(errors_of(r).find("is not declared"), std::string::npos);
}

TEST_F(PackageBuilderTest, RemovedDeclarationDeletesItsPackage) {
  dir.write("assets/extra/extra.package.meta", "{}");
  dir.write("resources/extra/x.txt", "x");
  dir.write(std::string("resources/") + toolchains::kAssetCacheFileName, R"({"entries": [
      {"meta_path": "core/main.meta", "signature": "0", "outputs": ["core/main.scene", "core/hero.ttf"]},
      {"meta_path": "level/level.meta", "signature": "0",
       "outputs": ["level/level.scene", "level/tree.ttf", "level/big.txt"]},
      {"meta_path": "extra/x.meta", "signature": "0", "outputs": ["extra/x.txt"]}]})");
  ASSERT_EQ(build().state, package_build_state::succeeded);
  ASSERT_TRUE(std::filesystem::exists(dir.path / "build/packages/extra.package"));
  std::filesystem::remove(dir.path / "assets/extra/extra.package.meta");
  write_cache();
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_FALSE(std::filesystem::exists(dir.path / "build/packages/extra.package"));
}

TEST_F(PackageBuilderTest, BakeFailureStopsTheBuild) {
  package_build_options o;
  o.source = proj;
  o.bake = [](std::string& error) {
    error = "shader did not compile";
    return false;
  };
  std::atomic<bool> cancel{false};
  auto r = package_builder(o, nullptr).run(cancel);
  EXPECT_EQ(r.state, package_build_state::failed);
  EXPECT_NE(r.error.find("shader did not compile"), std::string::npos);
}

TEST_F(PackageBuilderTest, ProgressIsReportedInOrderAndOneAtATime) {
  // Two workers pack a package each, and report after every file.
  nlohmann::json core = {"core/main.scene", "core/hero.ttf"}, level = {"level/level.scene", "level/tree.ttf"};
  for (int i = 0; i < 20; ++i) {
    const std::string name = "/file" + std::to_string(i) + ".txt";
    dir.write("resources/core" + name, "text");
    dir.write("resources/level" + name, "text");
    core.push_back("core" + name);
    level.push_back("level" + name);
  }
  const nlohmann::json cache = {{"entries",
      {{{"meta_path", "core/main.meta"}, {"signature", "0"}, {"outputs", core}},
          {{"meta_path", "level/level.meta"}, {"signature", "0"}, {"outputs", level}}}}};
  dir.write(std::string("resources/") + toolchains::kAssetCacheFileName, cache.dump());

  package_build_options o;
  o.source = proj;
  o.workers = 2;
  std::atomic<int> inside{0}, overlaps{0};
  std::mutex mutex;
  std::vector<std::pair<float, int>> reports; // fraction, files packed
  package_builder builder(o, [&](const package_build_progress& p) {
    if (inside++ > 0)
      ++overlaps;
    std::this_thread::sleep_for(std::chrono::milliseconds(1)); // give the other worker a chance
    int files = 0;
    if (std::sscanf(p.detail.c_str(), "packing %d/", &files) == 1) {
      std::lock_guard lock(mutex);
      reports.emplace_back(p.fraction, files);
    }
    --inside;
  });
  std::atomic<bool> cancel{false};
  const auto r = builder.run(cancel);
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(overlaps.load(), 0);
  ASSERT_EQ(reports.size(), 45u) << "one before the first of the 44 files";
  EXPECT_EQ(reports.back().second, 44);
  for (size_t i = 1; i < reports.size(); ++i) {
    EXPECT_GE(reports[i].first, reports[i - 1].first);
    EXPECT_GE(reports[i].second, reports[i - 1].second); // a report can count both workers' files
  }
}

TEST_F(PackageBuilderTest, RemovedFileIsDroppedFromItsPackage) {
  ASSERT_EQ(build().state, package_build_state::succeeded);
  std::filesystem::remove(dir.path / "resources/level/big.txt");
  dir.write(std::string("resources/") + toolchains::kAssetCacheFileName, R"({"entries": [
      {"meta_path": "core/main.meta", "signature": "0", "outputs": ["core/main.scene", "core/hero.ttf"]},
      {"meta_path": "level/level.meta", "signature": "0", "outputs": ["level/level.scene", "level/tree.ttf"]}]})");
  auto r = build();
  ASSERT_EQ(r.state, package_build_state::succeeded) << errors_of(r);
  EXPECT_EQ(r.packages_written, 1);
  auto level = package_archive::open_file(dir.path / "build/packages/level.package");
  ASSERT_TRUE(level);
  EXPECT_FALSE(level->contains("level/big.txt"));
  EXPECT_TRUE(level->contains("level/tree.ttf"));
  EXPECT_EQ(package_catalog::read(dir.path / "build/packages/catalog.json").package_of("level/big.txt"), "");
}

TEST_F(PackageBuilderTest, SceneLinksRoundTripThroughSaveAndLoad) {
  save_scene("core/main.scene", "core/hero.ttf", {"level", "extra"});
  auto sc = bdg::genie::scene::load("core/main.scene", dir.path / "resources");
  EXPECT_EQ(sc->packages(), (std::vector<std::string>{"level", "extra"}));
}

// ── package_manager::build (spec/36 step 11) ─────────────────────────────────

namespace {

/// @brief The fixture's project built through a session's package_manager,
///        recording its events.
class PackageManagerBuildTest : public PackageBuilderTest {
 protected:
  file_system_ptr files;
  package_manager_ptr pm;
  event_manager_ptr events = event_manager::instantiate();
  std::vector<float> progress;
  std::vector<std::string> progress_lines;
  std::optional<dynamic> finished;

  void SetUp() override {
    PackageBuilderTest::SetUp();
    files = std::make_shared<file_system>(dir.path / "resources");
    pm = package_manager::instantiate(files);
    pm->configure(proj);
    pm->set_event_manager(events);
    events->subscribe("package_build_progress"_key, [this](const event& e) {
      progress.push_back(e.params->get_as<float>("progress"_key, -1.0f));
      progress_lines.push_back(e.params->get_as<std::string>("lines"_key, std::string{}));
    });
    events->subscribe("package_build_finished"_key, [this](const event& e) { finished = *e.params; });
  }

  void finish() {
    ASSERT_TRUE(pm->wait_build(std::chrono::seconds(60)));
    events->dispatch();
  }
};

} // namespace

TEST_F(PackageManagerBuildTest, BuildReportsMonotonicProgressAndAFinishWithCounts) {
  pm->build(false, false);
  finish();
  ASSERT_TRUE(finished);
  EXPECT_EQ(finished->get_as<std::string>("state"_key, std::string{}), "succeeded");
  EXPECT_EQ(finished->get_as<int32_t>("packages_written"_key, -1), 2);
  ASSERT_FALSE(progress.empty());
  for (size_t i = 1; i < progress.size(); ++i)
    EXPECT_GE(progress[i], progress[i - 1]);
  const auto st = pm->current_build();
  EXPECT_EQ(st.state, package_build_state::succeeded);
  EXPECT_FLOAT_EQ(st.progress, 1.0f);
  EXPECT_FALSE(st.log.empty());
  EXPECT_TRUE(package_catalog::read(proj.catalog_file()).find_package("level"));
}

TEST_F(PackageManagerBuildTest, ASecondBuildWhileRunningIsRefusedAndCancelKeepsTheLastBuild) {
  pm->build(false, false);
  finish();
  const std::string catalog = dir.read("build/packages/catalog.json");
  dir.write("resources/level/tree.ttf", "changed");
  finished.reset();
  // The build stays in its bake until the file "go" exists, so it is still
  // running when it is refused a second start and cancelled.
  const std::filesystem::path go = dir.path / "go";
#ifdef _WIN32
  dir.write(
      "bake.cmd",
      "@echo off\n:wait\nif exist \"" + go.string() + "\" exit /b 0\nping -n 2 127.0.0.1 >nul\ngoto wait\n");
  pm->set_processor(dir.path / "bake.cmd");
#else
  dir.write("bake.sh", "#!/bin/sh\nuntil [ -e \"" + go.string() + "\" ]; do sleep 0.01; done\n");
  std::filesystem::permissions(dir.path / "bake.sh", std::filesystem::perms::owner_all);
  pm->set_processor(dir.path / "bake.sh");
#endif
  pm->build(false, false);
  EXPECT_THROW(pm->build(false, false), std::runtime_error);
  pm->cancel_build();
  dir.write("go", "");
  finish();
  ASSERT_TRUE(finished);
  EXPECT_EQ(finished->get_as<std::string>("state"_key, std::string{}), "cancelled");
  EXPECT_EQ(dir.read("build/packages/catalog.json"), catalog);
  EXPECT_NO_THROW(pm->build(false, false)) << "idle again";
  finish();
}

TEST_F(PackageManagerBuildTest, APackagedSessionCannotBuild) {
  pm->build(false, false);
  finish();
  project player = project::open(proj.build_dir);
  auto player_pm = package_manager::instantiate(std::make_shared<file_system>(proj.build_dir));
  player_pm->configure(player);
  EXPECT_THROW(player_pm->build(false, false), std::runtime_error);
}

// ── bake_command ─────────────────────────────────────────────────────────────

TEST(BakeCommand, NamesTheProjectAndTheImportMode) {
  project p;
  p.root = "dir a";
  p.assets_dir = "dir a/assets";
  p.resources_dir = "dir a/resources";
  EXPECT_EQ(bake_command(p, "bin/baker", "skip"),
      "\"bin/baker\" --assets_dir=\"dir a/assets\" --output_dir=\"dir a/resources\" --project_dir=\"dir a\" "
      "--imports=skip");
}
