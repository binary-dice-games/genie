// MIT License © 2026 Binary Dice Games

#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A TilePaletteWindow instantiated over RMI, like LogWindowTest.
class TilePaletteWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    with_context([&](genie::context&) {
      auto dir = ctx_->resource_dir;
      std::filesystem::create_directories(dir / "tilesets");
      bdg::genie::test::write_baked_tileset(dir / "tilesets/t.tileset", R"({"atlas": "textures/t.atlas",
        "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"},
                   {"id": 3, "name": "well", "kind": "Stamp", "variants": [[5]]},
                   {"id": 4, "name": "house", "kind": "Stamp", "size": [2, 1], "variants": [[6, 7], [8, 0]]},
                   {"id": 5, "name": "tower", "kind": "Building", "box": [2, 3, 4], "variants": [[9], [10]]}],
        "tiles": [{"id": 1, "image": "g", "group": 1}, {"id": 2, "image": "w", "group": 2},
                  {"id": 3, "image": "g2", "group": 1}, {"id": 5, "image": "well", "group": 3},
                  {"id": 6, "image": "h0", "group": 4, "stamp_cell": [0, 0]},
                  {"id": 7, "image": "h1", "group": 4, "stamp_cell": [1, 0]},
                  {"id": 8, "image": "h2", "group": 4, "stamp_cell": [0, 0]},
                  {"id": 9, "image": "tower", "group": 5}, {"id": 10, "image": "tower-2", "group": 5}]})");
    });
    ctx_->asset_manager->load("tilesets/t.tileset", "TilesetAsset"_key);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto a = ctx_->asset_manager->find("tilesets/t.tileset", "TilesetAsset"_key);
      if (a && a->state() != "loading"_key)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    with_context([&](genie::context& gs) {
      auto obj = genie::object::create("Map");
      map_id_ = obj->id();
      auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
      map->set_tileset("tilesets/t.tileset");
      obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
      auto plain = genie::object::create("Plain");
      plain_id_ = plain->id();
      auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
      lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
      lyr->add_object("Plain"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(plain)});
      auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
      sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
      sc->save("palette.scene", gs.resource_dir);
      gs.scene_manager->load("palette.scene", "PaletteScene"_key);
    });
  }

  void instantiate_window() {
    proxy_.emplace(client_->instantiate("genie"_key, "TilePaletteWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  genie::tile_palette_window& window() {
    auto h = ctx_->top_level_handlers.find(root_);
    return dynamic_cast<genie::tile_palette_window&>(*h->second);
  }

  wish::ui_element_ptr widget(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it == ctx_->ui_objects.end() ? wish::ui_element_ptr{} : it->second;
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto w = widget(widget_path);
    ASSERT_TRUE(w) << widget_path;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event((*w)["__wish_id"_key].as<bison::key_t>(), event_name, std::move(payload));
  }

  void select(bison::key_t id) {
    with_context([&](genie::context& gs) { gs.editor_manager->select(genie::object_ref{"PaletteScene"_key, id}); });
    // Dispatch outside the session lock: the panel's handler takes it.
    ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
  bison::key_t map_id_{};
  bison::key_t plain_id_{};
};

} // namespace

TEST_F(TilePaletteWindowTest, EmptyWithoutTilemapSelection) {
  instantiate_window();
  select(plain_id_);
  EXPECT_FALSE(widget("vbox.body")->get_as<bool>("visible"_key, true));
  EXPECT_EQ(window().debug_button_counts(), (std::array<size_t, 3>{0, 0, 0}));
}

TEST_F(TilePaletteWindowTest, ListsGroupsByKind) {
  instantiate_window();
  select(map_id_);
  EXPECT_TRUE(widget("vbox.body")->get_as<bool>("visible"_key, false));
  EXPECT_EQ(window().debug_button_counts(), (std::array<size_t, 3>{2, 2, 7}));
  EXPECT_NE(widget("vbox.target")->get_as<std::string>("text"_key, "").find("tilesets/t.tileset"), std::string::npos);
}

TEST_F(TilePaletteWindowTest, ClickSelectsTerrainBrush) {
  instantiate_window();
  select(map_id_);
  fire("vbox.body.terrains.g2", "clicked"_key);
  auto brush = ctx_->editor_manager->current_tile_brush();
  EXPECT_EQ(brush.kind, genie::tile_brush::kind_t::terrain);
  EXPECT_EQ(brush.id, 2);
  EXPECT_EQ(ctx_->editor_manager->current_tile_tool(), genie::tile_tool::brush);
  EXPECT_TRUE(widget("vbox.body.terrains.g2")->get_as<bool>("checked"_key, false));
}

TEST_F(TilePaletteWindowTest, ClickSelectsStampAndVariant) {
  instantiate_window();
  select(map_id_);
  auto stamps = widget("vbox.body.stamp");
  EXPECT_EQ(stamps->get_as<std::string>("items"_key, ""), "None\nwell\nhouse");
  dynamic chosen;
  chosen["value"_key] = int32_t{2};  // "house"
  fire("vbox.body.stamp", "changed"_key, chosen);
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush().kind, genie::tile_brush::kind_t::stamp);
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush().id, 4);
  EXPECT_EQ(ctx_->editor_manager->current_tile_tool(), genie::tile_tool::brush);
  EXPECT_EQ(stamps->get_as<int32_t>("value"_key, 0), 2);
  auto variant = widget("vbox.body.variant");
  EXPECT_TRUE(variant->get_as<bool>("visible"_key, false));
  EXPECT_EQ(variant->get_as<std::string>("items"_key, ""), "Random\nVariant 1\nVariant 2");
  dynamic p;
  p["value"_key] = int32_t{2};
  fire("vbox.body.variant", "changed"_key, p);
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush().variant, 1);
}

