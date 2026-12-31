// MIT License © 2026 Binary Dice Games
//
// MCP package tools (spec/36_asset_packages step 12): list_packages and
// build_packages.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/baked/baked_prefab.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_processor.hpp"

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using bdg::genie::testing::scratch_dir;
using mcp::json;

namespace {

/// @brief A source project with packages `core` (startup, main.scene) and
///        `level` (two files).
class McpPackagesTest : public test::GenieSessionTest {
 protected:
  scratch_dir dir;
  genie::project proj;

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    dir.write("assets/core/core.package.meta", "{}");
    dir.write("assets/level/level.package.meta", "{}");
    dir.write("resources/level/a.txt", "a");
    dir.write("resources/level/b.txt", "b");
    auto main = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    std::filesystem::create_directories(dir.path / "resources/core");
    main->save("core/main.scene", dir.path / "resources");
    dir.write(std::string("resources/") + genie::toolchains::kAssetCacheFileName, R"({"entries": [
      {"meta_path": "core/main.meta", "signature": "0", "outputs": ["core/main.scene"]},
      {"meta_path": "level/l.meta", "signature": "0", "outputs": ["level/a.txt", "level/b.txt"]}]})");
    proj.root = dir.path;
    proj.manifest = dir.path / "genie.project";
    proj.name = "t";
    proj.startup_scene = "core/main.scene";
    proj.startup_package = "core";
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.build_dir = dir.path / "build";
    proj.packages_dir = dir.path / "build" / "packages";
    with_context([&](genie::context& gs) {
      gs.package_manager->configure(proj);
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
  }
  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
  }
  json rpc(const std::string& method, json params) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", method}, {"params", std::move(params)}};
    return json::parse(svc_->handle(req.dump()));
  }
  json call(const std::string& tool, json args, bool& is_error) {
    json resp = rpc("tools/call", {{"name", tool}, {"arguments", std::move(args)}});
    EXPECT_TRUE(resp.contains("result")) << resp.dump();
    is_error = resp["result"]["isError"].get<bool>();
    return resp["result"]["structuredContent"];
  }

  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
};

} // namespace

TEST_F(McpPackagesTest, ToolsAreListedWithSchemas) {
  json tools = rpc("tools/list", json::object())["result"]["tools"];
  int found = 0;
  for (const json& t : tools)
    if (t["name"] == "list_packages" || t["name"] == "build_packages") {
      ++found;
      EXPECT_EQ(t["inputSchema"]["type"], "object");
    }
  EXPECT_EQ(found, 2);
}

TEST_F(McpPackagesTest, ListPackagesShowsDeclarationsAndFiles) {
  bool is_error = true;
  json r = call("list_packages", {{"include_files", true}}, is_error);
  ASSERT_FALSE(is_error) << r.dump();
  EXPECT_EQ(r["startup_package"], "core");
  ASSERT_EQ(r["packages"].size(), 2U);
  const json& level = r["packages"][1];
  EXPECT_EQ(level["name"], "level");
  EXPECT_EQ(level["declaration"], "level/level.package.meta");
  EXPECT_EQ(level["file_count"], 2);
  EXPECT_EQ(level["files"], json::array({"level/a.txt", "level/b.txt"}));
  EXPECT_FALSE(level.contains("built_size")) << "not built yet";
  EXPECT_EQ(r["last_build"]["state"], "idle");
}

TEST_F(McpPackagesTest, BuildPackagesWaitsAndReturnsTheStatus) {
  bool is_error = true;
  json r = call("build_packages", json::object(), is_error);
  ASSERT_FALSE(is_error) << r.dump();
  EXPECT_EQ(r["build"]["state"], "succeeded") << r.dump();
  EXPECT_EQ(r["build"]["packages_written"], 2);
  EXPECT_FALSE(r["log_tail"].empty());

  json listed = call("list_packages", json::object(), is_error);
  EXPECT_GT(listed["packages"][1]["built_size"].get<uint64_t>(), 0U);

  r = call("build_packages", json::object(), is_error);
  EXPECT_EQ(r["build"]["packages_skipped"], 2) << "incremental";
}

// A running editor shows what the build baked anew, without a restart.
TEST_F(McpPackagesTest, BuildPackagesReloadsTheAssetsItBaked) {
  std::shared_ptr<genie::tileset_asset> tileset;
  auto write_tileset = [&](genie::context& gs, const std::string& tiles) {
    std::filesystem::create_directories(gs.resource_dir / "tilesets");
    test::write_baked_tileset(gs.resource_dir / "tilesets/m.tileset",
        R"({"atlas": "textures/m.atlas", "groups": [{"id": 1, "name": "grass"}], "tiles": [)" + tiles + "]}");
  };
  with_context([&](genie::context& gs) {
    write_tileset(gs, R"({"id": 1, "image": "g", "group": 1})");
    tileset = std::dynamic_pointer_cast<genie::tileset_asset>(
        gs.asset_manager->load_sync("tilesets/m.tileset", "TilesetAsset"_key));
    ASSERT_TRUE(tileset);
    EXPECT_EQ(tileset->definition().tiles.size(), 1U);
    // As the bake step does.
    write_tileset(gs, R"({"id": 1, "image": "g", "group": 1}, {"id": 2, "image": "h", "group": 1})");
  });
  bool is_error = true;
  json r = call("build_packages", json::object(), is_error);
  ASSERT_FALSE(is_error) << r.dump();
  EXPECT_EQ(tileset->definition().tiles.size(), 2U);
}

TEST_F(McpPackagesTest, BuildPackagesBringsInstancesOfABakedPrefabUpToDate) {
  auto write_prefab = [](genie::context& gs, const std::string& tags) {
    const auto doc = genie::baked::prefab_document_from_text(
        R"({"genie_prefab": 1, "root": {"class": "Object", "node": "#00000007", "fields": {"name": "Crate", "tags": ")" +
        tags + R"("}}})");
    const auto bytes = genie::baked::encode_prefab(doc);
    std::ofstream(gs.resource_dir / "crate.prefab", std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  };
  genie::scene_ptr scene;
  genie::object* crate = nullptr;
  with_context([&](genie::context& gs) {
    write_prefab(gs, "old");
    auto made = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    made->add_layer("Layer"_key, dynamic::create_instance("genie"_key, "Layer"_key));
    made->save("level.scene", gs.resource_dir);
    gs.scene_manager->load("level.scene", "Level"_key);
    scene = gs.scene_manager->find("Level"_key);
    ASSERT_TRUE(scene);
    crate = gs.prefab_manager->instantiate_prefab("crate.prefab", "Level"_key, "Layer"_key, nullptr, "", std::nullopt).get();
    ASSERT_NE(crate, nullptr);
    EXPECT_EQ(crate->get_as<std::string>("tags"_key), "old");
    write_prefab(gs, "new"); // as the bake step does
  });
  bool is_error = true;
  json r = call("build_packages", json::object(), is_error);
  ASSERT_FALSE(is_error) << r.dump();
  EXPECT_EQ(crate->get_as<std::string>("tags"_key), "new");
}

TEST_F(McpPackagesTest, BuildPackagesIsRefusedWhilePlaying) {
  with_context([&](genie::context& gs) { gs.editor_manager->play(gs); });
  bool is_error = false;
  json r = call("build_packages", json::object(), is_error);
  EXPECT_TRUE(is_error);
  with_context([&](genie::context& gs) { gs.editor_manager->stop(gs); });
}
