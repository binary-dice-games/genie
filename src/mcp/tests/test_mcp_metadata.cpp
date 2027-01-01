// MIT License © 2026 Binary Dice Games
// MCP agent-metadata tools and the agent_access guard (spec/31_agent_metadata).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/metadata/asset_info.hpp"
#include "src/render/png_encode.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
namespace fs = std::filesystem;
using mcp::json;

namespace {

class McpMetadataTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    src_ = fs::temp_directory_path() / ("md_assets_" + std::to_string(std::rand()));
    fs::create_directories(src_ / "atlases");
    std::ofstream(src_ / "atlases" / "pirate.meta") << "{}";
    std::ofstream(src_ / "atlases" / "bare.meta") << "{}";
    with_context([&](genie::context& gs) {
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
      gs.asset_manager->set_source_dir(src_);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
    ok("create_scene", {{"name", "Level"}, {"layers", {"Actors"}}});
  }
  void TearDown() override {
    svc_.reset();
    std::error_code ec;
    fs::remove_all(src_, ec);
    test::GenieSessionTest::TearDown();
  }
  json call(const std::string& tool, json args = json::object()) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"}, {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
    json resp = json::parse(svc_->handle(req.dump()));
    EXPECT_TRUE(resp.contains("result")) << resp.dump();
    is_error_ = resp["result"]["isError"].get<bool>();
    return resp["result"]["structuredContent"];
  }
  json ok(const std::string& tool, json args = json::object()) {
    json r = call(tool, std::move(args));
    EXPECT_FALSE(is_error_) << tool << ": " << r.dump();
    return r;
  }
  json fail(const std::string& tool, json args = json::object()) {
    json r = call(tool, std::move(args));
    EXPECT_TRUE(is_error_) << tool << " should have failed: " << r.dump();
    return r;
  }
  size_t depth() {
    size_t n = 0;
    with_context([&](genie::context& gs) { n = gs.editor_manager->undo_depth(); });
    return n;
  }
  std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
  }
  uint32_t make(const std::string& name, json extra = json::object()) {
    json args = {{"name", name}, {"layer", "Actors"}};
    for (auto& [k, v] : extra.items())
      args[k] = v;
    return ok("create_object", args)["id"].get<uint32_t>();
  }

  fs::path src_;
  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
  bool is_error_ = false;
};

} // namespace

TEST_F(McpMetadataTest, SetInfoOnAnObjectAddsTheComponentAndIsOneUndoStep) {
  const uint32_t id = make("Spawn1");
  const size_t d = depth();
  ok("set_info", {{"target", {{"object", id}}}, {"description", "Pirate enemy spawn"}, {"tags", {"Enemy", "theme:Pirate"}}, {"role", "spawn_point"}});
  EXPECT_EQ(depth(), d + 1);
  json info = ok("get_info", {{"target", {{"object", id}}}});
  EXPECT_EQ(info["description"], "Pirate enemy spawn");
  EXPECT_EQ(info["tags"], json::array({"enemy", "theme:pirate"}));
  EXPECT_EQ(info["role"], "spawn_point");
  EXPECT_EQ(info["authored_by"], "ai"); // MCP writes are marked
  EXPECT_TRUE(info["has_info"]);
  ok("undo");
  EXPECT_FALSE(ok("get_info", {{"target", {{"object", id}}}})["has_info"].get<bool>());
}

TEST_F(McpMetadataTest, PatchSemanticsAndValidationChangeNothingOnFailure) {
  const uint32_t id = make("A");
  ok("set_info", {{"target", {{"object", id}}}, {"tags", {"a", "b"}}, {"notes", "keep"}});
  ok("set_info", {{"target", {{"object", id}}}, {"add_tags", {"c"}}, {"remove_tags", {"a"}}});
  json info = ok("get_info", {{"target", {{"object", id}}}});
  EXPECT_EQ(info["tags"], json::array({"b", "c"}));
  EXPECT_EQ(info["notes"], "keep");
  const size_t d = depth();
  EXPECT_EQ(fail("set_info", {{"target", {{"object", id}}}, {"description", "x"}, {"tags", {"!!!"}}})["code"], "invalid_argument");
  EXPECT_EQ(fail("set_info", {{"target", {{"object", id}}}, {"license", "MIT"}})["code"], "invalid_argument"); // assets only
  EXPECT_EQ(depth(), d);
  EXPECT_NE(ok("get_info", {{"target", {{"object", id}}}})["description"], "x");
}

