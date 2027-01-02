// MIT License © 2026 Binary Dice Games
// Tests for the MCP server: protocol, tools, undo grouping and the JSON bridge
// (spec/22_mcp_server/DESIGN.md). No socket: the service is driven through
// mcp_service::handle(), the same entry point the HTTP transport calls.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/input/input_manager.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/editor/scene_path.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <string>

namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using mcp::json;

namespace {

class McpTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    // Behave like a session with the editor shell attached (edit mode).
    with_context([](genie::context& gs) {
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
  }

  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
  }

  /// @brief tools/call; returns the structured payload and sets `is_error`.
  json call(const std::string& tool, json args = json::object()) {
    json req = {{"jsonrpc", "2.0"},
                {"id", ++id_},
                {"method", "tools/call"},
                {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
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

  size_t undo_depth() {
    size_t n = 0;
    with_context([&](genie::context& gs) { n = gs.editor_manager->undo_depth(); });
    return n;
  }

  std::unique_ptr<mcp::mcp_service> svc_;
  int id_ = 0;
  bool is_error_ = false;
};

const json kEnemyComponents = json::array(
    {json{{"class", "PoseComponent"}},
     json{{"class", "SpriteComponent"}, {"fields", {{"width", 32.0}, {"height", 48.0}}}}});

// ── Protocol ─────────────────────────────────────────────────────────────────

TEST_F(McpTest, InitializeAndListTools) {
  json init = json::parse(svc_->handle(
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","clientInfo":{"name":"t"}}})"));
  EXPECT_EQ(init["result"]["protocolVersion"], "2025-06-18");
  EXPECT_TRUE(init["result"]["capabilities"].contains("tools"));
  EXPECT_FALSE(init["result"]["instructions"].get<std::string>().empty());

  EXPECT_EQ(svc_->handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"), "");

  json list = json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"));
  std::set<std::string> names;
  for (const auto& t : list["result"]["tools"]) {
    names.insert(t["name"].get<std::string>());
    EXPECT_EQ(t["inputSchema"]["type"], "object");
  }
  for (const char* n : {"get_editor_state", "get_scene_hierarchy", "create_object", "batch", "undo", "describe_class"})
    EXPECT_TRUE(names.count(n)) << n;
}

TEST_F(McpTest, PerformanceStatsStartCollectionWithoutAnUndoEntry) {
  const size_t depth = undo_depth();
  const json first = ok("get_performance_stats");
  EXPECT_TRUE(first["collecting"].get<bool>());
  EXPECT_TRUE(first.contains("note"));
  EXPECT_TRUE(first["systems"].contains("physics"));
  EXPECT_TRUE(first["counters"].contains("draw_calls"));
  EXPECT_EQ(undo_depth(), depth);
  fail("get_performance_stats", {{"window", 0}});
}

TEST_F(McpTest, ProtocolErrors) {
  EXPECT_EQ(json::parse(svc_->handle("{not json"))["error"]["code"], -32700);
  EXPECT_EQ(json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":1,"method":"nope"})"))["error"]["code"], -32601);
  EXPECT_EQ(fail("no_such_tool")["code"], "not_found");
}

// ── Reflection ───────────────────────────────────────────────────────────────

TEST_F(McpTest, InAGameToolsActOnTheSceneThatRuns) {
  // A loading screen stays loaded, and its name sorts first.
  bdg::bison::key_t running{0U};
  with_context([&](genie::context& gs) {
    using bdg::bison::dynamic;
    using bdg::bison::key_t;
    for (const char* name : {"__loading", "menu"})
      gs.scene_manager->add(key_t{name}, dynamic::instantiate<genie::scene>(key_t{"genie"}, key_t{"Scene"}));
    gs.scene_manager->set_active(key_t{"menu"});
    gs.editor_manager->set_active_scene(key_t{0U}); // no editor chose one
    gs.begin_scene_frame();
    running = gs.scene_manager->active();
  });
  EXPECT_EQ(running, bdg::bison::key_t{"menu"});
  EXPECT_EQ(call("get_editor_state")["active_scene"], genie::mcp::key_name(running));
}

TEST_F(McpTest, DescribeClassUsesRealFieldNames) {
  json d = ok("describe_class", {{"class", "PoseComponent"}});
  std::set<std::string> fields;
  for (const auto& f : d["fields"])
    fields.insert(f["name"].get<std::string>());
  EXPECT_TRUE(fields.count("position"));
  EXPECT_TRUE(fields.count("rotation"));
  EXPECT_TRUE(fields.count("scale"));
  EXPECT_EQ(fail("describe_class", {{"class", "NoSuchClass"}})["code"], "not_found");
}

TEST_F(McpTest, ListClassesByKind) {
  json r = ok("list_classes", {{"kind", "component"}});
  bool found = false;
  for (const auto& c : r["classes"])
    found = found || c["class"] == "PoseComponent";
  EXPECT_TRUE(found);
}

// ── Editing and undo ─────────────────────────────────────────────────────────

TEST_F(McpTest, CreateObjectIsOneUndoStepAndRedoKeepsTheId) {
  ok("create_scene", {{"name", "Level"}, {"layers", {"Background", "Actors"}}});
  const size_t base = undo_depth();
  json o = ok("create_object",
              {{"name", "Pirate"},
               {"layer", "Actors"},
               {"components", kEnemyComponents},
               {"transform", {{"position", {10, 20}}, {"rotation_degrees", 90}}}});
  const auto id = o["id"].get<uint32_t>();
  EXPECT_EQ(undo_depth(), base + 1) << "one tool call must be one undo step";
  EXPECT_EQ(o["path"], "Actors/Pirate");

  json obj = ok("get_object", {{"object", id}});
  EXPECT_EQ(obj["components"]["PoseComponent"]["position"], json::array({10.0, 20.0, 0.0}));
  EXPECT_NEAR(obj["components"]["PoseComponent"]["rotation"].get<float>(), 1.5707964f, 1e-4);
  EXPECT_EQ(obj["components"]["SpriteComponent"]["width"], 32.0);

  json u = ok("undo");
  EXPECT_EQ(u["undone"][0], "AI: Create object");
  EXPECT_EQ(fail("get_object", {{"object", id}})["code"], "not_found");

  ok("redo");
  EXPECT_EQ(ok("get_object", {{"object", id}})["name"], "Pirate");
}

TEST_F(McpTest, DuplicateWithOffsetAndBatchAreOneUndoStep) {
  const size_t base = undo_depth();
  json r = ok("batch",
              {{"label", "10 enemies"},
               {"operations",
                {{{"tool", "create_scene"}, {"arguments", {{"name", "Pirates"}}}},
                 {{"tool", "create_object"},
                  {"arguments", {{"name", "Enemy"}, {"components", kEnemyComponents}, {"transform", {{"position", {100, 0}}}}}}},
                 {{"tool", "duplicate_object"},
                  {"arguments", {{"object", "$1.id"}, {"copies", 9}, {"offset", {50, 0}}, {"name_pattern", "Enemy {n}"}}}}}}});
  EXPECT_EQ(undo_depth(), base + 1);
  EXPECT_EQ(r["undo_label"], "AI: 10 enemies");

  json found = ok("find_objects", {{"name", "enemy"}});
  EXPECT_EQ(found["objects"].size(), 10u);
  json last = ok("get_object", {{"object", r["results"][2]["ids"][8]}});
  EXPECT_EQ(last["name"], "Enemy 9");
  EXPECT_EQ(last["components"]["PoseComponent"]["position"], json::array({550.0, 0.0, 0.0}));

  ok("undo");
  EXPECT_EQ(ok("get_editor_state")["scenes"].size(), 0u) << "the scene itself is part of the batch";
}

TEST_F(McpTest, FailedBatchRollsEverythingBack) {
  ok("create_scene", {{"name", "S"}});
  const size_t base = undo_depth();
  json e = fail("batch",
                {{"operations",
                  {{{"tool", "create_object"}, {"arguments", {{"name", "A"}}}},
                   {{"tool", "create_object"}, {"arguments", {{"name", "B"}, {"class", "NoSuchClass"}}}}}}});
  EXPECT_NE(e["message"].get<std::string>().find("operation 1"), std::string::npos);
  EXPECT_EQ(undo_depth(), base);
  EXPECT_EQ(ok("find_objects", {{"name", "A"}})["objects"].size(), 0u);
}

TEST_F(McpTest, SetFieldsValidatesAndUndoes) {
  ok("create_scene", {{"name", "S"}});
  json o = ok("create_object", {{"name", "X"}, {"components", kEnemyComponents}});
  const auto id = o["id"].get<uint32_t>();

  json bad = fail("set_fields", {{"object", id}, {"component", "SpriteComponent"}, {"fields", {{"widht", 5}}}});
  EXPECT_EQ(bad["code"], "unknown_field");
  EXPECT_NE(bad["hint"].get<std::string>().find("width"), std::string::npos);

  ok("set_fields", {{"object", id}, {"component", "SpriteComponent"}, {"fields", {{"width", 99}}}});
  EXPECT_EQ(ok("get_object", {{"object", id}})["components"]["SpriteComponent"]["width"], 99.0);
  ok("undo");
  EXPECT_EQ(ok("get_object", {{"object", id}})["components"]["SpriteComponent"]["width"], 32.0);
}

TEST_F(McpTest, NewObjectsAreDrawnInTheOrderTheyWereMade) {
  ok("create_scene", {{"name", "S"}});
  auto order = [&](const json& id) {
    return ok("get_object", {{"object", id}, {"include_hidden", true}})["fields"]["sibling_order"].get<int>();
  };
  const json a = ok("create_object", {{"name", "A"}})["id"];
  const json b = ok("create_object", {{"name", "B"}})["id"];
  EXPECT_EQ(order(a), 0);
  EXPECT_EQ(order(b), 1);
  const json c = ok("create_object", {{"name", "C"}, {"parent", a}})["id"];
  const json d = ok("create_object", {{"name", "D"}, {"parent", a}})["id"];
  EXPECT_EQ(order(c), 0) << "counted among its own siblings";
  EXPECT_EQ(order(d), 1);
  const json copies = ok("duplicate_object", {{"object", a}, {"copies", 2}})["ids"];
  EXPECT_EQ(order(copies[0]), 2);
  EXPECT_EQ(order(copies[1]), 3);

  // Prefab instances too, whatever order the prefab's object had.
  ok("create_prefab", {{"object", c}, {"prefab", "prefabs/c.prefab"}});
  EXPECT_EQ(order(ok("instantiate_prefab", {{"prefab", "prefabs/c.prefab"}, {"parent", a}})["id"]), 2);
  EXPECT_EQ(order(ok("instantiate_prefab", {{"prefab", "prefabs/c.prefab"}})["id"]), 4);
  for (int i = 0; i < 3; ++i)
    ok("undo");

  // An explicit order wins, and undo/redo keep the one given at first.
  ok("set_fields", {{"object", a}, {"fields", {{"sibling_order", 9}}}});
  ok("undo");
  ok("undo"); // the duplicates
  ok("undo"); // D
  ok("redo");
  EXPECT_EQ(order(d), 1);
  EXPECT_EQ(order(ok("create_object", {{"name", "E"}, {"fields", {{"sibling_order", 7}}}})["id"]), 7);
}

TEST_F(McpTest, NestedFieldsAreSetWholeOrByPath) {
  ok("create_scene", {{"name", "S"}});
  const json slot = {{"script", "scripts/ship.py"}, {"class_name", "Ship"}, {"enabled", true},
      {"params", {{"speed", 2.5}, {"title", "Hi"}, {"tint", {1, 0, 0, 1}}}}};
  const json id = ok("create_object", {{"name", "Ship"},
      {"components", json::array({json{{"class", "ScriptComponent"}, {"fields", {{"slots", json::array({slot})}}}}})}})["id"];
  auto slots = [&] { return ok("get_object", {{"object", id}})["components"]["ScriptComponent"]["slots"]; };
  auto set = [&](const char* path, json value) {
    return json{{"object", id}, {"component", "ScriptComponent"}, {"fields", {{path, std::move(value)}}}};
  };
  ASSERT_EQ(slots().size(), 1U);
  EXPECT_EQ(slots()[0]["params"]["tint"], json::array({1.0, 0.0, 0.0, 1.0}));
  with_context([&](genie::context& gs) {
    auto* obj = gs.scene_manager->find(bdg::bison::key_t{"S"})->find_object(bdg::bison::key_t{id.get<uint32_t>()});
    auto* sc = dynamic_cast<genie::script_component*>(obj->find_component(bdg::bison::key_t{"ScriptComponent"}));
    ASSERT_EQ(sc->slot_count(), 1) << "keyed as the engine keys them";
  });

  const size_t base = undo_depth();
  ok("set_fields", set("slots.0.params.speed", 4)); // an integer for a float
  EXPECT_EQ(undo_depth(), base + 1);
  EXPECT_TRUE(slots()[0]["params"]["speed"].is_number_float());
  EXPECT_EQ(slots()[0]["params"]["speed"], 4.0);
  EXPECT_EQ(slots()[0]["params"]["title"], "Hi") << "the rest stays";
  ok("undo");
  EXPECT_EQ(slots()[0]["params"]["speed"], 2.5);
  ok("set_fields", set("slots.0.params.lives", 3));
  EXPECT_EQ(slots()[0]["params"]["lives"], 3);
  ok("set_fields", set("slots.1.script", "scripts/trail.py")); // one past the end: appended
  EXPECT_EQ(slots().size(), 2U);

  EXPECT_EQ(fail("set_fields", set("slots.5.script", "x.py"))["code"], "out_of_range");
  EXPECT_EQ(fail("set_fields", set("slots.0.script.deeper", 1))["code"], "invalid_argument");
  EXPECT_EQ(fail("set_fields", set("slots", 5))["code"], "invalid_argument");
  EXPECT_EQ(fail("set_fields", set("slots.0.params.speed", nullptr))["code"], "invalid_argument");
  ok("set_fields", set("slots", json::array()));
  EXPECT_EQ(slots(), json::array());
}

TEST_F(McpTest, SelectorOptionsAndValueBindingsCanBeSet) {
  ok("create_scene", {{"name", "S"}});
  const json options = {{{"label", "Low"}, {"value", "0"}}, {{"label", "High"}, {"value", "1"}}};
  const json id = ok("create_object", {{"name", "Quality"},
      {"components", json::array({json{{"class", "UiSelectorComponent"},
          {"fields", {{"options", options}, {"value_binding", "{{settings:game.quality}}"}}}}})}})["id"];
  auto selector = [&] { return ok("get_object", {{"object", id}})["components"]["UiSelectorComponent"]; };
  EXPECT_EQ(selector()["options"], options);
  EXPECT_EQ(selector()["value_binding"], "{{settings:game.quality}}");
  auto set = [&](const char* field, json value) {
    return json{{"object", id}, {"component", "UiSelectorComponent"}, {"fields", {{field, std::move(value)}}}};
  };
  EXPECT_EQ(fail("set_fields", set("value_binding", "nonsense"))["code"], "invalid_argument");
  EXPECT_EQ(fail("set_fields", set("options_binding", "{{settings:x}}"))["code"], "invalid_argument");
  EXPECT_EQ(fail("set_fields", set("nothing_binding", "{{settings:x}}"))["code"], "unknown_field");
  ok("set_fields", set("value_binding", ""));
  EXPECT_FALSE(selector().contains("value_binding"));

  json described = ok("describe_class", {{"class", "UiSelectorComponent"}});
  for (const auto& f : described["fields"])
    if (f["name"] == "options")
      EXPECT_EQ(f["type"], "list");
}

TEST_F(McpTest, HiddenObjectsAreTold) {
  ok("create_scene", {{"name", "S"}});
  auto a = ok("create_object", {{"name", "A"}})["id"].get<uint32_t>();
  auto b = ok("create_object", {{"name", "B"}, {"parent", a}})["id"].get<uint32_t>();
  EXPECT_TRUE(ok("get_object", {{"object", b}})["visible_in_tree"].get<bool>());

  ok("set_fields", {{"object", a}, {"fields", {{"visible", false}}}});
  EXPECT_FALSE(ok("get_object", {{"object", a}})["visible"].get<bool>());
  json child = ok("get_object", {{"object", b}});
  EXPECT_TRUE(child["visible"].get<bool>());
  EXPECT_FALSE(child["visible_in_tree"].get<bool>()) << "its parent is hidden";

  json node = ok("get_scene_hierarchy", {{"root", a}})["root"];
  EXPECT_EQ(node["visible"], false);
  EXPECT_FALSE(node["children"][0].contains("visible")) << "said of hidden objects only";
}

TEST_F(McpTest, ReparentAndDeleteHonourTheTree) {
  ok("create_scene", {{"name", "S"}});
  auto a = ok("create_object", {{"name", "A"}})["id"].get<uint32_t>();
  auto b = ok("create_object", {{"name", "B"}, {"parent", a}})["id"].get<uint32_t>();
  EXPECT_EQ(fail("reparent_object", {{"object", a}, {"new_parent", b}})["code"], "invalid_argument");
  json del = ok("delete_objects", {{"objects", {a, b}}});
  EXPECT_EQ(del["removed"].size(), 1u) << "the child goes with its listed ancestor";
  ok("undo");
  EXPECT_EQ(ok("find_objects", {{"name", "B"}})["objects"][0]["path"], "Layer/A/B");
}

TEST_F(McpTest, StaleRevisionAndPlayModeAreRefused) {
  ok("create_scene", {{"name", "S"}});
  const auto rev = ok("get_editor_state")["revision"].get<uint64_t>();
  ok("create_object", {{"name", "A"}});
  EXPECT_EQ(fail("create_object", {{"name", "B"}, {"expected_revision", rev}})["code"], "stale_state");

  ok("set_play_state", {{"state", "play"}});
  EXPECT_EQ(fail("create_object", {{"name", "C"}})["code"], "wrong_state");
  ok("set_play_state", {{"state", "stop"}});
  ok("create_object", {{"name", "C"}});
}

TEST_F(McpTest, ASpritesImageIsAFieldOfItsMesh) {
  // spec/42_sprite_surface: no material, the mesh shows the atlas image.
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object", {{"name", "Ship"},
      {"components", json::array({json{{"class", "SpriteComponent"},
          {"fields", {{"width", 16.0}, {"height", 16.0}, {"image", "demo.atlas#ship"}, {"emissive", 0.5}}}}})}})["id"]
                .get<uint32_t>();
  json mesh = ok("get_object", {{"object", id}, {"include_hidden", true}})["components"]["SpriteComponent"];
  EXPECT_EQ(mesh["image"], "demo.atlas#ship");
  EXPECT_NEAR(mesh["emissive"].get<float>(), 0.5f, 1e-6);
}

