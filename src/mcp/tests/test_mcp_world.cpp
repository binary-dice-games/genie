// MIT License © 2026 Binary Dice Games
//
// MCP world tools (docs/worlds.md): get_world, create_world and edit_world.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/editor/world_commands.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <civetweb.h>

#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using mcp::json;

namespace {

class McpWorldTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    with_context([&](genie::context& gs) {
      source_ = gs.resource_dir / "source";
      gs.asset_manager->set_source_dir(source_);
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
  }
  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
  }

  json call(const std::string& tool, json args = json::object(), bool expect_error = false) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"},
        {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
    json resp = json::parse(svc_->handle(req.dump()));
    EXPECT_TRUE(resp.contains("result")) << resp.dump();
    EXPECT_EQ(resp["result"]["isError"].get<bool>(), expect_error) << resp.dump();
    return resp["result"]["structuredContent"];
  }

  /// A scene file, with a preview that shows @p area unless it is empty.
  void add_scene_file(const std::string& path, genie::rect area = {},
      genie::world_plane plane = genie::world_plane::floor) {
    const auto file = ctx_->resource_dir / path;
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file) << "{}";
    if (area.max.x <= area.min.x)
      return;
    // The signature and a header chunk: all the stored area needs.
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    png.resize(33 + 12);
    const auto tagged = genie::tag_scene_preview(png, {area, plane});
    ASSERT_FALSE(tagged.empty());
    std::ofstream(file.string() + genie::kScenePreviewSuffix, std::ios::binary)
        .write(reinterpret_cast<const char*>(tagged.data()), static_cast<std::streamsize>(tagged.size()));
  }

  genie::world_definition world(const std::string& path) {
    genie::world_definition out;
    with_context([&](genie::context& gs) {
      if (auto w = genie::load_world(gs, path))
        out = *w->data();
    });
    return out;
  }

  std::filesystem::path source_;
  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
};

} // namespace

TEST_F(McpWorldTest, CreateWritesTheAssetAndShowsIt) {
  EXPECT_EQ(call("get_world")["worlds"], json::array());

  json r = call("create_world", {{"path", "worlds/main.world"}, {"grid", 16}});
  EXPECT_EQ(r["path"], "worlds/main.world");
  EXPECT_TRUE(std::filesystem::exists(source_ / "worlds/main.world"));
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "worlds/main.world")) << "baked";
  EXPECT_EQ(call("get_world")["path"], "worlds/main.world") << "the panel shows it";
  EXPECT_EQ(world("worlds/main.world").grid, 16.0f);

  call("create_world", {{"path", "worlds/main.world"}}, true);
  call("create_world", {{"path", "../main.world"}}, true);
  call("create_world", {{"path", "worlds/main.scene"}}, true);
}

TEST_F(McpWorldTest, EditPlacesScenesAsOneUndoStep) {
  add_scene_file("scenes/town.scene", {{-300.0f, -170.0f}, {310.0f, 180.0f}});
  add_scene_file("scenes/forest.scene");
  call("create_world", {{"path", "worlds/main.world"}});
  EXPECT_EQ(call("get_world")["unplaced_scenes"], json::array({"scenes/forest.scene", "scenes/town.scene"}));

  json r = call("edit_world", {{"scenes", json::array({
      json{{"scene", "scenes/town.scene"}},
      json{{"scene", "scenes/forest.scene"}, {"size", {320, 384}}, {"origin", {-160, -192}}, {"name", "Forest"}},
  })}});
  ASSERT_EQ(r["scenes"].size(), 2u) << r.dump();
  const json& town = r["scenes"][0];
  EXPECT_EQ(town["origin"], json::array({-320.0, -192.0})) << "sized to its preview, on the grid";
  EXPECT_EQ(town["size"], json::array({640.0, 384.0}));
  const json& forest = r["scenes"][1];
  EXPECT_EQ(forest["position"], json::array({640.0, 0.0})) << "right of the first";
  EXPECT_EQ(forest["name"], "Forest");
  EXPECT_EQ(town["neighbours"], json::array({"scenes/forest.scene"}));
  EXPECT_FALSE(town.contains("overlaps"));
  EXPECT_EQ(call("get_world")["unplaced_scenes"], json::array());

  // Only the given fields of a placed scene change.
  r = call("edit_world", {{"scenes", {{{"scene", "scenes/forest.scene"}, {"position", {600, 0}}}}}});
  EXPECT_EQ(r["scenes"][1]["size"], json::array({320.0, 384.0}));
  EXPECT_EQ(r["scenes"][1]["overlaps"], json::array({"scenes/town.scene"}));

  call("undo");
  EXPECT_EQ(world("worlds/main.world").scenes[1].position.x, 640.0f);
  call("undo");
  EXPECT_TRUE(world("worlds/main.world").scenes.empty()) << "both scenes were one step";
}