TEST_F(McpMetadataTest, ProtectedRefusalsAreAtomicInsideBatch) {
  const uint32_t boss = make("Boss");
  const uint32_t other = make("Other");
  ok("set_info", {{"target", {{"object", boss}}}, {"agent_access", "ReadOnly"}});
  const size_t d = depth();
  for (const char* tool : {"set_fields", "set_transform", "delete_objects", "reparent_object", "duplicate_object"}) {
    json args = {{"object", boss}};
    if (std::string{tool} == "set_fields")
      args["fields"] = {{"name", "X"}};
    if (std::string{tool} == "set_transform")
      args["position"] = {1, 2};
    if (std::string{tool} == "delete_objects")
      args = {{"objects", {boss}}};
    EXPECT_EQ(fail(tool, args)["code"], "protected") << tool;
  }
  EXPECT_EQ(fail("create_object", {{"name", "C"}, {"parent", boss}})["code"], "protected");
  EXPECT_EQ(fail("set_info", {{"target", {{"object", boss}}}, {"agent_access", "Editable"}})["code"], "protected"); // cannot unlock
  json r = fail("batch", {{"operations", json::array({json{{"tool", "set_fields"}, {"arguments", {{"object", other}, {"fields", {{"name", "Renamed"}}}}}},
                                                      json{{"tool", "delete_objects"}, {"arguments", {{"objects", {boss}}}}}})}});
  EXPECT_EQ(depth(), d);
  EXPECT_EQ(ok("get_object", {{"object", other}})["name"], "Other"); // the first step was rolled back
}

TEST_F(McpMetadataTest, ChildrenOfAReadOnlyObjectInheritTheLock) {
  const uint32_t boss = make("Boss");
  const uint32_t kid = ok("create_object", {{"name", "Kid"}, {"parent", boss}})["id"].get<uint32_t>();
  ok("set_info", {{"target", {{"object", boss}}}, {"agent_access", "ReadOnly"}});
  json r = fail("set_fields", {{"object", kid}, {"fields", {{"name", "Kid2"}}}});
  EXPECT_EQ(r["code"], "protected");
  EXPECT_NE(r["message"].get<std::string>().find("Boss"), std::string::npos);
  EXPECT_NE(r["message"].get<std::string>().find("contains"), std::string::npos);
}

TEST_F(McpMetadataTest, AssetInfoIsASidecarUndoRestoresExactBytes) {
  const std::string side = (src_ / "atlases" / "pirate.info").string();
  EXPECT_FALSE(fs::exists(side));
  const size_t d = depth();
  ok("set_info", {{"target", {{"asset", "atlases/pirate.atlas"}}}, {"description", "Pirate tiles"}, {"tags", {"theme:pirate"}}});
  EXPECT_TRUE(fs::exists(side));
  const std::string first = slurp(side);
  EXPECT_NE(first.find("Pirate tiles"), std::string::npos);
  ok("set_info", {{"target", {{"asset", "atlases/pirate.atlas"}}}, {"notes", "16 px"}});
  const std::string second = slurp(side);
  EXPECT_EQ(depth(), d + 2);
  ok("undo");
  EXPECT_EQ(slurp(side), first); // exact bytes
  ok("undo");
  EXPECT_FALSE(fs::exists(side)); // the sidecar the command created is removed
  ok("redo");
  ok("redo");
  EXPECT_EQ(slurp(side), second);
}

TEST_F(McpMetadataTest, AssetPartsAndUnsupportedAssets) {
  ok("set_info", {{"target", {{"asset", "atlases/pirate.atlas#hull"}}}, {"description", "Ship hull"}, {"tags", {"kind:ship"}}});
  json part = ok("get_info", {{"target", {{"asset", "atlases/pirate.atlas#hull"}}}});
  EXPECT_EQ(part["description"], "Ship hull");
  json whole = ok("get_info", {{"target", {{"asset", "atlases/pirate.atlas"}}}});
  EXPECT_EQ(whole["parts"][0]["name"], "hull");
  EXPECT_EQ(fail("set_info", {{"target", {{"asset", "hand_placed.png"}}}, {"description", "x"}})["code"], "not_supported");
  json none = ok("get_info", {{"target", {{"asset", "hand_placed.png"}}}});
  EXPECT_FALSE(none["writable"]);
  EXPECT_EQ(fail("set_info", {{"target", {{"asset", "../x.png"}}}, {"description", "x"}})["code"], "not_supported");
}

TEST_F(McpMetadataTest, CorruptSidecarIsNeverOverwritten) {
  std::ofstream(src_ / "atlases" / "bare.info") << "{ not json";
  EXPECT_EQ(fail("set_info", {{"target", {{"asset", "atlases/bare.atlas"}}}, {"description", "x"}})["code"], "wrong_state");
  EXPECT_EQ(slurp(src_ / "atlases" / "bare.info"), "{ not json");
  EXPECT_TRUE(ok("get_info", {{"target", {{"asset", "atlases/bare.atlas"}}}}).contains("invalid_info"));
}

