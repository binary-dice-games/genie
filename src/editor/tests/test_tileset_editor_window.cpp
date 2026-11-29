// MIT License © 2026 Binary Dice Games

#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/editor/tileset_editor_window.hpp"
#include "src/server/genie_context.hpp"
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

/// A tileset over an atlas with grass/water full tiles, the 14
/// edge-grass-water-NN transitions, and a 2x1 sliced "hut".
class TilesetEditorTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto dir = ctx_->resource_dir;
    std::filesystem::create_directories(dir / "textures");
    std::filesystem::create_directories(dir / "tilesets");
    std::string images = R"({"name": "tile-grass", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
      {"name": "tile-water", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16},
      {"name": "hut@0,0", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16, "slice": {"source": "hut", "col": 0, "row": 0, "cols": 2, "rows": 1}},
      {"name": "hut@1,0", "page": 0, "x": 48, "y": 0, "w": 16, "h": 16, "slice": {"source": "hut", "col": 1, "row": 0, "cols": 2, "rows": 1}})";
    for (int bits = 1; bits <= 14; ++bits)
      images += ", {\"name\": \"edge-grass-water-" + std::string(bits < 10 ? "0" : "") + std::to_string(bits) +
          "\", \"page\": 0, \"x\": 0, \"y\": 16, \"w\": 16, \"h\": 16}";
    std::ofstream(dir / "textures/t.atlas") << "{\"page_size\": 64, \"channels\": {\"albedo\": 1}, \"images\": [" << images << "]}";
    std::ofstream(dir / "tilesets/t.tileset") << R"({"atlas": "textures/t.atlas", "grid": {"tile_size": [16, 16]},
      "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"}],
      "tiles": [{"id": 1, "image": "tile-grass", "group": 1}, {"id": 2, "image": "tile-water", "group": 2}]})";
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  void instantiate_window() {
    proxy_.emplace(client_->instantiate("genie"_key, "TilesetEditorWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  genie::tileset_editor_window& window() {
    return dynamic_cast<genie::tileset_editor_window&>(*ctx_->top_level_handlers.find(root_)->second);
  }

  wish::ui_element_ptr widget(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it == ctx_->ui_objects.end() ? wish::ui_element_ptr{} : it->second;
  }

  void fire(const std::string& path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto w = widget(path);
    ASSERT_TRUE(w) << path;
    ctx_->top_level_handlers.find(root_)->second->on_event((*w)["__wish_id"_key].as<bison::key_t>(), event_name,
        std::move(payload));
  }

  void change(const std::string& path, int32_t value) {
    dynamic p;
    p["value"_key] = value;
    fire(path, "changed"_key, p);
  }

  void change(const std::string& path, const std::string& value) {
    dynamic p;
    p["value"_key] = value;
    fire(path, "changed"_key, p);
  }

  void open_tileset() {
    instantiate_window();
    auto params = dynamic_ptr{bison::key_t{0U}, {}};
    (*params)["path"_key] = std::string{"tilesets/t.tileset"};
    ctx_->event_manager->send(genie::tile_palette_window::kEditTilesetChannel, bison::key_t{0U}, params);
    ctx_->event_manager->dispatch({genie::tile_palette_window::kEditTilesetChannel});
    ASSERT_EQ(window().path(), "tilesets/t.tileset");
  }

  genie::tileset_asset& ts() {
    return *dynamic_cast<genie::tileset_asset*>(
        ctx_->asset_manager->find("tilesets/t.tileset", "TilesetAsset"_key).get());
  }

  /// The tileset as saved on disk.
  genie::tileset_definition on_disk() {
    std::ifstream in(ctx_->resource_dir / "tilesets/t.tileset");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    genie::tileset_definition def;
    std::string error;
    EXPECT_TRUE(genie::parse_tileset(text, def, error)) << error;
    return def;
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

TEST_F(TilesetEditorTest, EditTilesetCommandUndoRestoresDefinition) {
  open_tileset();
  auto before = ts().definition();
  ASSERT_TRUE(genie::edit_tileset(*ctx_, "tilesets/t.tileset", "Add Group",
      [](genie::tileset_asset& t) { t.add_group("sand", genie::tile_group_kind::Terrain); }));
  EXPECT_EQ(ts().definition().groups.size(), 3u);
  EXPECT_EQ(on_disk().groups.size(), 3u);  // saved
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(ts().definition(), before);
  EXPECT_EQ(on_disk().groups.size(), 2u);
}

TEST_F(TilesetEditorTest, EditTilesetCommandRedoReappliesAndBumpsRevision) {
  open_tileset();
  genie::edit_tileset(*ctx_, "tilesets/t.tileset", "Add Group",
      [](genie::tileset_asset& t) { t.add_group("sand", genie::tile_group_kind::Terrain); });
  ctx_->editor_manager->undo(*ctx_);
  int32_t rev = ts().revision();
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_EQ(ts().definition().groups.size(), 3u);
  EXPECT_GT(ts().revision(), rev);
}

TEST_F(TilesetEditorTest, NoOpEditRecordsNothing) {
  open_tileset();
  EXPECT_FALSE(genie::edit_tileset(*ctx_, "tilesets/t.tileset", "Nothing", [](genie::tileset_asset&) {}));
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(TilesetEditorTest, AddImageAddsFullTileToSelectedTerrain) {
  open_tileset();
  fire("vbox.tabs.terrains.list.g2.name", "changed"_key);  // select "water"
  change("vbox.tabs.terrains.images.image", 1);              // "tile-water" (sorted names)
  // image_names() is sorted: edge-..., hut@..., tile-grass, tile-water.
  change("vbox.tabs.terrains.images.image", 17);
  fire("vbox.tabs.terrains.images.add", "clicked"_key);
  ASSERT_EQ(ts().definition().tiles.size(), 3u);
  const auto& t = ts().definition().tiles.back();
  EXPECT_EQ(t.image, "tile-water");
  EXPECT_EQ(t.group, 2);
  EXPECT_EQ(ts().candidates({2, 2, 2, 2}).size(), 2u);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(TilesetEditorTest, TransitionTemplateMatchesGrid) {
  open_tileset();
  change("vbox.tabs.transitions.a", 0);
  change("vbox.tabs.transitions.b", 1);
  EXPECT_EQ(window().debug_template_slots(), (std::pair<size_t, size_t>{16, 14}));
  fire("vbox.tabs.transitions.fill", "clicked"_key);
  EXPECT_EQ(window().debug_template_slots(), (std::pair<size_t, size_t>{16, 0}));
  EXPECT_TRUE(ts().has_transition(1, 2));
}

TEST_F(TilesetEditorTest, AssignImageToSlotSetsCorners) {
  open_tileset();
  change("vbox.tabs.transitions.a", 0);
  change("vbox.tabs.transitions.b", 1);
  fire("vbox.tabs.transitions.slots.s5", "changed"_key);  // TL + BR water
  change("vbox.tabs.terrains.images.image", 4);             // edge-grass-water-05
  fire("vbox.tabs.transitions.assign", "clicked"_key);
  const auto& c = ts().candidates({2, 1, 2, 1});
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(ts().tile(c[0].id)->image, "edge-grass-water-05");
}

TEST_F(TilesetEditorTest, StampFromSlicesCreatesGroup) {
  open_tileset();
  change("vbox.tabs.stamps.slices.source", 0);  // "hut"
  fire("vbox.tabs.stamps.slices.add", "clicked"_key);
  const genie::tile_group& g = ts().definition().groups.back();
  EXPECT_EQ(g.kind, genie::tile_group_kind::Stamp);
  EXPECT_EQ(g.size, (std::array<int32_t, 2>{2, 1}));
  ASSERT_EQ(g.variants.size(), 1u);
  EXPECT_NE(g.variants[0][0], 0);
  change("vbox.tabs.stamps.anchor_x", 1);
  EXPECT_EQ(ts().definition().groups.back().anchor[0], 1);
}

TEST_F(TilesetEditorTest, PropertyEditIsUndoable) {
  open_tileset();
  fire("vbox.tabs.terrains.list.g2.name", "changed"_key);  // select "water"
  // The collision combo is the first value row.
  change("vbox.tabs.properties.values.v0.value", 2);  // Full
  EXPECT_EQ(ts().collision(2), genie::tile_collision::Full);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(ts().collision(2), genie::tile_collision::None);
  // nav_cost (third row) takes typed text.
  change("vbox.tabs.properties.values.v2.value", std::string{"3.5"});
  EXPECT_EQ(ts().property(2, "nav_cost"), genie::tile_property_value{3.5f});
  change("vbox.tabs.properties.values.v2.value", std::string{"not a number"});
  EXPECT_EQ(ts().property(2, "nav_cost"), genie::tile_property_value{3.5f});
}

TEST_F(TilesetEditorTest, AddCustomProperty) {
  open_tileset();
  change("vbox.tabs.properties.add.name", std::string{"damage"});
  change("vbox.tabs.properties.add.type", 1);  // int
  fire("vbox.tabs.properties.add.add", "clicked"_key);
  ASSERT_NE(ts().property_def("damage"), nullptr);
  EXPECT_EQ(ts().property_def("damage")->type, genie::tile_property_type::Int);
  EXPECT_NE(on_disk().schema.size(), 0u);
}

TEST_F(TilesetEditorTest, CreateTilesetWritesEmptyTileset) {
  instantiate_window();
  change("vbox.new.path", std::string{"tilesets/fresh.tileset"});
  change("vbox.new.atlas", 0);  // textures/t.atlas
  change("vbox.new.grid", 2);   // hex pointy
  fire("vbox.new.create", "clicked"_key);
  EXPECT_TRUE(std::filesystem::exists(ctx_->resource_dir / "tilesets/fresh.tileset"));
  EXPECT_EQ(window().path(), "tilesets/fresh.tileset");
  auto* fresh = dynamic_cast<genie::tileset_asset*>(
      ctx_->asset_manager->find("tilesets/fresh.tileset", "TilesetAsset"_key).get());
  ASSERT_NE(fresh, nullptr);
  EXPECT_EQ(fresh->definition().grid.orientation, genie::tile_orientation::Hexagonal);
  EXPECT_EQ(fresh->definition().atlas, "textures/t.atlas");
}

TEST_F(TilesetEditorTest, SelectingTilesetAssetOpensIt) {
  instantiate_window();
  with_context([](genie::context& gs) { gs.editor_manager->select_asset("TilesetAsset", "tilesets/t.tileset"); });
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  EXPECT_EQ(window().path(), "tilesets/t.tileset");
}

TEST_F(TilesetEditorTest, SaveRejectsPathOutsideSandbox) {
  instantiate_window();
  change("vbox.new.path", std::string{"../escape.tileset"});
  change("vbox.new.atlas", 0);
  fire("vbox.new.create", "clicked"_key);
  EXPECT_TRUE(window().path().empty());
  EXPECT_FALSE(std::filesystem::exists(ctx_->resource_dir.parent_path() / "escape.tileset"));
}
