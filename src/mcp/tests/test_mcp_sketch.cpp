// MIT License © 2026 Binary Dice Games
// MCP sketch tools: read access, spatial queries, selection and the
// read-only guarantee (spec/32_sketch_layer DESIGN 8, 9).
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/mcp_service.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <set>
#include <string>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace mcp = bdg::genie::mcp;
namespace test = bdg::genie::test;
using mcp::json;

namespace {

class McpSketchTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    with_context([](genie::context& gs) {
      gs.editor_manager->mark_ui_attached();
      gs.editor_manager->enter_edit_mode(gs);
    });
    svc_ = std::make_unique<mcp::mcp_service>([this] { return session_; }, mcp::mcp_config{});
    ok("create_scene", {{"name", "Level"}, {"layers", {"Actors"}}});
    with_context([&](genie::context& gs) {
      auto sc = gs.scene_manager->find("Level"_key);
      auto* map = genie::create_sketch_layer(*sc, "Map design");
      auto* notes = genie::create_sketch_layer(*sc, "Art notes");
      (*notes)["visible"_key] = false;
      (*sc)["active_sketch"_key] = std::string{"Map design"};

      // A forest polygon, a lake (cell ring with an island), a red note.
      auto forest = el(genie::sketch_kind::Polygon);
      forest->set_points({{0, 0}, {200, 0}, {200, 100}, {0, 100}});
      (*forest)["name"_key] = std::string{"Enchanted Forest"};
      (*forest)["role"_key] = std::string{"zone"};
      (*forest)["tags"_key] = std::string{"Biome:Forest, magic"};
      forest->set_fill_color({0.18f, 0.62f, 0.27f, 0.5f});
      (*forest)["fill_style"_key] = "Solid"_key;
      forest->set_origin({1000, 1000});
      map->add_element(forest);

      auto lake = el(genie::sketch_kind::CellShape);
      (*lake)["cell_size"_key] = 10.0f;
      lake->set_origin({0, 0});
      genie::cell_set cells;
      for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 5; ++x)
          if (!(x >= 1 && x <= 3 && y >= 1 && y <= 3))
            cells.set(x, y, true);
      lake->set_cells(cells);
      lake->set_fill_color({0.1f, 0.44f, 0.76f, 0.5f});
      (*lake)["fill_style"_key] = "Solid"_key;
      (*lake)["name"_key] = std::string{"Lake"};
      map->add_element(lake);

      auto note = el(genie::sketch_kind::Text);
      (*note)["text"_key] = std::string{"boss here"};
      note->set_stroke_color({0.88f, 0.19f, 0.19f, 1});
      notes->add_element(note);
    });
  }

  void TearDown() override {
    svc_.reset();
    test::GenieSessionTest::TearDown();
  }

  static std::shared_ptr<genie::sketch_element> el(genie::sketch_kind k) {
    auto e = dynamic::instantiate<genie::sketch_element>("genie"_key, "SketchElement"_key);
    e->set_kind(k);
    return e;
  }

  json call(const std::string& tool, json args = json::object()) {
    json req = {{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", "tools/call"},
        {"params", {{"name", tool}, {"arguments", std::move(args)}}}};
    last_ = json::parse(svc_->handle(req.dump()));
    EXPECT_TRUE(last_.contains("result")) << last_.dump();
    is_error_ = last_["result"]["isError"].get<bool>();
    return last_["result"]["structuredContent"];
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
  json last_;
};

} // namespace

TEST_F(McpSketchTest, ListSketchesReportsNamesFlagsAndActive) {
  json r = ok("list_sketches", {{"scene", "Level"}});
  ASSERT_EQ(r["sketches"].size(), 2u);
  const json& map = r["sketches"][0];
  EXPECT_EQ(map["name"], "Map design");
  EXPECT_TRUE(map["active"]);
  EXPECT_TRUE(map["visible"]);
  EXPECT_EQ(map["element_count"], 2);
  EXPECT_TRUE(map["roles"].dump().find("zone") != std::string::npos);
  EXPECT_FALSE(r["sketches"][1]["visible"]); // hidden sketches are still reported
}