TEST_F(McpMetadataTest, LayerAndSceneDescriptionsAndSketchLayersAreProtected) {
  ok("set_info", {{"target", {{"scene", "Level"}}}, {"description", "Tutorial level"}, {"tags", {"tutorial"}}});
  ok("set_info", {{"target", {{"layer", "Actors"}, {"scene", "Level"}}}, {"description", "Gameplay plane"}});
  EXPECT_EQ(ok("get_info", {{"target", {{"scene", "Level"}}}})["description"], "Tutorial level");
  EXPECT_EQ(ok("get_info", {{"target", {{"layer", "Actors"}}}})["description"], "Gameplay plane");
  with_context([&](genie::context& gs) { genie::create_sketch_layer(*gs.scene_manager->find("Level"_key), "Plan"); });
  EXPECT_EQ(fail("set_info", {{"target", {{"layer", "Plan"}}}, {"description", "x"}})["code"], "protected");
}

TEST_F(McpMetadataTest, TargetsApplyOnePatchToManyAtomically) {
  const uint32_t a = make("A"), b = make("B");
  const size_t d = depth();
  ok("set_info", {{"targets", json::array({json{{"object", a}}, json{{"object", b}}, json{{"asset", "atlases/pirate.atlas"}}})}, {"add_tags", {"bulk"}}});
  EXPECT_EQ(depth(), d + 1); // one undo step for the whole call
  for (uint32_t id : {a, b})
    EXPECT_EQ(ok("get_info", {{"target", {{"object", id}}}})["tags"], json::array({"bulk"}));
  const size_t d2 = depth();
  fail("set_info", {{"targets", json::array({json{{"object", a}}, json{{"asset", "nope.png"}}})}, {"add_tags", {"x"}}});
  EXPECT_EQ(depth(), d2);
  EXPECT_EQ(ok("get_info", {{"target", {{"object", a}}}})["tags"], json::array({"bulk"}));
}

TEST_F(McpMetadataTest, SearchRanksAndFiltersAcrossKinds) {
  make("Spawn1", {{"info", {{"description", "Enemy spawn for the pirate wave"}, {"tags", {"enemy", "theme:pirate"}}, {"role", "spawn_point"}}}});
  make("Chest", {{"info", {{"description", "Loot"}, {"role", "pickup"}, {"tags", {"theme:pirate"}}}}});
  ok("set_info", {{"target", {{"asset", "atlases/pirate.atlas"}}}, {"description", "Pirate tiles and ships"}, {"tags", {"theme:pirate", "kind:tileset"}}});
  json r = ok("search_metadata", {{"query", "pirate"}, {"scene", "Level"}});
  EXPECT_GE(r["hits"].size(), 3u);
  EXPECT_EQ(r["hits"][0]["score"].is_number(), true);
  for (size_t i = 1; i < r["hits"].size(); ++i)
    EXPECT_GE(r["hits"][i - 1]["score"].get<int>(), r["hits"][i]["score"].get<int>()); // ranked
  json spawns = ok("search_metadata", {{"role", "spawn_point"}, {"kinds", {"object"}}, {"scene", "Level"}});
  ASSERT_EQ(spawns["hits"].size(), 1u);
  EXPECT_EQ(spawns["hits"][0]["name"], "Spawn1");
  EXPECT_EQ(ok("search_metadata", {{"tags", {"theme:*"}}, {"not_tags", {"enemy"}}, {"kinds", {"object"}}, {"scene", "Level"}})["hits"].size(), 1u);
  // An undescribed asset is found by its name; hits say so.
  json bare = ok("search_metadata", {{"query", "bare"}, {"kinds", {"asset"}}});
  ASSERT_EQ(bare["hits"].size(), 1u);
  EXPECT_FALSE(bare["hits"][0]["described"]);
  EXPECT_EQ(ok("search_metadata", {{"query", "bare"}, {"kinds", {"asset"}}, {"include_undescribed", false}})["hits"].size(), 0u);
  EXPECT_TRUE(ok("search_metadata", {{"query", "pirate", }, {"limit", 1}, {"scene", "Level"}})["truncated"].get<bool>());
}