TEST_F(McpWorldTest, RemoveTakesASceneOffTheMapOnly) {
  add_scene_file("scenes/town.scene");
  call("create_world", {{"path", "worlds/main.world"}});
  call("edit_world", {{"scenes", {{{"scene", "scenes/town.scene"}, {"size", {64, 64}}}}}});
  json r = call("edit_world", {{"remove", {"scenes/town.scene"}}});
  EXPECT_TRUE(r["scenes"].empty());
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "scenes/town.scene"));
  call("edit_world", {{"remove", {"scenes/town.scene"}}}, true);
}

TEST_F(McpWorldTest, TheFirstSceneSetsThePlane) {
  add_scene_file("scenes/cliff.scene", {{0.0f, 0.0f}, {64.0f, 64.0f}}, genie::world_plane::side);
  add_scene_file("scenes/town.scene", {{0.0f, 0.0f}, {64.0f, 64.0f}});
  call("create_world", {{"path", "worlds/main.world"}});
  json r = call("edit_world", {{"scenes", {{{"scene", "scenes/cliff.scene"}}}}});
  EXPECT_EQ(r["plane"], "Side");
  call("edit_world", {{"scenes", {{{"scene", "scenes/town.scene"}}}}}, true);
}

TEST_F(McpWorldTest, BadEditsChangeNothing) {
  add_scene_file("scenes/town.scene");
  call("edit_world", json::object(), true); // no world shown
  call("create_world", {{"path", "worlds/main.world"}});
  const auto fails = [&](json args) {
    json r = call("edit_world", std::move(args), true);
    EXPECT_TRUE(world("worlds/main.world").scenes.empty());
    return r;
  };
  json r = fails({{"scenes", {{{"scene", "scenes/town.scene"}}}}});
  EXPECT_EQ(r["code"], "wrong_state") << "nothing tells its bounds yet: " << r.dump();
  fails({{"scenes", {{{"scene", "scenes/missing.scene"}, {"size", {64, 64}}}}}});
  fails({{"scenes", {{{"scene", "scenes/town.scene"}, {"size", {0, 64}}}}}});
  fails({{"scenes", {{{"scene", "scenes/town.scene"}, {"size", 64}}}}});
  fails({{"plane", "Sky"}});
  fails({{"grid", -1}});
}

TEST_F(McpWorldTest, AWorldEditLeavesTheOpenSceneSaved) {
  call("create_scene", {{"name", "town"}});
  call("save_scene", {{"scene", "town"}, {"path", "scenes/town.scene"}});
  call("create_world", {{"path", "worlds/main.world"}});
  call("edit_world", {{"scenes", {{{"scene", "scenes/town.scene"}, {"size", {64, 64}}}}}});
  with_context([&](genie::context& gs) {
    EXPECT_TRUE(gs.editor_manager->is_saved(bdg::bison::key_t{"town"}, "scenes/town.scene"));
  });
}

TEST_F(McpWorldTest, AToolCanBakeOnAnHttpWorkerThread) {
  svc_->start();
  const std::string body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"create_world","arguments":{}}})";
  char err[256] = {0};
  mg_connection* c = mg_download("127.0.0.1", svc_->port(), 0, err, sizeof err,
      "POST /mcp HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n%s",
      static_cast<int>(body.size()), body.c_str());
  ASSERT_NE(c, nullptr) << err;
  EXPECT_EQ(mg_get_response_info(c)->status_code, 200);
  mg_close_connection(c);
  svc_->stop();
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "worlds/new_world.world"));
}
