// MIT License © 2026 Binary Dice Games
/// @file test_package_manager.cpp
/// @brief Tests for package_manager: mounting, reference counts, deferred
///        unmount and catalog validation (spec/36 step 6).
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/package_manager.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

using namespace bdg::genie;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief A packaged project in a scratch dir: packages `core` (startup),
///        `forest` and `cave`, a catalog, and a separate sandbox.
class PackageManagerTest : public ::testing::Test {
 protected:
  scratch_dir dir;
  project proj;
  file_system_ptr files;
  package_manager_ptr pm;

  void SetUp() override {
    register_engine_classes();
    write_package("core", {{"main.scene", "main"}, {"ui/font.ttf", "font"}});
    write_package("forest", {{"forest/tree.png", "tree"}, {"forest/level.scene", "level"}});
    write_package("cave", {{"cave/rock.png", "rock"}});
    catalog.startup_package = "core";
    catalog.build_id = "b1";
    catalog.scenes["main.scene"] = {};
    catalog.scenes["forest/level.scene"] = {"forest", "cave"};
    write_catalog();
    proj.root = dir.path / "player";
    proj.packaged = true;
    proj.packages_dir = dir.path / "player/packages";
    std::filesystem::create_directories(dir.path / "sandbox");
    files = std::make_shared<file_system>(dir.path / "sandbox");
    pm = package_manager::instantiate(files);
  }

  void write_package(const std::string& name, const std::vector<std::pair<std::string, std::string>>& entries,
      const std::string& build_id = "b1") {
    const auto file = dir.path / "player/packages" / (name + ".package");
    std::filesystem::create_directories(file.parent_path());
    {
      package_writer w(file);
      for (const auto& [path, data] : entries)
        w.add(path, data, package_compression::deflate);
      w.finish(R"({"format": 1, "name": ")" + name + R"(", "build_id": ")" + build_id + R"("})");
      w.commit();
    }
    catalog_package p{name, name + ".package", std::filesystem::file_size(file), build_id, {}};
    for (auto& existing : catalog.packages)
      if (existing.name == name) {
        existing = p;
        return;
      }
    catalog.packages.push_back(p);
    for (const auto& [path, data] : entries)
      catalog.files[path] = name;
  }

  void write_catalog() { write_file_atomically(dir.path / "player/packages/catalog.json", catalog.to_json()); }

  std::string read(const std::string& rel) {
    auto data = files->read_all(rel);
    return data ? *data : std::string{"<missing>"};
  }

  package_catalog catalog;
};

} // namespace

TEST_F(PackageManagerTest, ConfigureMountsTheStartupPackagePermanently) {
  pm->configure(proj);
  EXPECT_TRUE(pm->packaged());
  EXPECT_EQ(read("ui/font.ttf"), "font");
  EXPECT_EQ(files->mounted(), (std::vector<std::string>{"core"}));
  EXPECT_EQ(pm->references("core"), 1);
  EXPECT_THROW(pm->unmount("core"), std::runtime_error);
  pm->process_pending();
  EXPECT_EQ(read("main.scene"), "main");
}

TEST_F(PackageManagerTest, SceneReferencesMountAndReleaseDefersTheUnmount) {
  pm->configure(proj);
  EXPECT_EQ(read("forest/tree.png"), "<missing>");
  pm->acquire_scene("scene:level", "forest/level.scene");
  EXPECT_EQ(read("forest/tree.png"), "tree");
  EXPECT_EQ(read("cave/rock.png"), "rock");
  pm->release("scene:level");
  EXPECT_EQ(pm->pending_unmounts(), (std::vector<std::string>{"cave", "forest"}));
  EXPECT_EQ(read("forest/tree.png"), "tree"); // still mounted until the frame boundary
  pm->process_pending();
  EXPECT_EQ(read("forest/tree.png"), "<missing>");
  EXPECT_EQ(files->mounted(), (std::vector<std::string>{"core"}));
}