TEST_F(McpMetadataTest, ListTagsAndProjectContextAndExistingToolsCarryInfo) {
  const uint32_t id = make("Gate", {{"info", {{"description", "The south gate where the player enters the level"}, {"tags", {"biome:coast"}}, {"role", "entrance"}}}});
  json tags = ok("list_tags", {{"prefix", "biome:"}});
  ASSERT_EQ(tags["tags"].size(), 1u);
  EXPECT_EQ(tags["tags"][0]["tag"], "biome:coast");
  json ctx = ok("get_project_context");
  EXPECT_EQ(ctx["roles"]["entrance"], 1);
  EXPECT_EQ(ctx["coverage"]["objects_with_info"], 1);
  EXPECT_EQ(ctx["coverage"]["assets_total"], 2);
  EXPECT_EQ(ctx["coverage"]["assets_described"], 0);

  EXPECT_EQ(ok("get_object", {{"object", id}})["info"]["role"], "entrance");
  json h = ok("get_scene_hierarchy", {{"scene", "Level"}});
  bool found = false;
  for (const auto& l : h["layers"])
    for (const auto& o : l["objects"])
      if (o["name"] == "Gate") {
        found = true;
        EXPECT_LE(o["info"]["description"].get<std::string>().size(), 100u);
        EXPECT_EQ(o["info"]["tags"], json::array({"biome:coast"}));
      }
  EXPECT_TRUE(found);
  EXPECT_EQ(ok("find_objects", {{"role", "entrance"}})["objects"].size(), 1u);
  EXPECT_EQ(ok("find_objects", {{"tag", "biome:coast"}})["objects"].size(), 1u);
  EXPECT_EQ(ok("find_objects", {{"has_info", false}})["objects"].size(), 0u);
}

TEST_F(McpMetadataTest, SketchElementsAreSearchableButNotWritable) {
  with_context([&](genie::context& gs) {
    auto sc = gs.scene_manager->find("Level"_key);
    auto* sk = genie::create_sketch_layer(*sc, "Map design");
    auto e = dynamic::instantiate<genie::sketch_element>("genie"_key, "SketchElement"_key);
    e->set_kind(genie::sketch_kind::Polygon);
    (*e)["name"_key] = std::string{"Enchanted Forest"};
    (*e)["tags"_key] = std::string{"biome:forest"};
    sk->add_element(e);
  });
  json r = ok("search_metadata", {{"query", "enchanted forest"}, {"kinds", {"sketch"}}, {"scene", "Level"}});
  ASSERT_EQ(r["hits"].size(), 1u);
  EXPECT_EQ(r["hits"][0]["address"]["sketch"], "Map design");
  EXPECT_EQ(ok("get_project_context")["sketches"][0]["sketch"], "Map design");
}

TEST_F(McpMetadataTest, ListAssetsCarriesInfoAndFiltersByDescribedAndTags) {
  // The scan lists baked files in the resource dir; info comes from the source tree.
  with_context([&](genie::context& gs) {
    fs::create_directories(gs.resource_dir / "atlases");
    std::ofstream(gs.resource_dir / "atlases" / "pirate.png") << "x";
    std::ofstream(gs.resource_dir / "atlases" / "bare.png") << "x";
  });
  ok("set_info", {{"target", {{"asset", "atlases/pirate.png"}}}, {"description", "Pirate tiles"}, {"tags", {"theme:pirate"}}});
  std::ofstream(src_ / "atlases" / "_folder.info") << R"({"format":1,"description":"The pirate pack","authored_by":"human"})";

  json all = ok("list_assets", {{"folder", "atlases"}});
  EXPECT_EQ(all["folder_info"]["description"], "The pirate pack");
  size_t with_info = 0;
  for (const auto& a : all["assets"])
    if (a.contains("info")) {
      ++with_info;
      EXPECT_EQ(a["path"], "atlases/pirate.png");
      EXPECT_EQ(a["info"]["description"], "Pirate tiles");
    }
  EXPECT_EQ(with_info, 1u);

  json undescribed = ok("list_assets", {{"folder", "atlases"}, {"described", false}});
  for (const auto& a : undescribed["assets"])
    EXPECT_FALSE(a.contains("info"));
  EXPECT_EQ(ok("list_assets", {{"folder", "atlases"}, {"described", true}})["assets"].size(), 1u);
  EXPECT_EQ(ok("list_assets", {{"folder", "atlases"}, {"tags", {"theme:*"}}})["assets"].size(), 1u);
  EXPECT_EQ(ok("list_assets", {{"folder", "atlases"}, {"tags", {"kind:other"}}})["assets"].size(), 0u);
}