TEST_F(TilePaletteWindowTest, ExactModeListsTilesFilteredByGroup) {
  instantiate_window();
  select(map_id_);
  dynamic p;
  p["value"_key] = int32_t{1};  // "grass"
  fire("vbox.body.filter", "changed"_key, p);
  EXPECT_EQ(window().debug_button_counts()[2], 2u);
  fire("vbox.body.tiles.t3", "clicked"_key);
  auto brush = ctx_->editor_manager->current_tile_brush();
  EXPECT_EQ(brush.kind, genie::tile_brush::kind_t::tile);
  EXPECT_EQ(brush.id, 3);
}

TEST_F(TilePaletteWindowTest, TileSizeSliderResizesPreviews) {
  instantiate_window();
  select(map_id_);
  auto button = widget("vbox.body.tiles.t3");
  ASSERT_TRUE(button);
  EXPECT_EQ(button->get_as<int32_t>("width"_key, 0), 64);
  EXPECT_FLOAT_EQ(button->get_as<float>("icon_size"_key, 0.0f), 56.0f);

  dynamic p;
  p["value"_key] = int32_t{96};
  fire("vbox.body.preview_size", "changed"_key, p);
  for (const char* path : {"vbox.body.terrains.g2", "vbox.body.tiles.t3"}) {
    EXPECT_EQ(widget(path)->get_as<int32_t>("height"_key, 0), 96) << path;
    EXPECT_FLOAT_EQ(widget(path)->get_as<float>("icon_size"_key, 0.0f), 88.0f) << path;
  }
  EXPECT_EQ(widget("vbox.body.tiles.t3").get(), button.get()) << "resized in place";

  select(plain_id_);
  select(map_id_);
  EXPECT_EQ(widget("vbox.body.tiles.t3")->get_as<int32_t>("width"_key, 0), 96) << "kept across rebuilds";
}

TEST_F(TilePaletteWindowTest, ToolButtonsAndSize) {
  instantiate_window();
  select(map_id_);
  fire("vbox.body.tools.fill", "clicked"_key);
  EXPECT_EQ(ctx_->editor_manager->current_tile_tool(), genie::tile_tool::fill);
  EXPECT_TRUE(widget("vbox.body.tools.fill")->get_as<bool>("checked"_key, false));
  fire("vbox.body.tools.fill", "clicked"_key);  // toggles off
  EXPECT_EQ(ctx_->editor_manager->current_tile_tool(), genie::tile_tool::none);
  dynamic p;
  p["value"_key] = int32_t{4};
  fire("vbox.body.size", "changed"_key, p);
  EXPECT_EQ(ctx_->editor_manager->tile_brush_size(), 4);
}