TEST_F(PackageManagerTest, AcquireBeforeReleaseKeepsASharedPackageOpen) {
  pm->configure(proj);
  pm->acquire("scene:old", {"forest"});
  const auto before = files->find_mount("forest");
  pm->acquire("scene:new", {"forest", "cave"});
  pm->release("scene:old");
  pm->process_pending();
  EXPECT_EQ(files->find_mount("forest"), before); // never closed or reopened
  EXPECT_EQ(pm->references("forest"), 1);
}

TEST_F(PackageManagerTest, ReacquiringAtZeroInTheSameFrameKeepsItMounted) {
  pm->configure(proj);
  pm->acquire("scene:a", {"cave"});
  const auto before = files->find_mount("cave");
  pm->release("scene:a");
  pm->acquire("scene:b", {"cave"});
  EXPECT_TRUE(pm->pending_unmounts().empty());
  pm->process_pending();
  EXPECT_EQ(files->find_mount("cave"), before);
}

TEST_F(PackageManagerTest, ExplicitMountsAreCounted) {
  pm->configure(proj);
  pm->mount("cave");
  pm->mount("cave");
  pm->unmount("cave");
  pm->process_pending();
  EXPECT_EQ(read("cave/rock.png"), "rock");
  pm->unmount("cave");
  pm->process_pending();
  EXPECT_EQ(read("cave/rock.png"), "<missing>");
  EXPECT_THROW(pm->unmount("cave"), std::runtime_error);
  EXPECT_THROW(pm->mount("nope"), std::runtime_error);
}

TEST_F(PackageManagerTest, OpenStreamOutlivesTheUnmount) {
  pm->configure(proj);
  pm->mount("forest");
  auto reader = files->open("forest/tree.png");
  ASSERT_TRUE(reader);
  pm->unmount("forest");
  pm->process_pending();
  std::string text(4, '\0');
  EXPECT_EQ(reader->read(text.data(), 4), 4U);
  EXPECT_EQ(text, "tree");
}

TEST_F(PackageManagerTest, RuntimeWrittenFilesFallBackToTheSandbox) {
  pm->configure(proj);
  dir.write("sandbox/save.json", "{}");
  EXPECT_EQ(read("save.json"), "{}");
}

TEST_F(PackageManagerTest, PackageFromAnotherBuildIsRefusedAndNothingIsAcquired) {
  pm->configure(proj);
  write_package("cave", {{"cave/rock.png", "rock"}}, "b2"); // catalog updated in memory only
  catalog.packages.back().build_id = "b1";                  // the catalog on disk says b1
  EXPECT_THROW(pm->acquire("scene:x", {"forest", "cave"}), std::runtime_error);
  EXPECT_EQ(pm->references("forest"), 0);
  EXPECT_EQ(read("forest/tree.png"), "<missing>");
}

TEST_F(PackageManagerTest, SizeMismatchAndUnknownSceneAreErrors) {
  dir.write("player/packages/cave.package", "truncated");
  pm->configure(proj);
  EXPECT_THROW(pm->mount("cave"), std::runtime_error);
  EXPECT_THROW(pm->scene_packages("nope.scene"), std::runtime_error);
}

TEST_F(PackageManagerTest, MissingFileHintNamesThePackage) {
  pm->configure(proj);
  EXPECT_NE(pm->missing_file_hint("cave/rock.png").find("\"cave\", which is not mounted"), std::string::npos);
  EXPECT_EQ(pm->missing_file_hint("nowhere.png"), "");
  EXPECT_EQ(pm->find_package("forest/tree.png"), "forest");
}

TEST_F(PackageManagerTest, LooseModeCountsButMountsNothing) {
  scratch_dir src;
  src.write("assets/cave/cave.package.meta", "{}");
  project loose;
  loose.assets_dir = src.path / "assets";
  loose.resources_dir = src.path / "resources";
  pm->configure(loose);
  EXPECT_FALSE(pm->packaged());
  pm->mount("cave");
  EXPECT_EQ(pm->references("cave"), 1);
  EXPECT_TRUE(files->mounted().empty());
  EXPECT_TRUE(pm->scene_packages("any.scene").empty());
  EXPECT_THROW(pm->mount("nope"), std::runtime_error);
}