TEST_F(McpMetadataTest, AssetPreviewReturnsAPngCapsTheSizeAndExplainsMistakes) {
  std::vector<uint8_t> rgba(64 * 32 * 4, 200);
  auto png = genie::encode_png_rgba(rgba.data(), 64, 32, 64 * 4);
  ASSERT_FALSE(png.empty());
  with_context([&](genie::context& gs) {
    fs::create_directories(gs.resource_dir / "textures" / "ship.thumbnails");
    for (const auto& p : {gs.resource_dir / "textures" / "hero.png", gs.resource_dir / "textures" / "ship.thumbnails" / "hull.png"})
      std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    std::ofstream(gs.resource_dir / "textures" / "ship.atlas") << "{}";
  });
  auto call_raw = [&](json args) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"}, {"params", {{"name", "get_asset_preview"}, {"arguments", args}}}};
    return json::parse(svc_->handle(req.dump()));
  };
  json r = call_raw({{"path", "textures/hero.png"}, {"width", 16}});
  ASSERT_FALSE(r["result"]["isError"].get<bool>()) << r.dump();
  ASSERT_EQ(r["result"]["content"].size(), 2u);
  EXPECT_EQ(r["result"]["content"][1]["mimeType"], "image/png");
  EXPECT_EQ(r["result"]["structuredContent"]["image_size"], json::array({16, 8}));
  EXPECT_EQ(r["result"]["structuredContent"]["source_size"], json::array({64, 32}));
  // Never upscaled, and the width is capped.
  EXPECT_EQ(call_raw({{"path", "textures/hero.png"}, {"width", 9999}})["result"]["structuredContent"]["image_size"], json::array({64, 32}));
  // An atlas image comes from its baked thumbnail; a bad part lists the valid ones.
  EXPECT_FALSE(call_raw({{"path", "textures/ship.atlas#hull"}})["result"]["isError"].get<bool>());
  json bad = fail("get_asset_preview", {{"path", "textures/ship.atlas"}, {"part", "nope"}});
  EXPECT_EQ(bad["code"], "not_found");
  EXPECT_NE(bad["hint"].get<std::string>().find("hull"), std::string::npos);
  EXPECT_EQ(fail("get_asset_preview", {{"path", "textures/ship.atlas"}})["code"], "invalid_argument");
  EXPECT_EQ(fail("get_asset_preview", {{"path", "../secret.png"}})["code"], "invalid_argument");
  EXPECT_EQ(fail("get_asset_preview", {{"path", "textures/missing.png"}})["code"], "not_found");
  EXPECT_EQ(fail("get_asset_preview", {{"path", "textures/ship.atlas.json"}})["code"], "not_supported");
}

TEST_F(McpMetadataTest, TheProjectResourceMirrorsTheContextTool) {
  make("Gate", {{"info", {{"role", "entrance"}}}});
  json resp = json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":5,"method":"resources/read","params":{"uri":"genie://project"}})"));
  ASSERT_TRUE(resp.contains("result")) << resp.dump();
  json body = json::parse(resp["result"]["contents"][0]["text"].get<std::string>());
  EXPECT_EQ(body["roles"]["entrance"], 1);
  json list = json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":6,"method":"resources/list"})"));
  EXPECT_NE(list.dump().find("genie://project"), std::string::npos);
}

TEST_F(McpMetadataTest, ProjectInfoAndGuideComeFromTheManifestAndStayInsideTheProject) {
  fs::path root = src_ / "proj";
  fs::create_directories(root / "assets");
  fs::path assets = root / "assets";
  std::ofstream(root / "genie.project")
      << R"({"name":"Pirates","info":{"description":"2D pirate roguelike, 1 unit = 1 pixel","tags":["genre:roguelike"]},"guide":"GUIDE.md"})";
  std::ofstream(root / "GUIDE.md") << "Keep the palette small.";
  with_context([&](genie::context& gs) { gs.asset_manager->set_source_dir(assets); });
  json ctx = ok("get_project_context");
  EXPECT_EQ(ctx["project"]["name"], "Pirates");
  EXPECT_EQ(ctx["project"]["info"]["tags"][0], "genre:roguelike");
  EXPECT_EQ(ctx["project"]["guide"], "Keep the palette small.");
  std::ofstream(root / "genie.project") << R"({"name":"X","guide":"../outside.md"})";
  std::ofstream(src_ / "outside.md") << "secret";
  EXPECT_FALSE(ok("get_project_context")["project"].contains("guide"));
}

