// MIT License © 2026 Binary Dice Games
// Creating, renaming and deleting source assets (src/editor/asset_files.hpp).
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_shader.hpp"
#include "src/editor/asset_files.hpp"
#include "src/server/genie_registry.hpp"
#include "src/toolchains/animation_toolchain.hpp"
#include "src/toolchains/import_pipeline.hpp"
#include "src/toolchains/input_map_toolchain.hpp"
#include "src/toolchains/rebake.hpp"
#include "src/toolchains/prefab_toolchain.hpp"
#include "src/toolchains/scene_toolchain.hpp"
#include "src/toolchains/script_toolchain.hpp"
#include "src/toolchains/shader_toolchain.hpp"
#include "src/toolchains/world_toolchain.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace fs = std::filesystem;
using namespace bdg::genie;

namespace {

class AssetFilesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    root = fs::temp_directory_path() / "genie_asset_files_test";
    fs::remove_all(root);
    fs::create_directories(source = root / "assets");
    fs::create_directories(resources = root / "resources");
  }
  void TearDown() override {
    fs::remove_all(root);
  }

  std::string create(const std::string& type, const std::string& folder = "things") {
    std::string error;
    auto meta = create_asset(source, folder, type, error);
    EXPECT_TRUE(meta) << error;
    return meta.value_or(std::string{});
  }

  nlohmann::json json_of(const fs::path& file) {
    std::ifstream in{file};
    return nlohmann::json::parse(in, nullptr, false);
  }

  fs::path root, source, resources;
  std::string error;
};

} // namespace

TEST_F(AssetFilesTest, ANewAssetHasItsSourceMetaAndInfoAndBakes) {
  // Shader and post effect sources need a GLSL compiler to bake.
  for (const std::string type : {"scene", "prefab", "script", "animation", "input_map", "world"}) {
    const std::string meta = create(type);
    EXPECT_EQ(meta, "things/new_" + type + ".meta");
    EXPECT_TRUE(fs::exists(source / "things" / ("new_" + type + ".info")));
    EXPECT_TRUE(toolchains::rebake(source, resources, source / meta,
        [](toolchains::toolchain_registry& r) {
          // Not all of them: the image toolchains' stb clashes with wish's.
          toolchains::register_scene_toolchain(r);
          toolchains::register_prefab_toolchain(r);
          toolchains::register_script_toolchain(r);
          toolchains::register_animation_toolchain(r);
          toolchains::register_input_map_toolchain(r);
          toolchains::register_world_toolchain(r);
        },
        error))
        << type << ": " << error;
  }
}

// A new sprite shader has the form that runs on both backends: it bakes to
// SPIR-V (sdl3_gpu) and to GLSL (sdl3_gl).
TEST_F(AssetFilesTest, ANewSpriteShaderBakesForBothBackends) {
#ifdef _WIN32
  if (std::system("glslc --version >NUL 2>&1") != 0)
#else
  if (std::system("glslc --version >/dev/null 2>&1") != 0)
#endif
    GTEST_SKIP() << "glslc not on PATH";
  const std::string meta = create("shader");
  ASSERT_TRUE(toolchains::rebake(source, resources, source / meta,
      [](toolchains::toolchain_registry& r) {
        r.register_toolchain(std::make_shared<toolchains::shader_toolchain>("glslc"));
      },
      error))
      << error;
  const auto bytes = baked::read_file(resources / "things/new_shader.shader");
  const auto shader = baked::decode_shader(bytes.data(), bytes.size());
  EXPECT_FALSE(shader.fragment_glsl.empty());
  EXPECT_TRUE(fs::exists(resources / "things" / shader.fragment_glsl));
  EXPECT_TRUE(fs::exists(resources / "things" / shader.fragment_spv));
}

TEST_F(AssetFilesTest, NamesAreNumberedWhenTaken) {
  EXPECT_EQ(create("script"), "things/new_script.meta");
  EXPECT_EQ(create("script"), "things/new_script_2.meta");
  EXPECT_EQ(create("package", ""), "new_package.package.meta");
}

TEST_F(AssetFilesTest, RefusesFoldersOutsideTheSourceTree) {
  EXPECT_FALSE(create_asset(source, "../elsewhere", "script", error));
  EXPECT_FALSE(create_asset(source, "textures/x.atlas", "script", error));
  EXPECT_FALSE(create_asset(source, "", "texture", error));
}

TEST_F(AssetFilesTest, RenameMovesSourceMetaAndInfoAndDropsOldBakes) {
  create("script");
  std::ofstream(resources / "stale.marker") << "kept";
  fs::create_directories(resources / "things");
  std::ofstream(resources / "things/new_script.py") << "old bake";

  const auto meta = rename_asset(source, resources, "things/new_script.py", "hero", error);
  ASSERT_TRUE(meta) << error;
  EXPECT_EQ(*meta, "things/hero.meta");
  EXPECT_TRUE(fs::exists(source / "things/hero.py"));
  EXPECT_TRUE(fs::exists(source / "things/hero.info"));
  EXPECT_FALSE(fs::exists(source / "things/new_script.py"));
  EXPECT_FALSE(fs::exists(source / "things/new_script.meta"));
  EXPECT_EQ(json_of(source / "things/hero.meta")["sources"][0]["path"], "hero.py");
  EXPECT_FALSE(fs::exists(resources / "things/new_script.py"));
  EXPECT_TRUE(fs::exists(resources / "stale.marker"));
}