TEST_F(McpSketchTest, GetSketchByNameIsCaseInsensitiveAndNotFoundSuggests) {
  json r = ok("get_sketch", {{"scene", "Level"}, {"sketch", "  map DESIGN "}});
  ASSERT_EQ(r["sketches"].size(), 1u);
  EXPECT_EQ(r["sketches"][0]["name"], "Map design");
  json bad = fail("get_sketch", {{"scene", "Level"}, {"sketch", "map"}});
  EXPECT_EQ(bad["code"], "not_found");
  EXPECT_NE(bad["hint"].get<std::string>().find("Map design"), std::string::npos);
}

TEST_F(McpSketchTest, HiddenSketchIsReadableAndFlagged) {
  json r = ok("get_sketch", {{"scene", "Level"}, {"sketch", "Art notes"}});
  EXPECT_FALSE(r["sketches"][0]["visible"]);
  ASSERT_EQ(r["sketches"][0]["elements"].size(), 1u);
  EXPECT_EQ(r["sketches"][0]["elements"][0]["text"], "boss here");
  EXPECT_EQ(r["sketches"][0]["elements"][0]["stroke_color_name"], "red");
}

TEST_F(McpSketchTest, ElementSummaryHasWorldBoundsTagsAndColors) {
  json r = ok("get_sketch", {{"scene", "Level"}, {"sketch", "Map design"}, {"detail", "geometry"}, {"role", "zone"}});
  ASSERT_EQ(r["sketches"][0]["elements"].size(), 1u);
  const json& f = r["sketches"][0]["elements"][0];
  EXPECT_EQ(f["name"], "Enchanted Forest");
  EXPECT_EQ(f["bounds"], json::array({1000.0, 1000.0, 1200.0, 1100.0}));
  EXPECT_EQ(f["tags"], json::array({"biome:forest", "magic"}));
  EXPECT_EQ(f["fill_color_name"], "green");
  EXPECT_NEAR(f["area"].get<float>(), 20000.0f, 0.5f);
  ASSERT_EQ(f["vertices"].size(), 4u);
  EXPECT_EQ(f["vertices"][2], json::array({1200.0, 1100.0}));
}

TEST_F(McpSketchTest, FiltersByColorRegionNearKindAndTag) {
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"color", "blue"}})["sketches"][0]["elements"].size(), 1u);
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"color", "#1a70c2"}})["sketches"][0]["elements"][0]["name"], "Lake");
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"region", {900, 900, 1300, 1200}}})["sketches"][0]["elements"][0]["name"],
      "Enchanted Forest");
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"near", {{"point", {5, 5}}, {"radius", 5}}}})["sketches"][0]["elements"][0]["name"], "Lake");
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"kinds", {"cellshape"}}})["sketches"][0]["elements"].size(), 1u);
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"tags", {"magic"}}})["sketches"][0]["elements"].size(), 1u);
  EXPECT_EQ(ok("get_sketch", {{"sketch", "Map design"}, {"tags", {"nope"}}})["sketches"][0]["elements"].size(), 0u);
}

TEST_F(McpSketchTest, CellShapeReportsExactContoursHolesAndRuns) {
  json r = ok("get_sketch_element", {{"scene", "Level"}, {"sketch", "Map design"}, {"id", 2}});
  EXPECT_EQ(r["kind"], "CellShape");
  EXPECT_EQ(r["cell_count"], 16);
  EXPECT_NEAR(r["area"].get<float>(), 1600.0f, 0.5f);
  EXPECT_EQ(r["contours"].size(), 1u);
  EXPECT_EQ(r["holes"].size(), 1u);
  EXPECT_EQ(r["contours"][0].size(), 4u);
  EXPECT_FALSE(r["cell_runs"].empty());
}

TEST_F(McpSketchTest, ObjectsInsideUsesTheAreaAndSkipsTheHole) {
  json inside = ok("create_object", {{"name", "Pirate"}, {"layer", "Actors"}, {"transform", {{"position", {5, 5}}}},
      {"components", json::array({json{{"class", "PoseComponent"}}})}});
  json in_hole = ok("create_object", {{"name", "Island"}, {"layer", "Actors"}, {"transform", {{"position", {25, 25}}}},
      {"components", json::array({json{{"class", "PoseComponent"}}})}});
  json r = ok("get_sketch_element", {{"scene", "Level"}, {"sketch", "Map design"}, {"id", 2}});
  EXPECT_EQ(r["objects_inside_count"], 1);
  EXPECT_EQ(r["objects_inside"][0]["id"], inside["id"]);
  (void)in_hole;
}