// ── Prefabs (spec/24_prefabs) ────────────────────────────────────────────────

TEST_F(McpTest, PrefabToolsCreateInstantiateApplyAndUndo) {
  ok("create_scene", {{"name", "S"}});
  auto enemy = ok("create_object", {{"name", "Enemy"}, {"components", kEnemyComponents}})["id"].get<uint32_t>();
  auto gun = ok("create_object", {{"name", "Gun"}, {"parent", enemy}, {"components", kEnemyComponents}})["id"].get<uint32_t>();
  ok("create_prefab", {{"object", enemy}, {"prefab", "prefabs/enemy.prefab"}});
  EXPECT_EQ(fail("create_prefab", {{"object", enemy}, {"prefab", "prefabs/enemy.prefab"}})["code"], "invalid_argument")
      << "exists, no overwrite";

  const size_t base = undo_depth();
  json inst = ok("instantiate_prefab", {{"prefab", "prefabs/enemy.prefab"}, {"name", "E2"}, {"position", {5, 6}}});
  EXPECT_EQ(undo_depth(), base + 1);
  const auto e2 = inst["id"].get<uint32_t>();
  json info = ok("get_object", {{"object", e2}})["prefab"];
  EXPECT_EQ(info["prefab"], "prefabs/enemy.prefab");
  EXPECT_FALSE(info["locked"].get<bool>());
  EXPECT_TRUE(ok("get_object", {{"object", gun}})["prefab"]["locked"].get<bool>());

  // A prefab node cannot be deleted or moved; an override applies to the file.
  EXPECT_EQ(fail("delete_objects", {{"objects", {gun}}})["code"], "wrong_state");
  ok("set_fields", {{"object", gun}, {"component", "SpriteComponent"}, {"fields", {{"width", 99.0}}}});
  EXPECT_EQ(ok("get_object", {{"object", enemy}})["prefab"]["overrides"].size(), 1U);
  json applied = ok("apply_prefab_overrides", {{"object", enemy}});
  EXPECT_EQ(applied["applied"], 1);
  bool e2_updated = false;
  with_context([&](genie::context& gs) {
    auto sc = gs.scene_manager->find(bdg::bison::key_t{"S"});
    auto* e2_obj = sc->find_object(bdg::bison::key_t{static_cast<bdg::bison::hash_t>(e2)});
    ASSERT_NE(e2_obj, nullptr);
    auto* ch = e2_obj->findField<bdg::bison::dynamic_ptr>(bdg::bison::key_t{"children"});
    (*ch)->forEachChild<genie::object>([&](bdg::bison::key_t, genie::object& c) {
      e2_updated = c.find_component(bdg::bison::key_t{"SpriteComponent"})->get_as<float>(bdg::bison::key_t{"width"}) == 99.0f;
    });
  });
  EXPECT_TRUE(e2_updated) << "the other instance follows the applied prefab";

  ok("undo"); // apply
  EXPECT_EQ(ok("get_object", {{"object", enemy}})["prefab"]["overrides"].size(), 1U) << "the mark is back";
  ok("revert_prefab_overrides", {{"object", gun}, {"component", "SpriteComponent"}, {"field", "width"}});
  EXPECT_EQ(ok("get_object", {{"object", enemy}})["prefab"]["overrides"].size(), 0U);

  EXPECT_EQ(fail("unpack_prefab", {{"object", gun}})["code"], "invalid_argument") << "not an instance root";
  ok("unpack_prefab", {{"object", e2}});
  EXPECT_TRUE(ok("get_object", {{"object", e2}})["prefab"].is_null());
}

}  // namespace