TEST_F(AssetFilesTest, RenameRefusesTakenAndInvalidNames) {
  create("script");
  create("script");
  for (const std::string name : {"new_script_2", "new_script", "", "a/b", "a.b", ".."})
    EXPECT_FALSE(rename_asset(source, resources, "things/new_script.py", name, error)) << name;
  EXPECT_TRUE(fs::exists(source / "things/new_script.py"));
  EXPECT_FALSE(rename_asset(source, resources, "things/missing.py", "x", error));
}

TEST_F(AssetFilesTest, DeleteRemovesOwnFilesButNotSharedSources) {
  fs::create_directories(source / "textures");
  std::ofstream(source / "textures/shared.png") << "png";
  std::ofstream(source / "textures/set.meta")
      << R"({"toolchain": "tileset", "sources": [{"role": "images", "path": "shared.png"}]})";
  ASSERT_TRUE(delete_asset(source, resources, "textures/set.tileset", error)) << error;
  EXPECT_FALSE(fs::exists(source / "textures/set.meta"));
  EXPECT_TRUE(fs::exists(source / "textures/shared.png"));

  create("scene");
  ASSERT_TRUE(delete_asset(source, resources, "things/new_scene.scene", error)) << error;
  EXPECT_TRUE(fs::is_empty(source / "things"));
  EXPECT_FALSE(delete_asset(source, resources, "textures/atlas.atlas#hero", error));
}

TEST_F(AssetFilesTest, TheMetaOfAResource) {
  EXPECT_EQ(meta_path_of("textures/demo.atlas#a.b/c"), "textures/demo.meta");
  EXPECT_EQ(meta_path_of("a.b/x.thumbnail.png"), "a.b/x.meta");
  EXPECT_EQ(meta_path_of("x"), "x.meta");
}

TEST_F(AssetFilesTest, ImportedAssetsAreRenamedAndDeletedOnlyOnceDetached) {
  create("script");
  std::ofstream(source / "things/art.meta") << R"({"import": {"importer": "glb", "sources": ["a.glb"]}})";
  std::ofstream(source / "things/art.import.lock") << R"({"format": 1, "importer": "glb", "version": 1,
      "settings": "0", "inputs": [], "outputs": [{"path": "things/new_script.meta", "document": {}},
      {"path": "things/new_script.py", "hash": "0"}]})";

  EXPECT_FALSE(rename_asset(source, resources, "things/new_script.py", "hero", error));
  EXPECT_NE(error.find("things/art.meta"), std::string::npos) << error;
  EXPECT_NE(error.find("Detach"), std::string::npos) << error;
  error.clear();
  EXPECT_FALSE(delete_asset(source, resources, "things/new_script.py", error));
  EXPECT_NE(error.find("Detach"), std::string::npos) << error;
  EXPECT_TRUE(fs::exists(source / "things/new_script.py"));

  ASSERT_TRUE(toolchains::detach_import(source, "things/art.meta", error)) << error;
  EXPECT_FALSE(fs::exists(source / "things/art.import.lock"));
  EXPECT_TRUE(rename_asset(source, resources, "things/new_script.py", "hero", error)) << error;
  EXPECT_TRUE(delete_asset(source, resources, "things/hero.py", error)) << error;
}

TEST_F(AssetFilesTest, CreatesRenamesAndDeletesInAnExternalFolder) {
  const fs::path shared = root / "shared";
  fs::create_directories(shared);
  const source_tree tree{source, {{"common", shared}}};
  const auto meta = create_asset(tree, "common/things", "script", error);
  ASSERT_TRUE(meta) << error;
  EXPECT_EQ(*meta, "common/things/new_script.meta");
  EXPECT_TRUE(fs::exists(shared / "things" / "new_script.py"));
  EXPECT_FALSE(fs::exists(source / "common"));

  const auto register_script = [](toolchains::toolchain_registry& r) { toolchains::register_script_toolchain(r); };
  ASSERT_TRUE(toolchains::rebake(tree, resources, tree.resolve(*meta), register_script, error)) << error;
  EXPECT_TRUE(fs::exists(resources / "common" / "things" / "new_script.py"));

  const auto renamed = rename_asset(tree, resources, "common/things/new_script.py", "door", error);
  ASSERT_TRUE(renamed) << error;
  EXPECT_EQ(*renamed, "common/things/door.meta");
  EXPECT_TRUE(fs::exists(shared / "things" / "door.py"));
  EXPECT_FALSE(fs::exists(resources / "common" / "things" / "new_script.py"));

  ASSERT_TRUE(delete_asset(tree, resources, "common/things/door.py", error)) << error;
  EXPECT_FALSE(fs::exists(shared / "things" / "door.py"));
}