// The demo project's shipped sidecars parse, and search finds the described assets.
TEST_F(McpMetadataTest, TheShippedDemoSidecarsParseAndSearchFindsThem) {
  const fs::path assets = fs::path(GENIE_DEMO_PROJECT_DIR) / "assets";
  size_t parsed = 0;
  for (auto it = fs::recursive_directory_iterator(assets); it != fs::recursive_directory_iterator(); ++it)
    if (it->path().extension() == ".info") {
      EXPECT_NO_THROW(bdg::genie::metadata::read_asset_info(it->path())) << it->path();
      ++parsed;
    }
  EXPECT_GE(parsed, 15u);
  with_context([&](genie::context& gs) { gs.asset_manager->set_source_dir(assets); });
  json r = ok("search_metadata", {{"query", "slime enemy"}, {"kinds", {"asset"}}});
  ASSERT_FALSE(r["hits"].empty());
  EXPECT_EQ(r["hits"][0]["address"], "prefabs/slime");
  EXPECT_FALSE(ok("search_metadata", {{"tags", {"topic:lighting"}}, {"kinds", {"asset"}}})["hits"].empty());
  json ctx = ok("get_project_context");
  EXPECT_EQ(ctx["project"]["name"], "Genie Demos");
  EXPECT_GE(ctx["coverage"]["assets_described"].get<int>(), 15);
}

// ── set_layer, scene view, scripts and project info (spec/22 5.3b) ──────────

TEST_F(McpMetadataTest, SetSceneSetsTheScenesFields) {
  ok("create_scene", {{"name", "G"}});
  const size_t d = depth();
  ok("set_scene", {{"scene", "G"}, {"fields", {{"cell_size", 16.0}, {"physics_plane", "Vertical"}}}});
  EXPECT_EQ(depth(), d + 1) << "one undo step";
  auto cell_size = [&] {
    float size = 0.0f;
    with_context([&](genie::context& gs) { size = gs.scene_manager->find("G"_key)->cell_size(); });
    return size;
  };
  EXPECT_FLOAT_EQ(cell_size(), 16.0f);
  ok("undo");
  EXPECT_FLOAT_EQ(cell_size(), 32.0f);
  EXPECT_EQ(fail("set_scene", {{"scene", "G"}, {"fields", {{"grid", 16.0}}}})["code"], "unknown_field");
  EXPECT_EQ(fail("set_scene", {{"scene", "G"}, {"fields", {{"layers", json::array()}}}})["code"], "unknown_field");
}

TEST_F(McpMetadataTest, SetLayerRenamesReordersAndSetsFieldsAsOneUndoStep) {
  ok("create_scene", {{"name", "L"}, {"layers", {"Ground", "Actors", "Sky"}}});
  auto names = [&] {
    json h = ok("get_scene_hierarchy", {{"scene", "L"}});
    std::vector<std::string> out;
    for (const auto& l : h["layers"])
      out.push_back(l["layer"].get<std::string>());
    return out;
  };
  const size_t d = depth();
  ok("set_layer", {{"layer", "Sky"}, {"index", 0}, {"name", "Backdrop"}, {"fields", {{"camera_distance", 4.0}, {"visible", false}}}});
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(names(), (std::vector<std::string>{"Backdrop", "Ground", "Actors"}));
  ok("undo");
  EXPECT_EQ(names(), (std::vector<std::string>{"Ground", "Actors", "Sky"}));

  ok("set_layer", {{"layer", "Sky"}, {"fields", {{"backdrop", true}, {"perspective", false}}}});
  with_context([](genie::context& gs) {
    gs.scene_manager->find("L"_key)->for_each_layer_ordered([](bdg::bison::key_t, genie::layer& l) {
      const bool sky = l.get_as<std::string>("name"_key, "") == "Sky";
      EXPECT_EQ(l.backdrop(), sky);
      EXPECT_EQ(l.perspective_enabled(), !sky);
    });
  });

  ok("set_layer", {{"layer", "Sky"}, {"fields", {{"haze", {0.5, 0.25, 1.0, 0.75}}}}});
  with_context([](genie::context& gs) {
    gs.scene_manager->find("L"_key)->for_each_layer_ordered([](bdg::bison::key_t, genie::layer& l) {
      const bool sky = l.get_as<std::string>("name"_key, "") == "Sky";
      EXPECT_EQ(l.haze(), sky ? (genie::color4{0.5f, 0.25f, 1.0f, 0.75f}) : (genie::color4{1.0f, 1.0f, 1.0f, 0.0f}));
    });
  });

  EXPECT_EQ(fail("set_layer", {{"layer", "Sky"}, {"fields", {{"locked", false}}}})["code"], "unknown_field");
  EXPECT_EQ(fail("set_layer", {{"layer", "Sky"}, {"name", "Ground"}})["code"], "invalid_argument");
  EXPECT_EQ(fail("set_layer", {{"layer", "Sky"}, {"index", 3}})["code"], "out_of_range");
  with_context([](genie::context& gs) {
    using namespace bdg::bison;
    auto sc = gs.scene_manager->find("L"_key);
    sc->for_each_layer_ordered([](bdg::bison::key_t, genie::layer& l) { l["locked"_key] = true; });
  });
  EXPECT_EQ(fail("set_layer", {{"layer", "Sky"}, {"index", 0}})["code"], "protected");
}