// ── Tilemaps (spec/30_tilemaps step 16) ──────────────────────────────────────

namespace {

void write_mcp_tileset(genie::context& gs) {
  std::filesystem::create_directories(gs.resource_dir / "tilesets");
  bdg::genie::test::write_baked_tileset(gs.resource_dir / "tilesets/m.tileset", R"({"atlas": "textures/m.atlas",
    "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"},
               {"id": 3, "name": "crate", "kind": "Stamp", "size": [2, 2], "variants": [[3, 0, 4, 5]]},
               {"id": 4, "name": "house", "kind": "Building", "box": [3, 2, 2], "variants": [[6]]}],
    "tiles": [{"id": 1, "image": "g", "group": 1}, {"id": 2, "image": "w", "group": 2},
              {"id": 3, "image": "c", "group": 3, "stamp_cell": [0, 0]}, {"id": 4, "image": "c", "group": 3, "stamp_cell": [0, 1]},
              {"id": 5, "image": "c", "group": 3, "stamp_cell": [1, 1]},
              {"id": 6, "image": "house", "group": 4}]})");
}

} // namespace

TEST_F(McpTest, PaintTilesIsOneUndoStep) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  size_t depth = undo_depth();
  json r = ok("paint_tiles", {{"object", id}, {"group", 1}, {"rect", {0, 0, 2, 1}}});
  EXPECT_EQ(r["changed"], 6);
  EXPECT_EQ(undo_depth(), depth + 1);
  int32_t tile = -1;
  with_context([&](genie::context& gs) {
    auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
    auto* map = dynamic_cast<genie::tilemap_component*>(obj->find_component(bdg::bison::key_t{"TilemapComponent"}));
    tile = map->get_tile({2, 1});
  });
  EXPECT_EQ(tile, 1);
  ok("undo");
  with_context([&](genie::context& gs) {
    auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
    auto* map = dynamic_cast<genie::tilemap_component*>(obj->find_component(bdg::bison::key_t{"TilemapComponent"}));
    tile = map->get_tile({2, 1});
  });
  EXPECT_EQ(tile, 0);
}

TEST_F(McpTest, PaintTilesTakesATileByItsName) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  const json asset = ok("get_asset", {{"path", "tilesets/m.tileset"}, {"class", "TilesetAsset"}});
  ASSERT_EQ(asset["tiles"].size(), 6U);
  EXPECT_EQ(asset["tiles"][1], (json{{"id", 2}, {"name", "w"}, {"group", 2}}));
  EXPECT_EQ(asset["groups"][2]["size"], json({2, 2}));
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  const json cells = json::array({json::array({1, 1})});
  EXPECT_EQ(ok("paint_tiles", {{"object", id}, {"tile", "w"}, {"cells", cells}})["changed"], 1);
  int32_t tile = -1;
  with_context([&](genie::context& gs) {
    auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
    auto* map = dynamic_cast<genie::tilemap_component*>(obj->find_component(bdg::bison::key_t{"TilemapComponent"}));
    tile = map->get_tile({1, 1});
  });
  EXPECT_EQ(tile, 2);
  EXPECT_EQ(fail("paint_tiles", {{"object", id}, {"tile", "nope"}, {"cells", cells}})["code"], "not_found");
  EXPECT_EQ(fail("paint_tiles", {{"object", id}, {"tile", "c"}, {"cells", cells}})["code"], "invalid_argument")
      << "three tiles show that image";
}

