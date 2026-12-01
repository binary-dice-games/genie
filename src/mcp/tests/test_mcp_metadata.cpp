// MIT License © 2026 Binary Dice Games
// MCP agent-metadata tools and the agent_access guard (spec/31_agent_metadata).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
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