TEST_F(McpMetadataTest, CreateAndDeleteLayerAreOneUndoStepEach) {
  ok("create_scene", {{"name", "L"}, {"layers", {"Ground", "Sky"}}});
  auto names = [&] {
    json h = ok("get_scene_hierarchy", {{"scene", "L"}});
    std::vector<std::string> out;
    for (const auto& l : h["layers"])
      out.push_back(l["layer"].get<std::string>());
    return out;
  };
  using list = std::vector<std::string>;
  const size_t d = depth();
  json made = ok("create_layer", {{"name", "Actors"}, {"index", 1}, {"fields", {{"sort_mode", "YSort"}}},
                                     {"info", {{"description", "Everyone who moves"}}}});
  EXPECT_EQ(made["layer"], "Actors");
  EXPECT_EQ(made["layers"], (json{"Ground", "Actors", "Sky"}));
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(ok("get_info", {{"target", {{"layer", "Actors"}}}})["description"], "Everyone who moves");
  ok("undo");
  EXPECT_EQ(names(), (list{"Ground", "Sky"}));
  ok("create_layer", {{"name", "Front"}});
  EXPECT_EQ(names(), (list{"Ground", "Sky", "Front"})) << "in front without an index";

  EXPECT_EQ(fail("create_layer", {{"name", "sky"}})["code"], "invalid_argument") << "a used name";
  EXPECT_EQ(fail("create_layer", {{"name", "X"}, {"index", 4}})["code"], "out_of_range");
  EXPECT_EQ(fail("create_layer", {{"name", "X"}, {"fields", {{"locked", true}}}})["code"], "unknown_field");
  EXPECT_EQ(names(), (list{"Ground", "Sky", "Front"})) << "a refused call leaves nothing behind";

  ok("create_object", {{"scene", "L"}, {"layer", "Sky"}, {"name", "Cloud"}});
  EXPECT_EQ(fail("delete_layer", {{"layer", "Sky"}})["code"], "wrong_state") << "it has an object";
  EXPECT_EQ(ok("delete_layer", {{"layer", "Sky"}, {"with_objects", true}})["objects"], 1);
  EXPECT_EQ(names(), (list{"Ground", "Front"}));
  ok("undo");
  EXPECT_EQ(names(), (list{"Ground", "Sky", "Front"}));
  EXPECT_EQ(ok("find_objects", {{"scene", "L"}, {"name", "Cloud"}})["objects"].size(), 1u) << "its objects come back";

  ok("delete_layer", {{"layer", "Front"}});
  ok("delete_layer", {{"layer", "Ground"}});
  EXPECT_EQ(fail("delete_layer", {{"layer", "Sky"}, {"with_objects", true}})["code"], "wrong_state") << "the last one";
  EXPECT_EQ(fail("delete_layer", {{"layer", "Front"}})["code"], "not_found");
  with_context([](genie::context& gs) {
    using namespace bdg::bison;
    auto sc = gs.scene_manager->find("L"_key);
    sc->for_each_layer_ordered([](bdg::bison::key_t, genie::layer& l) { l["locked"_key] = true; });
  });
  ok("create_layer", {{"name", "Free"}});
  EXPECT_EQ(fail("delete_layer", {{"layer", "Sky"}, {"with_objects", true}})["code"], "protected");
}

// A renamed layer keeps its key; a new layer with the old name is another one.
TEST_F(McpMetadataTest, ALayerWithTheOldNameOfARenamedOneIsItsOwn) {
  ok("create_scene", {{"name", "L"}, {"layers", {"Layer"}}});
  ok("create_object", {{"scene", "L"}, {"layer", "Layer"}, {"name", "Floor"}});
  ok("set_layer", {{"layer", "Layer"}, {"name", "Ground"}});
  EXPECT_EQ(ok("create_layer", {{"name", "Layer"}})["layers"], (json{"Ground", "Layer"}));
  ok("create_object", {{"scene", "L"}, {"layer", "Layer"}, {"name", "Tree"}});
  auto path = [&](const char* name) {
    return ok("find_objects", {{"scene", "L"}, {"name", name}})["objects"][0]["path"].get<std::string>();
  };
  EXPECT_EQ(path("Floor"), "Ground/Floor");
  EXPECT_EQ(path("Tree"), "Layer/Tree");
  const json tree = ok("find_objects", {{"scene", "L"}, {"name", "Tree"}})["objects"][0]["id"];
  EXPECT_EQ(ok("get_object", {{"scene", "L"}, {"object", tree}})["layer"], "Layer");
  ok("delete_layer", {{"layer", "Layer"}, {"with_objects", true}});
  EXPECT_EQ(path("Floor"), "Ground/Floor");
}