TEST_F(McpTest, BuildingsArePlacedListedAndRemoved) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  const json asset = ok("get_asset", {{"path", "tilesets/m.tileset"}, {"class", "TilesetAsset"}});
  EXPECT_EQ(asset["groups"][3]["kind"], "building");
  EXPECT_EQ(asset["groups"][3]["box"], json({3, 2, 2}));
  EXPECT_EQ(asset["groups"][3]["pictures"], json::object()) << "nobody drew it";
  ok("create_scene", {{"name", "S"}});
  const auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  const size_t depth = undo_depth();
  const json placed = ok("place_buildings", {{"object", id},
      {"buildings", json::array({json{{"name", "house"}, {"x", 0}, {"y", 0}},
                        json{{"name", "house"}, {"x", 2}, {"y", 1}},
                        json{{"name", "house"}, {"x", 5}, {"y", 0}, {"facing", "East"}}})}});
  EXPECT_EQ(undo_depth(), depth + 1);
  ASSERT_EQ(placed["placed"].size(), 2U) << placed.dump();
  EXPECT_EQ(placed["placed"][1]["size"], json({2, 3, 2}));
  ASSERT_EQ(placed["refused"].size(), 1U);
  EXPECT_EQ(placed["refused"][0]["blocked_by"]["x"], 0);

  EXPECT_EQ(ok("get_tilemap", {{"object", id}})["buildings"], (json{{"house", 2}}));
  const json near = ok("get_tilemap_cells", {{"object", id}, {"rect", {6, 2, 9, 9}}});
  EXPECT_EQ(near["buildings"],
      json::array({json{{"name", "house"}, {"x", 5}, {"y", 0}, {"level", 0}, {"facing", "East"}, {"size", {2, 3, 2}}}}));

  // Blocks and walls stay out of it.
  const json blocks = ok("paint_blocks", {{"object", id}, {"rect", {2, 0, 3, 0}}});
  EXPECT_EQ(blocks["changed"], 1);
  EXPECT_EQ(blocks["inside_buildings"], 1);
  EXPECT_EQ(ok("paint_tiles", {{"object", id}, {"tile", "w"}, {"face", "south"}, {"rect", {0, 0, 0, 0}}})["changed"], 0);
  EXPECT_EQ(ok("paint_tiles", {{"object", id}, {"tile", "w"}, {"rect", {0, 0, 0, 0}}})["changed"], 1) << "its ground";

  const json removed = ok("remove_buildings", {{"object", id}, {"cells", json::array({json::array({1, 1})})}});
  ASSERT_EQ(removed["removed"].size(), 1U);
  EXPECT_EQ(removed["removed"][0]["x"], 0);
  EXPECT_EQ(ok("get_tilemap", {{"object", id}})["buildings"], (json{{"house", 1}}));
  ok("undo");
  EXPECT_EQ(ok("get_tilemap", {{"object", id}})["buildings"], (json{{"house", 2}}));

  const json one = json::array({json{{"name", "barn"}, {"x", 0}, {"y", 9}}});
  EXPECT_EQ(fail("place_buildings", {{"object", id}, {"buildings", one}})["code"], "not_found");
  EXPECT_EQ(fail("remove_buildings", {{"object", id}})["code"], "invalid_argument");
  EXPECT_EQ(fail("paint_tiles", {{"object", id}, {"group", 4}, {"rect", {9, 9, 9, 9}}})["code"], "invalid_argument");
  const json guides = ok("export_building_guides", {{"tileset", "tilesets/m.tileset"}});
  EXPECT_EQ(guides["files"].size(), 4U) << "no isometric ones without an isometric_width";
}

TEST_F(McpTest, PaintBlocksFillsRecolorsAndErasesInOneUndoStepEach) {
  ok("create_scene", {{"name", "S"}});
  // No tileset: blocks need none.
  const auto id = ok("create_object",
      {{"name", "Map"}, {"components", json::array({json{{"class", "TilemapComponent"}}})}})["id"]
                      .get<uint32_t>();
  const auto block = [&](genie::tile_coord c, int32_t level) {
    genie::block_ref out;
    with_context([&](genie::context& gs) {
      auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
      out = obj->component_as<genie::tilemap_component>()->block_at(c, level);
    });
    return out;
  };
  const size_t depth = undo_depth();
  EXPECT_EQ(ok("paint_blocks",
                {{"object", id}, {"shape", "stairs"}, {"turns", 1}, {"color", 5}, {"height", 2}, {"rect", {0, 0, 2, 1}}})
                ["changed"],
      6);
  EXPECT_EQ(undo_depth(), depth + 1);
  EXPECT_EQ(block({2, 1}, 1), (genie::block_ref{*genie::parse_block_shape("stairs"), 1, false, {}, 5}));
  EXPECT_EQ(ok("paint_blocks", {{"object", id}, {"recolor", true}, {"color", 7}, {"rect", {2, 0, 5, 0}}})["changed"], 1);
  EXPECT_EQ(block({2, 0}, 0).color, 7);
  EXPECT_EQ(block({2, 0}, 0).turns, 1);
  ok("paint_blocks", {{"object", id}, {"erase", true}, {"level", 1}, {"rect", {0, 0, 2, 1}}});
  EXPECT_TRUE(block({0, 0}, 1).thin());
  EXPECT_FALSE(block({0, 0}, 0).thin());
  ok("paint_blocks", {{"object", id}, {"shape", "thin_wall"}, {"sides", {"south", "east"}}, {"cells", {{9, 9}}}});
  EXPECT_EQ(block({9, 9}, 0).shape,
      genie::block_side_bit(genie::tile_face::south) | genie::block_side_bit(genie::tile_face::east));
  for (int i = 0; i < 4; ++i)
    ok("undo");
  EXPECT_EQ(undo_depth(), depth);
  EXPECT_EQ(block({0, 0}, 0), genie::block_ref{});

  const json one = json::array({json::array({0, 0})});
  EXPECT_EQ(fail("paint_blocks", {{"object", id}, {"shape", "teapot"}, {"cells", one}})["code"], "invalid_argument");
  EXPECT_EQ(fail("paint_blocks", {{"object", id}, {"color", 64}, {"cells", one}})["code"], "invalid_argument");
  EXPECT_EQ(fail("paint_blocks", {{"object", id}, {"shape", "thin_wall"}, {"sides", {"up"}}, {"cells", one}})["code"],
      "invalid_argument");
  EXPECT_EQ(fail("paint_blocks", {{"object", id}, {"height", 0}, {"cells", one}})["code"], "invalid_argument");
}

namespace {

class McpBlocksTest : public McpTest {
 protected:
  /// @brief A map of two cubes of color 3 side by side at (0, 0) with a third on
  ///        the west one, and a ramp of color 5 at (4, 0).
  uint32_t block_out() {
    with_context([](genie::context& gs) { write_mcp_tileset(gs); });
    ok("create_scene", {{"name", "S"}});
    const uint32_t id = create_map("tilesets/m.tileset");
    ok("paint_blocks", {{"object", id}, {"color", 3}, {"rect", {0, 0, 1, 0}}});
    ok("paint_blocks", {{"object", id}, {"color", 3}, {"level", 1}, {"rect", {0, 0, 0, 0}}});
    ok("paint_blocks", {{"object", id}, {"color", 5}, {"shape", "ramp"}, {"rect", {4, 0, 4, 0}}});
    return id;
  }