TEST_F(McpSketchTest, SampleAreaStaysInsideIsDeterministicAndChangesNothing) {
  const size_t depth = undo_depth();
  json a = ok("sample_sketch_area", {{"sketch", "Map design"}, {"id", 1}, {"count", 15}, {"min_spacing", 12}, {"margin", 5}, {"seed", 4}});
  json b = ok("sample_sketch_area", {{"sketch", "Map design"}, {"id", 1}, {"count", 15}, {"min_spacing", 12}, {"margin", 5}, {"seed", 4}});
  EXPECT_EQ(a["points"], b["points"]);
  ASSERT_FALSE(a["points"].empty());
  for (const auto& p : a["points"]) {
    EXPECT_GE(p[0].get<float>(), 1005.0f);
    EXPECT_LE(p[0].get<float>(), 1195.0f);
    EXPECT_GE(p[1].get<float>(), 1005.0f);
    EXPECT_LE(p[1].get<float>(), 1095.0f);
  }
  EXPECT_EQ(undo_depth(), depth);
  // Open shapes have no area to sample.
  with_context([&](genie::context& gs) {
    auto sc = gs.scene_manager->find("Level"_key);
    auto line = el(genie::sketch_kind::Line);
    line->set_points({{0, 0}, {10, 10}});
    genie::find_sketch_layer(*sc, "Map design")->add_element(line);
  });
  EXPECT_EQ(fail("sample_sketch_area", {{"sketch", "Map design"}, {"id", 3}})["code"], "invalid_argument");
}

TEST_F(McpSketchTest, SketchImageReturnsAPngAndALegend) {
  json req = {{"jsonrpc", "2.0"}, {"id", 99}, {"method", "tools/call"},
      {"params", {{"name", "get_sketch_image"}, {"arguments", {{"scene", "Level"}, {"sketch", "Map design"}, {"width", 400}}}}}};
  json resp = json::parse(svc_->handle(req.dump()));
  const json& content = resp["result"]["content"];
  ASSERT_EQ(content.size(), 2u);
  EXPECT_EQ(content[1]["type"], "image");
  EXPECT_EQ(content[1]["mimeType"], "image/png");
  EXPECT_GT(content[1]["data"].get<std::string>().size(), 100u);
  const json& payload = resp["result"]["structuredContent"];
  EXPECT_FALSE(payload.contains("__image_png_base64"));
  EXPECT_EQ(payload["legend"].size(), 2u);
  EXPECT_EQ(payload["image_size"][0], 400);
  EXPECT_EQ(payload["world_rect"].size(), 4u);
}

TEST_F(McpSketchTest, SketchImageOfAnEmptyOrMissingSketch) {
  with_context([&](genie::context& gs) { genie::create_sketch_layer(*gs.scene_manager->find("Level"_key), "Blank"); });
  EXPECT_TRUE(ok("get_sketch_image", {{"sketch", "Blank"}})["empty"].get<bool>());
  EXPECT_EQ(fail("get_sketch_image", {{"sketch", "Nope"}})["code"], "not_found");
}

TEST_F(McpSketchTest, HierarchyListsSketchLayersWithoutElements) {
  json h = ok("get_scene_hierarchy", {{"scene", "Level"}});
  bool found = false;
  for (const auto& l : h["layers"])
    if (l["layer"] == "Map design") {
      found = true;
      EXPECT_EQ(l["kind"], "sketch");
      EXPECT_EQ(l["element_count"], 2);
      EXPECT_TRUE(l["objects"].empty());
    }
  EXPECT_TRUE(found);
}

// ── selection ────────────────────────────────────────────────────────────────