TEST_F(McpMetadataTest, SetSceneViewRecordsTheRequest) {
  const uint32_t id = make("Target");
  ok("set_scene_view", {{"center", {10, 20}}, {"zoom", 2}});
  with_context([](genie::context& gs) {
    const auto request = gs.editor_manager->scene_view_request().second;
    ASSERT_TRUE(request.center && request.zoom);
    EXPECT_FLOAT_EQ(request.center->y, 20.0f);
  });
  ok("set_scene_view", {{"frame", {id}}});
  with_context([](genie::context& gs) { EXPECT_EQ(gs.editor_manager->scene_view_request().second.frame.size(), 1u); });
  fail("set_scene_view", json::object());
  fail("set_scene_view", {{"frame", {id}}, {"zoom", 1}});
  EXPECT_EQ(fail("set_scene_view", {{"zoom", 100}})["code"], "out_of_range");
}

TEST_F(McpMetadataTest, ScriptsAreCheckedWrittenBakedAttachedAndUndone) {
  EXPECT_EQ(fail("write_script", {{"path", "scripts/a.py"}, {"source", "def f(:\n"}})["code"], "invalid_argument");
  EXPECT_FALSE(fs::exists(src_ / "scripts" / "a.py"));
  fail("write_script", {{"path", "../a.py"}, {"source", "x = 1\n"}});

  const std::string source = "from genie import Behaviour\n\nclass A(Behaviour):\n    pass\n";
  EXPECT_EQ(ok("write_script", {{"path", "scripts/a.py"}, {"source", source}})["created"], true);
  EXPECT_EQ(slurp(src_ / "scripts" / "a.py"), source);
  EXPECT_TRUE(fs::exists(src_ / "scripts" / "a.meta"));
  with_context([&](genie::context& gs) { EXPECT_EQ(slurp(gs.resource_dir / "scripts" / "a.py"), source); });
  EXPECT_EQ(ok("read_script", {{"path", "scripts/a.py"}})["source"], source);

  const uint32_t id = make("Scripted");
  EXPECT_EQ(ok("attach_script", {{"object", id}, {"path", "scripts/a.py"}})["slot"], 0);
  EXPECT_EQ(ok("attach_script", {{"object", id}, {"path", "scripts/a.py"}})["slot"], 1);
  EXPECT_EQ(fail("attach_script", {{"object", id}, {"path", "scripts/no.py"}})["code"], "not_found");
  EXPECT_TRUE(ok("get_script_status")["slots"].is_array());

  ok("undo"); // second slot
  ok("undo"); // first slot and component
  ok("undo"); // the object
  ok("undo"); // the script
  EXPECT_FALSE(fs::exists(src_ / "scripts" / "a.py"));
  EXPECT_FALSE(fs::exists(src_ / "scripts" / "a.meta"));
  with_context([](genie::context& gs) { EXPECT_FALSE(fs::exists(gs.resource_dir / "scripts" / "a.py")); });
}

TEST_F(McpMetadataTest, SetProjectInfoKeepsTheManifestAndUndoRestoresIt) {
  const fs::path root = src_ / "project";
  fs::create_directories(root / "assets");
  with_context([&](genie::context& gs) { gs.asset_manager->set_source_dir(root / "assets"); });
  const std::string manifest = R"({"name":"Pirates","format":1,"info":{"tags":["a:b"]}})";
  std::ofstream(root / "genie.project", std::ios::binary) << manifest;

  ok("set_project_info", {{"description", "Sail around"}, {"guide", "Keep the palette small."}});
  json project = ok("get_project_context")["project"];
  EXPECT_EQ(project["name"], "Pirates");
  EXPECT_EQ(project["info"]["description"], "Sail around");
  EXPECT_EQ(project["info"]["tags"][0], "a:b");
  EXPECT_EQ(project["guide"], "Keep the palette small.");
  ok("undo");
  EXPECT_EQ(slurp(root / "genie.project"), manifest);
  EXPECT_FALSE(fs::exists(root / "GUIDE.md"));

  std::ofstream(root / "GUIDE.md") << "the user's own notes";
  EXPECT_EQ(fail("set_project_info", {{"guide", "mine"}})["code"], "protected");
}