  uint32_t create_map(const char* tileset) {
    return ok("create_object",
        {{"name", "Map"},
            {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", tileset}}}}})}})["id"]
        .get<uint32_t>();
  }
};

} // namespace

TEST_F(McpBlocksTest, TilemapQueriesDescribeBlocksAndTiles) {
  const auto id = block_out();
  ok("paint_tiles", {{"object", id}, {"tile", "w"}, {"rect", {0, 5, 2, 6}}});
  const size_t depth = undo_depth();

  const json map = ok("get_tilemap", {{"object", id}});
  EXPECT_EQ(map["tileset"], "tilesets/m.tileset");
  EXPECT_TRUE(map["takes_blocks"].get<bool>());
  ASSERT_EQ(map["levels"].size(), 2U);
  EXPECT_EQ(map["levels"][0]["bounds"], json({0, 0, 4, 6}));
  EXPECT_EQ(map["levels"][0]["shapes"], (json{{"cube", 2}, {"ramp", 1}}));
  EXPECT_EQ(map["levels"][0]["floor_tiles"], 6);
  EXPECT_EQ(map["levels"][1]["blocks"], 1);
  EXPECT_EQ(map["levels"][1]["unpainted_faces"], 5);
  EXPECT_EQ(map["block_colors"][2]["blocks"], 3);
  EXPECT_EQ(map["block_colors"][2]["hex"].get<std::string>().size(), 7U);
  for (const auto& [color, name] : std::map<int, const char*>{
           {1, "white"}, {3, "gray"}, {5, "green"}, {10, "brown"}, {11, "red"}, {12, "orange"}, {15, "blue"}, {16, "purple"}})
    EXPECT_EQ(map["block_colors"][color - 1]["name"], name) << color;

  const json cells = ok("get_tilemap_cells", {{"object", id}});
  EXPECT_EQ(cells["total"], 5) << cells.dump();
  // The west cube is covered by its neighbour and the cube above.
  const json& west = cells["cells"][0];
  EXPECT_EQ(west["rect"], json({0, 0, 0, 0}));
  EXPECT_EQ(west["covered"], json({"top", "east"}));
  EXPECT_EQ(west["tiles"]["south"], 0);
  // Equal cells are one rectangle, tiles have names.
  const json floor = ok("get_tilemap_cells", {{"object", id}, {"rect", {0, 4, 9, 9}}});
  ASSERT_EQ(floor["cells"].size(), 1U);
  EXPECT_EQ(floor["cells"][0], (json{{"rect", {0, 5, 2, 6}}, {"level", 0}, {"floor", 2}}));
  EXPECT_EQ(floor["tile_names"]["2"]["name"], "w");

  EXPECT_EQ(ok("get_tilemap_cells", {{"object", id}, {"color", 5}})["cells"][0]["shape"], "ramp");
  EXPECT_EQ(ok("get_tilemap_cells", {{"object", id}, {"shape", "cube"}, {"level", 1}})["total"], 1);
  const json page = ok("get_tilemap_cells", {{"object", id}, {"limit", 2}});
  EXPECT_EQ(page["cells"].size(), 2U);
  EXPECT_EQ(page["next_offset"], 2);
  const json last = ok("get_tilemap_cells", {{"object", id}, {"limit", 2}, {"offset", 4}});
  EXPECT_EQ(last["cells"].size(), 1U);
  EXPECT_FALSE(last.contains("next_offset"));
  EXPECT_EQ(undo_depth(), depth) << "reading is no edit";

  EXPECT_EQ(fail("get_tilemap_cells", {{"object", id}, {"height", 2}})["code"], "invalid_argument");
  EXPECT_EQ(fail("get_tilemap_cells", {{"object", id}, {"shape", "teapot"}})["code"], "invalid_argument");
  EXPECT_EQ(fail("get_tilemap", {{"object", id}, {"page", "walk"}})["code"], "not_found");
}

TEST_F(McpBlocksTest, PaintBlockFacesPaintsTheVisibleSidesOfBlocksByColor) {
  const auto id = block_out();
  const auto tile = [&](genie::tile_coord c, genie::face_ref at) {
    int32_t out = 0;
    with_context([&](genie::context& gs) {
      auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
      out = obj->component_as<genie::tilemap_component>()->get_tile(c, std::nullopt, at);
    });
    return out;
  };
  using genie::tile_face;
  const size_t depth = undo_depth();
  json r = ok("paint_block_faces", {{"object", id}, {"color", 3}, {"faces", {"sides"}}, {"tile", "w"}});
  EXPECT_EQ(r["faces"], 10) << "the two sides between the cubes are hidden";
  EXPECT_EQ(r["changed"], 10);
  EXPECT_EQ(undo_depth(), depth + 1);
  EXPECT_EQ(tile({0, 0}, {tile_face::south, 1}), 2);
  EXPECT_EQ(tile({0, 0}, {tile_face::east, 0}), 0);
  EXPECT_EQ(tile({4, 0}, {tile_face::west, 0}), 0) << "another color";

  // A terrain on the rest, ramp included; the painted sides stay.
  r = ok("paint_block_faces", {{"object", id}, {"group", 1}, {"unpainted", true}});
  EXPECT_EQ(tile({0, 0}, {tile_face::floor, 2}), 1);
  EXPECT_EQ(tile({0, 0}, {tile_face::floor, 1}), 0) << "a cube stands there";
  EXPECT_EQ(tile({1, 0}, {tile_face::floor, 1}), 1);
  EXPECT_EQ(tile({4, 0}, {tile_face::ramp_north, 0}), 1);
  EXPECT_EQ(tile({0, 0}, {tile_face::south, 0}), 2);
  EXPECT_EQ(ok("get_tilemap_cells", {{"object", id}, {"unpainted", true}})["total"], 0);

  // Erasing the tiles keeps every block, the ramp too.
  ok("paint_block_faces", {{"object", id}, {"erase", true}});
  EXPECT_EQ(tile({0, 0}, {tile_face::south, 0}), 0);
  EXPECT_EQ(ok("get_tilemap_cells", {{"object", id}, {"shape", "ramp"}})["cells"][0]["tiles"]["top"], 0);
  EXPECT_EQ(ok("get_tilemap", {{"object", id}})["levels"][0]["blocks"], 3);
  for (int i = 0; i < 3; ++i)
    ok("undo");
  EXPECT_EQ(undo_depth(), depth);
  EXPECT_EQ(tile({0, 0}, {tile_face::south, 1}), 0);
  EXPECT_EQ(ok("get_tilemap", {{"object", id}})["levels"][0]["shapes"]["ramp"], 1);

  EXPECT_EQ(fail("paint_block_faces", {{"object", id}})["code"], "invalid_argument");
  EXPECT_EQ(fail("paint_block_faces", {{"object", id}, {"tile", 1}, {"group", 1}})["code"], "invalid_argument");
  EXPECT_EQ(fail("paint_block_faces", {{"object", id}, {"group", 3}})["code"], "invalid_argument") << "a stamp";
  EXPECT_EQ(fail("paint_block_faces", {{"object", id}, {"tile", 1}, {"faces", {"bottom"}}})["code"], "invalid_argument");
}

TEST_F(McpBlocksTest, PaintBlockFacesKeepsARampThatStandsOnABlock) {
  const auto id = block_out();
  ok("paint_blocks", {{"object", id}, {"color", 6}, {"shape", "ramp"}, {"level", 1}, {"rect", {1, 0, 1, 0}}});
  ok("paint_block_faces", {{"object", id}, {"level", 0}, {"faces", {"top"}}, {"covered", true}, {"tile", 1}});
  EXPECT_EQ(ok("get_tilemap_cells", {{"object", id}, {"level", 1}, {"shape", "ramp"}})["total"], 1);
}

TEST_F(McpBlocksTest, PaintBlockFacesJoinsTerrainOnEverySide) {
  with_context([](genie::context& gs) {
    std::filesystem::create_directories(gs.resource_dir / "tilesets");
    // Corners: top left, top right, bottom right, bottom left; 3 is grass left of water.
    bdg::genie::test::write_baked_tileset(gs.resource_dir / "tilesets/t.tileset", R"({"atlas": "textures/m.atlas",
      "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"}],
      "tiles": [{"id": 1, "image": "g", "group": 1}, {"id": 2, "image": "w", "group": 2},
                {"id": 3, "image": "gw", "corners": [1, 2, 2, 1]}, {"id": 4, "image": "wg", "corners": [2, 1, 1, 2]}]})");
  });
  ok("create_scene", {{"name", "S"}});
  const auto id = create_map("tilesets/t.tileset");
  ok("paint_blocks", {{"object", id}, {"color", 3}, {"rect", {0, 0, 5, 0}}});
  ok("paint_block_faces", {{"object", id}, {"group", 1}, {"faces", {"south", "north", "top"}}});
  ok("paint_block_faces", {{"object", id}, {"group", 2}, {"faces", {"south", "north", "top"}}, {"rect", {3, 0, 5, 0}}});
  const auto at = [&](int x) {
    return ok("get_tilemap_cells", {{"object", id}, {"rect", {x, 0, x, 0}}})["cells"][0]["tiles"];
  };
  EXPECT_EQ(at(1)["south"], 1);
  EXPECT_EQ(at(2)["south"], 3);
  EXPECT_EQ(at(3)["south"], 2);
  EXPECT_EQ(at(2)["top"], 3);
  EXPECT_EQ(at(2)["north"], 4) << "from behind, the water is on the left";
}

TEST_F(McpTest, BlockShapesAreListedWithTheSidesTheyShow) {
  const json shapes = ok("list_block_shapes")["shapes"];
  EXPECT_EQ(shapes.size(), genie::block_shape_catalogue().size() + 1);
  const auto sides = [&](const std::string& name) -> json {
    for (const json& s : shapes)
      if (s["name"] == name)
        return s["sides"];
    return nullptr;
  };
  EXPECT_EQ(sides("cube"), json({"top", "south", "west", "north", "east"}));
  EXPECT_EQ(sides("wedge"), json({"top", "west", "north", "east"})) << "its south edge is the ground";
  EXPECT_EQ(fail("export_block_guides", {{"size", 4}})["code"], "invalid_argument");
}