TEST_F(TilePaletteWindowTest, RefreshesOnTilesetRevision) {
  instantiate_window();
  select(map_id_);
  with_context([&](genie::context& gs) {
    auto ts = std::dynamic_pointer_cast<genie::tileset_asset>(
        gs.asset_manager->find("tilesets/t.tileset", "TilesetAsset"_key));
    ts->add_group("sand", genie::tile_group_kind::Terrain);
  });
  // Scene-changed events are published by every command; send one directly.
  ctx_->event_manager->send("on_editor_scene_changed"_key, bison::key_t{0U}, nullptr);
  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  EXPECT_EQ(window().debug_button_counts()[0], 3u);
}

// ── Pages (spec/45_animated_tilemap) ─────────────────────────────────────────

TEST_F(TilePaletteWindowTest, PageBarAddsRenamesAndDeletesWithUndo) {
  instantiate_window();
  select(map_id_);
  auto map = [&](genie::context& gs) {
    genie::object* obj = genie::resolve_object(gs, genie::object_ref{"PaletteScene"_key, map_id_});
    return dynamic_cast<genie::tilemap_component*>(obj->find_component("TilemapComponent"_key));
  };
  with_context([&](genie::context& gs) { map(gs)->set_tiles({{0, 0}}, {1}); });

  fire("vbox.body.pages.duplicate", "clicked"_key);
  with_context([&](genie::context& gs) {
    EXPECT_EQ(map(gs)->page(), "page");
    EXPECT_EQ(map(gs)->get_tile({0, 0}), 1);
  });
  EXPECT_EQ(widget("vbox.body.pages.page")->get_as<std::string>("items"_key, ""), "(default)\npage");

  dynamic name;
  name["value"_key] = std::string{"walk"};
  fire("vbox.body.page_name", "changed"_key, name);
  with_context([&](genie::context& gs) { EXPECT_EQ(map(gs)->page(), "walk"); });

  fire("vbox.body.pages.remove", "clicked"_key);
  with_context([&](genie::context& gs) {
    EXPECT_EQ(map(gs)->page(), "");
    EXPECT_TRUE(map(gs)->page_names().empty());

    gs.editor_manager->undo(gs);  // the deletion, tiles included
    EXPECT_EQ(map(gs)->page(), "walk");
    EXPECT_EQ(map(gs)->get_tile({0, 0}), 1);
    gs.editor_manager->undo(gs);  // the rename
    gs.editor_manager->undo(gs);  // the duplication
    EXPECT_EQ(map(gs)->page(), "");
    EXPECT_TRUE(map(gs)->page_names().empty());
  });
}

TEST_F(TilePaletteWindowTest, AFlatOrthogonalMapOffersTheFacesUnlessSubdivided) {
  instantiate_window();
  genie::tilemap_component* map = nullptr;
  with_context([&](genie::context& gs) {
    gs.editor_manager->set_active_scene("PaletteScene"_key);
    map = dynamic_cast<genie::tilemap_component*>(
        genie::resolve_object(gs, {"PaletteScene"_key, map_id_})->find_component("TilemapComponent"_key));
  });
  select(plain_id_);
  select(map_id_);
  ASSERT_TRUE(widget("vbox.body.tools.wall")->get_as<bool>("visible"_key, false));
  fire("vbox.body.tools.wall", "clicked"_key);
  EXPECT_EQ(ctx_->editor_manager->current_tile_surface(), genie::tile_surface::wall);
  EXPECT_FALSE(map->has_structure()) << "picking a face writes nothing";

  // A subdivided map takes floors of level 0 only (spec/57 DESIGN 3.1).
  (*map)["cell_divisions"_key] = 2;
  select(plain_id_);
  select(map_id_);
  EXPECT_FALSE(widget("vbox.body.tools.wall")->get_as<bool>("visible"_key, true));
}