TEST_F(McpSketchTest, GetSelectionCoversObjectsSketchViewportAndRevision) {
  json empty = ok("get_selection");
  EXPECT_TRUE(empty["objects"].empty());
  EXPECT_TRUE(empty["sketch"].is_null());
  EXPECT_EQ(empty["active_sketch"], "Map design");
  EXPECT_EQ(empty["visible_sketches"], json::array({"Map design"}));
  const auto rev0 = empty["selection_revision"].get<uint64_t>();

  json o = ok("create_object", {{"name", "Pirate"}, {"layer", "Actors"}, {"transform", {{"position", {7, 8}}}},
      {"components", json::array({json{{"class", "PoseComponent"}}})}});
  ok("select_objects", {{"objects", json::array({o["id"]})}, {"mode", "replace"}});
  json sel = ok("get_selection");
  ASSERT_EQ(sel["objects"].size(), 1u);
  EXPECT_EQ(sel["objects"][0]["name"], "Pirate");
  EXPECT_TRUE(sel["objects"][0]["primary"]);
  EXPECT_EQ(sel["objects"][0]["position"], json::array({7.0, 8.0}));
  EXPECT_GT(sel["selection_revision"].get<uint64_t>(), rev0);

  // Selecting a sketch element clears the object selection (exclusive).
  with_context([&](genie::context& gs) {
    gs.editor_manager->set_sketch_selection("Level"_key, *genie::sketch_layer_key(*gs.scene_manager->find("Level"_key), genie::find_sketch_layer(*gs.scene_manager->find("Level"_key), "Map design")), {1});
    genie::viewport_state vs;
    vs.valid = true;
    vs.scene_name = "Level"_key;
    vs.center = {10, 20};
    vs.zoom = 2.0f;
    vs.visible = {{-100, -50}, {120, 90}};
    vs.has_cursor = true;
    vs.cursor_world = {311, -70};
    gs.editor_manager->set_viewport_state(vs);
  });
  json sk = ok("get_selection");
  EXPECT_TRUE(sk["objects"].empty());
  ASSERT_FALSE(sk["sketch"].is_null());
  EXPECT_EQ(sk["sketch"]["sketch"], "Map design");
  EXPECT_EQ(sk["sketch"]["elements"][0]["name"], "Enchanted Forest");
  EXPECT_EQ(sk["viewport"]["cursor_world"], json::array({311.0, -70.0}));
  EXPECT_EQ(sk["viewport"]["zoom"], 2.0);

  json state = ok("get_editor_state");
  EXPECT_TRUE(state.contains("selection_revision"));
}

// ── read-only enforcement ────────────────────────────────────────────────────

TEST_F(McpSketchTest, NoRegisteredToolWritesSketchContent) {
  json list = json::parse(svc_->handle(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})"));
  std::set<std::string> names;
  for (const auto& t : list["result"]["tools"]) {
    std::string n = t["name"];
    names.insert(n);
    if (n.find("sketch") != std::string::npos)
      EXPECT_TRUE(t["annotations"]["readOnlyHint"].get<bool>()) << n << " must be read-only";
  }
  for (const char* n : {"list_sketches", "get_sketch", "get_sketch_element", "sample_sketch_area", "get_sketch_image",
           "get_selection"})
    EXPECT_TRUE(names.count(n)) << n;
}

TEST_F(McpSketchTest, ObjectsCannotBeCreatedOrMovedOntoASketchLayer) {
  EXPECT_EQ(fail("create_object", {{"name", "X"}, {"layer", "Map design"}})["code"], "protected");
  json o = ok("create_object", {{"name", "Y"}, {"layer", "Actors"}});
  EXPECT_EQ(fail("reparent_object", {{"object", o["id"]}, {"layer", "Map design"}})["code"], "protected");
  EXPECT_EQ(undo_depth(), 2u); // create_scene + the one valid create_object
}