TEST_F(McpTest, GetObjectTellsWhetherAPanelIsOpen) {
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Menu"},
       {"components", json::array({json{{"class", "UiRectComponent"}}, json{{"class", "UiPanelComponent"}}})}})["id"]
                .get<uint32_t>();
  EXPECT_EQ(ok("get_object", {{"object", id}})["panel_open"], false);
  with_context([&](genie::context& gs) {
    auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
    // As the UI does.
    dynamic_cast<genie::ui_panel_component*>(obj->find_component(bdg::bison::key_t{"UiPanelComponent"}))->set_open(true);
  });
  EXPECT_EQ(ok("get_object", {{"object", id}})["panel_open"], true);
  auto plain = ok("create_object", {{"name", "Plain"}})["id"].get<uint32_t>();
  EXPECT_FALSE(ok("get_object", {{"object", plain}}).contains("panel_open"));
}

TEST_F(McpTest, PaintTilesWithDepthPaintsFacingFacesByColumnAndLevel) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"},
                          {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  auto face = [&](bdg::genie::tile_coord c, int32_t level) {
    int32_t tile = 0;
    with_context([&](genie::context& gs) {
      auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
      auto* map = dynamic_cast<genie::tilemap_component*>(obj->find_component(bdg::bison::key_t{"TilemapComponent"}));
      tile = map->get_tile(c, std::nullopt, {genie::tile_face::south, level});
    });
    return tile;
  };
  const size_t depth = undo_depth();
  json r = ok("paint_tiles", {{"object", id}, {"tile", 2}, {"depth", 3}, {"rect", {0, 0, 1, 1}}});
  EXPECT_EQ(r["changed"], 4);
  EXPECT_EQ(undo_depth(), depth + 1);
  EXPECT_EQ(face({1, 3}, 1), 2);
  ok("undo");
  EXPECT_EQ(face({1, 3}, 1), 0);
}

TEST_F(McpTest, PaintTilesRejectsWallsOnASubdividedMap) {
  // Walls need the scene cell (spec/57_one_tilemap_model/DESIGN.md 3.1).
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"},
                          {"fields", {{"tileset", "tilesets/m.tileset"}, {"cell_divisions", 2}}}}})}})
                ["id"]
                    .get<uint32_t>();
  const json err = fail("paint_tiles", {{"object", id}, {"tile", 2}, {"face", "south"}, {"rect", {0, 0, 1, 1}}});
  EXPECT_EQ(err["code"], "wrong_state");
  ok("paint_tiles", {{"object", id}, {"tile", 2}, {"rect", {0, 0, 1, 1}}}); // floors are fine
}

TEST_F(McpTest, PaintTilesRejectsUnknownGroup) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  EXPECT_EQ(fail("paint_tiles", {{"object", id}, {"group", 99}, {"rect", {0, 0, 1, 1}}})["code"], "not_found");
  EXPECT_EQ(fail("paint_tiles", {{"object", id}, {"group", 1}})["code"], "invalid_argument");
}

TEST_F(McpTest, PaintTilesPaintsAPageWithoutShowingIt) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object",
      {{"name", "Map"},
       {"components", json::array({json{{"class", "TilemapComponent"}, {"fields", {{"tileset", "tilesets/m.tileset"}}}}})}})
                ["id"]
                    .get<uint32_t>();
  auto map = [&](genie::context& gs) {
    auto* obj = genie::resolve_object(gs, genie::object_ref{bdg::bison::key_t{"S"}, bdg::bison::key_t{id}});
    return dynamic_cast<genie::tilemap_component*>(obj->find_component(bdg::bison::key_t{"TilemapComponent"}));
  };
  json args = {{"object", id}, {"tile", 2}, {"rect", {0, 0, 0, 0}}, {"page", "walk"}};
  EXPECT_EQ(fail("paint_tiles", args)["code"], "not_found");
  with_context([&](genie::context& gs) { map(gs)->add_page("walk"); });
  ok("paint_tiles", args);
  with_context([&](genie::context& gs) {
    EXPECT_EQ(map(gs)->page(), "");
    EXPECT_EQ(map(gs)->get_tile({0, 0}), 0);
    EXPECT_EQ(map(gs)->get_tile({0, 0}, "walk"), 2);
  });
  ok("undo");
  with_context([&](genie::context& gs) { EXPECT_EQ(map(gs)->get_tile({0, 0}, "walk"), 0); });
}

// ── Undo history (spec/29_undo_history section 7) ────────────────────────────

TEST_F(McpTest, UndoHistoryReportsEntriesSavePointsAndPosition) {
  ok("create_scene", {{"name", "S"}});
  ok("create_object", {{"name", "A"}});
  ok("save_scene", {{"scene", "S"}, {"path", "scenes/s.scene"}});
  ok("create_object", {{"name", "B"}});
  ok("undo");
  json h = ok("get_undo_history");
  EXPECT_EQ(h["position"], 2);
  EXPECT_EQ(h["total"], 3);
  ASSERT_EQ(h["entries"].size(), 3u);
  // One change and no explicit label: the entry is named by that change.
  EXPECT_EQ(h["entries"][0]["label"], "AI: Create scene \"S\"");
  EXPECT_EQ(h["entries"][0]["kind"], "create");
  EXPECT_EQ(h["entries"][1]["applied"], true);
  EXPECT_EQ(h["entries"][2]["applied"], false);
  ASSERT_EQ(h["save_points"].size(), 1u);
  EXPECT_EQ(h["save_points"][0]["path"], "scenes/s.scene");
  EXPECT_EQ(h["save_points"][0]["position"], 2);
  EXPECT_TRUE(h.contains("serial"));
  EXPECT_FALSE(h["entries"][1].contains("children"));
  EXPECT_EQ(ok("get_undo_history", {{"include_children", true}})["entries"][1]["children"][0], "Create \"A\"");
}

TEST_F(McpTest, SingleChangeCallsAreLabelledByTheChangeUnlessLabelled) {
  ok("create_scene", {{"name", "S"}});
  auto id = ok("create_object", {{"name", "Torch"}, {"components", kEnemyComponents}})["id"];
  json r = ok("set_transform", {{"object", id}, {"position", {120, 48}}});
  EXPECT_EQ(r["undo_label"], "AI: Move \"Torch\" to (120, 48)");
  r = ok("set_transform", {{"object", id}, {"position", {1, 2}}, {"label", "Nudge"}});
  EXPECT_EQ(r["undo_label"], "AI: Nudge");
}

TEST_F(McpTest, SaveSceneIsRefusedDuringPlayMode) {
  ok("create_scene", {{"name", "S"}});
  ok("set_play_state", {{"state", "play"}});
  fail("save_scene", {{"scene", "S"}, {"path", "scenes/s.scene"}});
  ok("set_play_state", {{"state", "stop"}});
  ok("save_scene", {{"scene", "S"}, {"path", "scenes/s.scene"}});
}

TEST_F(McpTest, SaveSceneReturnsItsSavePoint) {
  ok("create_scene", {{"name", "S"}});
  json r = ok("save_scene", {{"scene", "S"}, {"path", "scenes/s.scene"}});
  EXPECT_EQ(r["save_point"]["path"], "scenes/s.scene");
  EXPECT_EQ(r["save_point"]["position"], 1);
}

TEST_F(McpTest, JumpToHistoryByPositionAndBySavePoint) {
  ok("create_scene", {{"name", "S"}});
  ok("create_object", {{"name", "A"}});
  ok("save_scene", {{"scene", "S"}, {"path", "scenes/s.scene"}});
  ok("create_object", {{"name", "B"}});
  json r = ok("jump_to_history", {{"position", 1}});
  EXPECT_EQ(r["position"], 1);
  EXPECT_EQ(ok("find_objects", {{"name", "A"}})["objects"].size(), 0u);
  r = ok("jump_to_history", {{"save_point", {{"path", "scenes/s.scene"}}}});
  EXPECT_EQ(r["position"], 2);
  EXPECT_EQ(r["saved"], true);
  EXPECT_EQ(ok("find_objects", {{"name", "A"}})["objects"].size(), 1u);
  EXPECT_EQ(ok("find_objects", {{"name", "B"}})["objects"].size(), 0u);
}

TEST_F(McpTest, JumpToHistoryErrors) {
  ok("create_scene", {{"name", "S"}});
  const auto serial = ok("get_undo_history")["serial"].get<uint64_t>();
  EXPECT_EQ(fail("jump_to_history", {{"position", 5}})["code"], "invalid_argument");
  EXPECT_EQ(fail("jump_to_history", {{"save_point", {{"path", "nope.scene"}}}})["code"], "not_found");
  ok("create_object", {{"name", "A"}});
  EXPECT_EQ(fail("jump_to_history", {{"position", 0}, {"serial", serial}})["code"], "conflict");
  json e = fail("batch", {{"operations", {{{"tool", "jump_to_history"}, {"arguments", {{"position", 0}}}}}}});
  EXPECT_NE(e["message"].get<std::string>().find("cannot run inside a batch"), std::string::npos);
}