TEST_F(TilePaletteWindowTest, RampDirectionAndEdges) {
  instantiate_window();
  select(map_id_);
  auto& em = *ctx_->editor_manager;
  auto change = [&](const std::string& path, auto value) {
    dynamic payload;
    payload["value"_key] = value;
    fire(path, "changed"_key, std::move(payload));
  };

  EXPECT_FALSE(em.tile_ramp_rise()) << "the view's direction";
  change("vbox.body.ramp_rise", int32_t{2});
  EXPECT_EQ(em.tile_ramp_rise(), genie::view_heading::east);
  change("vbox.body.ramp_rise", int32_t{0});
  EXPECT_FALSE(em.tile_ramp_rise());

  EXPECT_FALSE(em.show_tile_edges());
  EXPECT_TRUE(widget("vbox.body.edges")->get_as<bool>("visible"_key, false));
  change("vbox.body.edges", true);
  EXPECT_TRUE(em.show_tile_edges());
  EXPECT_TRUE(widget("vbox.body.edges")->get_as<bool>("value"_key, false));

  // A key pressed over a view reaches the panel.
  em.set_tile_ramp_rise(genie::view_heading::east);
  em.notify_view_changed();
  ctx_->event_manager->dispatch({genie::editor_manager::kViewChannel});
  EXPECT_EQ(widget("vbox.body.ramp_rise")->get_as<int32_t>("value"_key, 0), 2);
}

// ── Buildings (spec/75_buildings/DESIGN.md section 6) ────────────────────────

TEST_F(TilePaletteWindowTest, BuildingsAreChosenVariedAndTurned) {
  instantiate_window();
  select(map_id_);
  auto& em = *ctx_->editor_manager;
  EXPECT_TRUE(widget("vbox.body.buildings")->get_as<bool>("visible"_key, false));
  EXPECT_FALSE(widget("vbox.body.buildings.turn")->get_as<bool>("visible"_key, true));
  EXPECT_FALSE(widget("vbox.body.tiles.t9")) << "its tiles are no single tiles";
  EXPECT_EQ(widget("vbox.body.buildings.list.b5")->get_as<std::string>("tooltip"_key, ""),
      "tower: 2 x 3 cells, 4 levels\nNo pictures: drawn as blocks");

  fire("vbox.body.buildings.list.b5", "clicked"_key);
  EXPECT_EQ(em.current_tile_brush(), (genie::tile_brush{genie::tile_brush::kind_t::building, 5, -1}));
  EXPECT_EQ(em.current_tile_tool(), genie::tile_tool::brush);
  EXPECT_TRUE(widget("vbox.body.buildings.list.b5")->get_as<bool>("checked"_key, false));
  EXPECT_TRUE(widget("vbox.body.buildings.turn")->get_as<bool>("visible"_key, false));

  fire("vbox.body.buildings.turn.right", "clicked"_key);
  EXPECT_EQ(em.current_tile_brush().turns, 1);
  EXPECT_EQ(widget("vbox.body.buildings.turn.facing")->get_as<std::string>("text"_key, ""), "Front: West");
  EXPECT_TRUE(widget("vbox.body.buildings.list.b5")->get_as<bool>("checked"_key, false));
  dynamic variant;
  variant["value"_key] = int32_t{2};
  fire("vbox.body.variant", "changed"_key, variant);
  EXPECT_EQ(em.current_tile_brush().variant, 1);
  EXPECT_EQ(em.current_tile_brush().turns, 1) << "another look, turned alike";
  fire("vbox.body.buildings.turn.left", "clicked"_key);
  fire("vbox.body.buildings.turn.left", "clicked"_key);
  EXPECT_EQ(em.current_tile_brush().turns, 3);
}