TEST_F(McpSketchTest, UndoRedoAndJumpRefuseToCrossSketchSteps) {
  with_context([&](genie::context& gs) {
    std::vector<genie::sketch_edit_command::change> ch(1);
    auto e = el(genie::sketch_kind::Rectangle);
    (*e)["id"_key] = int32_t{50};
    ch[0].id = 50;
    ch[0].after = e;
    gs.editor_manager->execute(gs, std::make_unique<genie::sketch_edit_command>("Level"_key, *genie::sketch_layer_key(*gs.scene_manager->find("Level"_key), genie::find_sketch_layer(*gs.scene_manager->find("Level"_key), "Map design")), std::move(ch),
                                                                               "Sketch: draw rectangle"));
  });
  const size_t depth = undo_depth();
  EXPECT_EQ(fail("undo")["code"], "protected");
  EXPECT_EQ(undo_depth(), depth);
  json hist = ok("get_undo_history");
  EXPECT_EQ(fail("jump_to_history", {{"position", 0}, {"serial", hist["serial"]}})["code"], "protected");

  // An agent step on top can be undone... but not past the sketch step.
  json o = ok("create_object", {{"name", "Y"}, {"layer", "Actors"}});
  ok("undo");
  EXPECT_EQ(fail("undo")["code"], "protected");
  with_context([&](genie::context& gs) { EXPECT_NE(genie::find_sketch_layer(*gs.scene_manager->find("Level"_key), "Map design")->find_element(50), nullptr); });
  (void)o;
}

TEST_F(McpSketchTest, RedoCannotReplayASketchStep) {
  with_context([&](genie::context& gs) {
    std::vector<genie::sketch_edit_command::change> ch(1);
    auto e = el(genie::sketch_kind::Rectangle);
    (*e)["id"_key] = int32_t{51};
    ch[0].id = 51;
    ch[0].after = e;
    gs.editor_manager->execute(gs, std::make_unique<genie::sketch_edit_command>("Level"_key, *genie::sketch_layer_key(*gs.scene_manager->find("Level"_key), genie::find_sketch_layer(*gs.scene_manager->find("Level"_key), "Map design")), std::move(ch), "Sketch: draw"));
    gs.editor_manager->undo(gs); // the user undid their own sketch edit
  });
  EXPECT_EQ(fail("redo")["code"], "protected");
}

TEST_F(McpSketchTest, ASideSketchSaysWhatItsCoordinatesMeanAndFindsObjectsByHeight) {
  json o = ok("create_object", {{"name", "Bird"}, {"layer", "Actors"}, {"transform", {{"position", {1100, 7}}}},
      {"components", json::array({json{{"class", "PoseComponent"}}})}});
  with_context([&](genie::context& gs) {
    auto sc = gs.scene_manager->find("Level"_key);
    genie::find_sketch_layer(*sc, "Map design")->set_plane({genie::sketch_view::north, 16.0f});
  });
  json listed = ok("list_sketches")["sketches"];
  EXPECT_EQ(listed[0]["view"], "North");
  EXPECT_EQ(listed[1]["view"], "Ground");
  EXPECT_FALSE(listed[1].contains("coordinates"));
  EXPECT_NE(listed[0]["coordinates"].get<std::string>().find("x is world x, y is minus the height, at world y = 16"),
      std::string::npos);

  // The forest covers x 1000..1200 and heights -1100..-1000.
  EXPECT_EQ(ok("get_sketch_element", {{"sketch", "Map design"}, {"id", 1}})["objects_inside_count"], 0);
  with_context([&](genie::context& gs) {
    genie::object* bird = nullptr;
    gs.scene_manager->find("Level"_key)->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
      l.for_each_descendant([&](genie::object& obj) { bird = &obj; });
    });
    ASSERT_NE(bird, nullptr);
    dynamic_cast<genie::pose_component*>(bird->find_component("PoseComponent"_key))->set_z(-1050.0f);
  });
  json forest = ok("get_sketch_element", {{"sketch", "Map design"}, {"id", 1}});
  ASSERT_EQ(forest["objects_inside"].size(), 1u);
  EXPECT_EQ(forest["objects_inside"][0]["height"], -1050.0);

  json sampled = ok("sample_sketch_area", {{"sketch", "Map design"}, {"id", 1}, {"count", 3}});
  ASSERT_EQ(sampled["world_points"].size(), sampled["points"].size());
  ASSERT_FALSE(sampled["points"].empty());
  EXPECT_EQ(sampled["world_points"][0][1], 16.0);
  EXPECT_EQ(sampled["world_points"][0][2].get<float>(), -sampled["points"][0][1].get<float>());

  // One picture shows one view.
  json image = ok("get_sketch_image", {{"sketches", {"Map design", "Art notes"}}});
  EXPECT_EQ(image["view"], "North");
  EXPECT_EQ(image["other_views"], json::array({"Art notes"}));
}