TEST_F(McpTest, CollapseHistoryDiscardsOlderEntries) {
  ok("create_scene", {{"name", "S"}});
  ok("create_object", {{"name", "A"}});
  ok("create_object", {{"name", "B"}});
  EXPECT_EQ(fail("collapse_history", {{"before_index", 4}})["code"], "invalid_argument");
  json r = ok("collapse_history", {{"before_index", 2}});
  EXPECT_EQ(r["discarded"], 2);
  EXPECT_EQ(r["position"], 1);
  json h = ok("get_undo_history");
  ASSERT_EQ(h["entries"].size(), 1u);
  EXPECT_EQ(h["entries"][0]["label"], "AI: Create \"B\"");
  EXPECT_EQ(ok("find_objects", {{"name", "A"}})["objects"].size(), 1u) << "the scene does not change";
}

// ── Layer order, on-demand assets, screenshots ───────────────────────────────

TEST_F(McpTest, CreateSceneKeepsLayersBackToFront) {
  const json names = json::array({"World", "Ground", "Zulu", "Alpha", "Props"});
  ok("create_scene", {{"name", "S"}, {"layers", names}});
  json listed = json::array();
  const json tree = ok("get_scene_hierarchy");
  for (const auto& l : tree["layers"])
    listed.push_back(l["layer"]);
  EXPECT_EQ(listed, names);
}

TEST_F(McpTest, GetAssetLoadsAnAssetNothingUsesYet) {
  with_context([](genie::context& gs) { write_mcp_tileset(gs); });
  json a = ok("get_asset", {{"path", "tilesets/m.tileset"}, {"class", "TilesetAsset"}});
  EXPECT_EQ(a["class"], "TilesetAsset");
  EXPECT_EQ(a["fields"]["atlas"], "textures/m.atlas");
  ASSERT_FALSE(a["groups"].empty());
  EXPECT_TRUE(a["groups"][0].contains("id"));
  EXPECT_FALSE(a["groups"][0]["name"].get<std::string>().empty());
  EXPECT_EQ(fail("get_asset", {{"path", "tilesets/nope.tileset"}, {"class", "TilesetAsset"}})["code"], "not_found");
}

/// @brief Gives the session a window whose every frame is @p frame.
class McpScreenshotTest : public McpTest {
 protected:
  void use_window(genie::frame_capture frame) {
    with_context([&](genie::context& gs) {
      gs.screen_capture = {[frame] {
                             std::promise<genie::frame_capture> p;
                             p.set_value(frame);
                             return p.get_future();
                           },
          [] {}};
    });
  }

  /// @brief 400x200 pixels; the Scene view is the right half.
  static genie::frame_capture window_frame() {
    genie::frame_capture f;
    f.width = 400;
    f.height = 200;
    f.rgba.assign(400 * 200 * 4, 255);
    f.scene = genie::view_region{{0.5f, 0.0f, 1.0f, 1.0f}, {-100.0f, -50.0f, 100.0f, 150.0f}};
    return f;
  }

  json shot(json args) {
    args["delay_ms"] = 0;
    return ok("get_screenshot", std::move(args));
  }
};

TEST_F(McpScreenshotTest, EditorShotIsTheWindowAndLocatesTheViews) {
  use_window(window_frame());
  json r = shot({{"max_size", 200}});
  EXPECT_EQ(r["width"], 200);
  EXPECT_EQ(r["height"], 100);
  EXPECT_EQ(r["views"]["scene"]["rect"], json::array({100, 0, 100, 100}));
  EXPECT_EQ(r["views"]["scene"]["world_visible"]["min"], json::array({-100.0, -50.0}));
  EXPECT_FALSE(r["views"].contains("game"));
  EXPECT_FALSE(r.contains("__image_png_base64"));
}

TEST_F(McpScreenshotTest, SceneShotIsCroppedAndSentAsAnImage) {
  use_window(window_frame());
  json req = {{"jsonrpc", "2.0"},
      {"id", 1},
      {"method", "tools/call"},
      {"params", {{"name", "get_screenshot"}, {"arguments", {{"target", "scene"}, {"delay_ms", 0}}}}}};
  json content = json::parse(svc_->handle(req.dump()))["result"]["content"];
  ASSERT_EQ(content.size(), 2u);
  EXPECT_EQ(content[1]["type"], "image");
  EXPECT_EQ(content[1]["mimeType"], "image/png");
  const auto png = genie::base64_decode(content[1]["data"].get<std::string>());
  ASSERT_GT(png.size(), 24u);
  // IHDR: width and height, big endian, at bytes 16 and 20.
  const auto byte = [&](size_t i) { return static_cast<uint32_t>(static_cast<uint8_t>(png[i])); };
  EXPECT_EQ((byte(18) << 8) | byte(19), 200u);
  EXPECT_EQ((byte(22) << 8) | byte(23), 200u);
}

TEST_F(McpScreenshotTest, FailsForAHiddenViewNoWindowABatchAndBadArguments) {
  EXPECT_EQ(fail("get_screenshot")["code"], "not_supported");
  use_window(window_frame());
  EXPECT_EQ(fail("get_screenshot", {{"target", "game"}, {"delay_ms", 0}})["code"], "not_found");
  EXPECT_EQ(fail("get_screenshot", {{"target", "panel"}})["code"], "invalid_argument");
  EXPECT_EQ(fail("get_screenshot", {{"max_size", 10}})["code"], "out_of_range");
  json e = fail("batch", {{"operations", {{{"tool", "get_screenshot"}}}}});
  EXPECT_NE(e["message"].get<std::string>().find("cannot run inside a batch"), std::string::npos);
}

/// @brief Gives the session a window that plays one input step per drawn
///        frame and records them.
class McpInputTest : public McpScreenshotTest {
 protected:
  using kind = genie::injected_step::kind;

  void SetUp() override {
    McpScreenshotTest::SetUp();
    use_window(window_frame());
    with_context([this](genie::context& gs) {
      gs.injected_input = injector_;
      gs.input_manager->set_injector(injector_);
      gs.screen_capture.request_render = [this] {
        for (auto& s : injector_->next_frame())
          played_.push_back(std::move(s));
      };
    });
  }

  std::shared_ptr<genie::input_injector> injector_ = std::make_shared<genie::input_injector>();
  std::vector<genie::injected_step> played_;
};

TEST_F(McpInputTest, AClickMovesPressesAndReleasesInWindowPixels) {
  const json r = ok("send_input", {{"events", {{{"type", "click"}, {"x", 100}, {"y", 50}}}}});
  EXPECT_EQ(r["frames"], 3);
  EXPECT_TRUE(r["held"].empty());
  ASSERT_EQ(played_.size(), 3u);
  EXPECT_EQ(played_[0].what, kind::mouse_move);
  EXPECT_FLOAT_EQ(played_[0].x, 0.25f);
  EXPECT_FLOAT_EQ(played_[0].y, 0.25f);
  EXPECT_EQ(played_[1].name, "mouse_left");
  EXPECT_TRUE(played_[1].down);
  EXPECT_FALSE(played_[2].down);
}

TEST_F(McpInputTest, PositionsAreRelativeToTheViewAndItsScreenshot) {
  // The Scene view is 200x200 pixels at x 200; its screenshot is halved.
  ok("send_input", {{"target", "scene"}, {"max_size", 100},
                       {"events", {{{"type", "move"}, {"x", 50}, {"y", 25}}, {{"type", "move"}, {"world", {0, 50}}}}}});
  ASSERT_EQ(played_.size(), 2u);
  EXPECT_FLOAT_EQ(played_[0].x, 0.75f);
  EXPECT_FLOAT_EQ(played_[0].y, 0.25f);
  EXPECT_FLOAT_EQ(played_[1].x, 0.75f);
  EXPECT_FLOAT_EQ(played_[1].y, 0.5f);
}

TEST_F(McpInputTest, ADragEndsAtItsTargetAndLetsGo) {
  ok("send_input", {{"events", {{{"type", "drag"}, {"x", 0}, {"y", 0}, {"to_x", 200}, {"to_y", 100}, {"steps", 4}}}}});
  ASSERT_EQ(played_.size(), 7u);
  EXPECT_TRUE(played_[1].down);
  EXPECT_FLOAT_EQ(played_[2].x, 0.125f);
  EXPECT_FLOAT_EQ(played_[5].x, 0.5f);
  EXPECT_FLOAT_EQ(played_[5].y, 0.5f);
  EXPECT_FALSE(played_[6].down);
}

TEST_F(McpInputTest, ShortcutsHoldTheirModifiersAndTextIsTyped) {
  ok("send_input", {{"events", {{{"type", "key"}, {"key", "a"}, {"modifiers", {"ctrl"}}},
                                   {{"type", "text"}, {"text", "127.0.0.1"}}}}});
  ASSERT_EQ(played_.size(), 5u);
  EXPECT_EQ(played_[0].name, "left_ctrl");
  EXPECT_EQ(played_[1].name, "a");
  EXPECT_EQ(played_[2].name, "a");
  EXPECT_FALSE(played_[2].down);
  EXPECT_EQ(played_[3].name, "left_ctrl");
  EXPECT_EQ(played_[4].what, kind::text);
  EXPECT_EQ(played_[4].name, "127.0.0.1");
}