TEST_F(TilePaletteWindowTest, ANewBuildingGoesIntoTheTilesetsSource) {
  const auto src = std::filesystem::temp_directory_path() / "genie_palette_new_building";
  std::filesystem::remove_all(src);
  std::filesystem::create_directories(src / "tilesets");
  const auto meta = src / "tilesets/t.meta";
  const std::string before = R"({"toolchain": "tileset", "terrains": [{"name": "grass"}]})";
  std::ofstream(meta) << before;
  ctx_->asset_manager->set_source_dir(src);
  const auto read = [&] {
    std::ifstream in(meta);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  };
  instantiate_window();
  select(map_id_);
  fire("vbox.body.buildings.tools.add", "clicked"_key);
  ASSERT_TRUE(widget("vbox.body.buildings.form")->get_as<bool>("visible"_key, false));
  const auto change = [&](const std::string& path, auto value) {
    dynamic payload;
    payload["value"_key] = value;
    fire("vbox.body.buildings.form." + path, "changed"_key, std::move(payload));
  };
  change("width", int32_t{3});
  change("depth", int32_t{2});
  change("levels", int32_t{4});
  // A name in use is refused, with a reason.
  change("name", std::string{"tower"});
  fire("vbox.body.buildings.form.create", "clicked"_key);
  EXPECT_EQ(read(), before);
  EXPECT_TRUE(widget("vbox.body.buildings.note")->get_as<bool>("visible"_key, false));
  EXPECT_TRUE(widget("vbox.body.buildings.form")->get_as<bool>("visible"_key, false));

  change("name", std::string{"inn"});
  fire("vbox.body.buildings.form.create", "clicked"_key);
  EXPECT_FALSE(widget("vbox.body.buildings.form")->get_as<bool>("visible"_key, true));
  const auto doc = nlohmann::json::parse(read());
  ASSERT_EQ(doc["buildings"].size(), 1U);
  EXPECT_EQ(doc["buildings"][0]["name"], "inn");
  EXPECT_EQ(doc["buildings"][0]["box"], nlohmann::json({3, 2, 4}));
  EXPECT_EQ(doc["buildings"][0]["color"].size(), 4U);
  EXPECT_EQ(doc["terrains"].size(), 1U);
  with_context([&](genie::context& gs) { EXPECT_TRUE(gs.editor_manager->undo(gs)); });
  EXPECT_EQ(read(), before);
  std::filesystem::remove_all(src);
}

// ── Blocks mode (spec/71_block_shapes/DESIGN.md section 7) ───────────────────

TEST_F(TilePaletteWindowTest, TheBlocksModeShowsItsOwnControls) {
  instantiate_window();
  select(map_id_);
  auto& em = *ctx_->editor_manager;
  const auto shown = [&](const char* path) {
    return widget(std::string{"vbox.body."} + path)->get_as<bool>("visible"_key, true);
  };
  const auto change = [&](const std::string& path, auto value) {
    dynamic payload;
    payload["value"_key] = value;
    fire("vbox.body.blocks." + path, "changed"_key, std::move(payload));
  };
  EXPECT_TRUE(shown("mode"));
  EXPECT_FALSE(shown("blocks"));
  EXPECT_TRUE(shown("tiles"));
  fire("vbox.body.mode.blocks", "clicked"_key);
  EXPECT_TRUE(em.blocks_mode());
  EXPECT_EQ(em.current_tile_tool(), genie::tile_tool::brush);
  EXPECT_TRUE(shown("blocks"));
  EXPECT_FALSE(shown("tiles"));
  EXPECT_FALSE(shown("tools.wall"));

  change("height", int32_t{4});
  change("on_surface", false);
  change("recolor", true);
  change("collision", int32_t{3});
  change("show_tiles", true);
  fire("vbox.body.blocks.turn.right", "clicked"_key);
  fire("vbox.body.blocks.turn.flip", "clicked"_key);
  const genie::block_brush brush = em.current_block_brush();
  EXPECT_EQ(brush.height, 4);
  EXPECT_FALSE(brush.on_surface);
  EXPECT_TRUE(brush.recolor);
  EXPECT_EQ(brush.block.collision, genie::block_collision::none);
  EXPECT_EQ(brush.block.turns, 1);
  EXPECT_TRUE(brush.block.flipped);
  EXPECT_TRUE(em.show_block_tiles());

  fire("vbox.body.blocks.export.run", "clicked"_key);
  EXPECT_TRUE(shown("blocks.exported"));
  EXPECT_NE(widget("vbox.body.blocks.exported")->get_as<std::string>("text"_key, "").find("reference_tiles"),
      std::string::npos);

  fire("vbox.body.mode.tiles", "clicked"_key);
  EXPECT_FALSE(em.blocks_mode());
  EXPECT_TRUE(shown("tiles"));
  EXPECT_TRUE(shown("guides"));
}