TEST_F(McpInputTest, KeysLeftDownAreReleasedUnlessKept) {
  const json down = {{{"type", "key"}, {"key", "w"}, {"action", "down"}}};
  EXPECT_TRUE(ok("send_input", {{"events", down}})["held"].empty());
  EXPECT_EQ(ok("send_input", {{"events", down}, {"keep_held", true}})["held"], json::array({"w"}));
  EXPECT_TRUE(ok("send_input", {{"events", {{{"type", "release_all"}}}}})["held"].empty());
}

TEST_F(McpInputTest, FingersTouchTheWindowAndAreLiftedUnlessKept) {
  const json r = ok("send_input",
      {{"keep_held", true},
          {"events",
              {{{"type", "touch_down"}, {"x", 100}, {"y", 50}},
                  {{"type", "touch_down"}, {"finger", 1}, {"x", 200}, {"y", 100}},
                  {{"type", "touch_move"}, {"x", 200}, {"y", 50}}}}});
  EXPECT_EQ(r["held"], json::array({"finger_0", "finger_1"}));
  ASSERT_EQ(played_.size(), 3u);
  EXPECT_EQ(played_[0].what, kind::touch);
  EXPECT_TRUE(played_[0].down);
  EXPECT_FLOAT_EQ(played_[0].x, 0.25f);
  EXPECT_FLOAT_EQ(played_[0].y, 0.25f);
  EXPECT_EQ(played_[1].ms, 1);
  EXPECT_FLOAT_EQ(played_[2].x, 0.5f);
  const json lift = {{"keep_held", true}, {"events", {{{"type", "touch_up"}}}}};
  EXPECT_EQ(ok("send_input", lift)["held"], json::array({"finger_1"}));
  ok("send_input", {{"events", {{{"type", "release_all"}}}}});
  played_.clear();
  EXPECT_TRUE(ok("send_input", {{"events", {{{"type", "touch_down"}, {"x", 1}, {"y", 1}}}}})["held"].empty());
  ASSERT_EQ(played_.size(), 2u);
  EXPECT_FALSE(played_[1].down);
}

TEST_F(McpInputTest, RejectsBadEventsBeforePlayingAnything) {
  const auto code = [&](json event) { return fail("send_input", {{"events", json::array({event})}})["code"]; };
  EXPECT_EQ(code({{"type", "wave"}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "key"}, {"key", "hyper"}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "move"}, {"x", 1}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "move"}, {"x", 401}, {"y", 1}}), "out_of_range");
  EXPECT_EQ(code({{"type", "move"}, {"world", {0, 0}}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "gamepad"}, {"control", "space"}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "touch_down"}}), "invalid_argument");
  EXPECT_EQ(code({{"type", "touch_up"}, {"finger", 10}}), "out_of_range");
  EXPECT_EQ(code({{"type", "wait"}, {"ms", 60000}}), "out_of_range");
  EXPECT_EQ(code({{"type", "click"}, {"count", "two"}}), "invalid_argument");
  EXPECT_EQ(fail("send_input", {{"events", json::array()}})["code"], "invalid_argument");
  EXPECT_EQ(
      fail("send_input", {{"target", "game"}, {"events", {{{"type", "move"}, {"x", 1}, {"y", 1}}}}})["code"], "not_found");
  EXPECT_TRUE(played_.empty());
  with_context([](genie::context& gs) { gs.injected_input = nullptr; });
  EXPECT_EQ(code({{"type", "text"}, {"text", "a"}}), "not_supported");
}

TEST_F(McpInputTest, ActionsFireWhileTheGameRuns) {
  EXPECT_EQ(fail("send_action", {{"action", "UI/ui_submit"}})["code"], "wrong_state");
  ok("create_scene", {{"name", "S"}});
  ok("set_play_state", {{"state", "play"}});
  const json actions = ok("list_input_actions");
  EXPECT_TRUE(actions["running"].get<bool>());
  const auto submit = std::find_if(actions["actions"].begin(), actions["actions"].end(),
      [](const json& a) { return a["action"] == "UI/ui_submit"; });
  ASSERT_NE(submit, actions["actions"].end());
  EXPECT_EQ((*submit)["kind"], "button");

  ok("send_action", {{"action", "UI/ui_submit"}, {"hold_ms", 0}});
  ASSERT_EQ(played_.size(), 2u);
  EXPECT_EQ(played_[0].what, kind::action);
  EXPECT_TRUE(played_[0].action.pressed);
  EXPECT_EQ(played_[1].what, kind::action_clear);

  EXPECT_EQ(ok("send_action", {{"action", "UI/ui_submit"}, {"hold", true}})["held"], json::array({"UI/ui_submit"}));
  EXPECT_TRUE(ok("send_action", {{"action", "UI/ui_submit"}, {"release", true}})["held"].empty());
  EXPECT_EQ(fail("send_action", {{"action", "UI/Nope"}})["code"], "not_found");
}

TEST_F(McpInputTest, GamepadsAndActionsReachOnePlayer) {
  ok("create_scene", {{"name", "S"}});
  ok("set_play_state", {{"state", "play"}});
  EXPECT_EQ(fail("send_action", {{"action", "UI/ui_submit"}, {"player", 1}})["code"], "not_found");
  with_context([](genie::context& gs) { gs.input_manager->add_player("gamepad2"); });

  const json press = {{"type", "gamepad"}, {"gamepad", 2}, {"control", "button_south"}, {"hold", true}};
  EXPECT_EQ(ok("send_input", {{"events", {press}}, {"keep_held", true}})["held"],
      json::array({"gamepad2/button_south"}));
  with_context([](genie::context& gs) { gs.input_manager->tick(); });
  const json actions = ok("list_input_actions");
  EXPECT_EQ(actions["players"], json::parse(R"([{"player": 1, "device": "gamepad2"}])"));
  EXPECT_EQ(actions["gamepads"], json::array({2}));
  ok("send_action", {{"action", "UI/ui_submit"}, {"player", 1}, {"hold_ms", 0}});
  EXPECT_EQ(played_.back().name, "UI/ui_submit#1");

  const json unplug = {{"type", "gamepad"}, {"gamepad", 2}, {"connected", false}};
  EXPECT_TRUE(ok("send_input", {{"events", {unplug}}})["held"].empty());
  const json ninth = {{"type", "gamepad"}, {"gamepad", 9}, {"control", "button_south"}};
  EXPECT_EQ(fail("send_input", {{"events", {ninth}}})["code"], "out_of_range");
  ok("set_play_state", {{"state", "stop"}});
  with_context([](genie::context& gs) { EXPECT_TRUE(gs.input_manager->players().empty()); });
}

TEST_F(McpTest, AgentInfoIsWrittenWithNewContentAndReadBack) {
  json scene = ok("create_scene", {{"name", "S"}, {"layers", {"Actors"}},
                                      {"info", {{"description", "Boss arena"}, {"notes", "Keep the centre clear"}}}});
  EXPECT_FALSE(scene.contains("missing_info"));
  ok("set_info", {{"target", {{"layer", "Actors"}}}, {"description", "Everything that moves"}});
  json described = ok("create_object", {{"name", "Boss"}, {"info", {{"description", "The final enemy"}}}});
  EXPECT_FALSE(described.contains("missing_info"));
  EXPECT_TRUE(ok("create_object", {{"name", "Rock"}}).contains("missing_info"));

  const json tree = ok("get_scene_hierarchy");
  EXPECT_EQ(tree["info"]["description"], "Boss arena");
  EXPECT_EQ(tree["info"]["notes"], "Keep the centre clear");
  EXPECT_EQ(tree["layers"][0]["info"]["description"], "Everything that moves");
  EXPECT_FALSE(ok("get_scene_hierarchy", {{"include_info", false}}).contains("info"));
}

TEST_F(McpTest, AgentGuideRequiresReadingAndWritingInfo) {
  json init = json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})"));
  const auto text = init["result"]["instructions"].get<std::string>();
  for (const char* needle : {"get_info", "set_info", "missing_info", "saved"})
    EXPECT_NE(text.find(needle), std::string::npos) << needle;
}

TEST_F(McpTest, ShowPanelAsksTheShellAndRejectsUnknownNames) {
  ok("show_panel", {{"panel", "game"}});
  with_context([](genie::context& gs) { EXPECT_EQ(gs.editor_manager->panel_request().second, "game"); });
  EXPECT_EQ(fail("show_panel", {{"panel", "nope"}})["code"], "invalid_argument");
}
