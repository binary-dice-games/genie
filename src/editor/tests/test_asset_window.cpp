// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/asset_window.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_standalone_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// An AssetWindow instantiated -- mirrors HierarchyWindowTest/
// InspectorWindowTest, entirely in-process through genie::standalone
// (MIGRATION_PLAN.md step 9). No scene is loaded (AssetWindow reads only
// the filesystem, never scene_manager/editor_manager).
class AssetWindowTest : public test::GenieStandaloneTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void TearDown() override {
    proxy_.reset();
    test::GenieStandaloneTest::TearDown();
  }

  // Writes a file directly into the test session's sandboxed resource_dir --
  // AssetWindow scans this exact directory, so no upload/file_service round
  // trip is needed to set up a fixture.
  void write_file(const std::string& relative_path, const std::string& content = "x") {
    auto full = ctx_->resource_dir / relative_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full) << content;
  }

  // Instantiates AssetWindow (on_init() runs its first refresh_from_disk()
  // synchronously) -- called after any fixture files a test wants present
  // from the start are already written.
  void instantiate_window() {
    proxy_.emplace(sa_->instantiate("genie"_key, "AssetWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto id = widget_id(widget_path);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  // Number of tiles currently in the grid -- counts every ui_objects entry
  // under "<root>.vbox.grid.row<N>" ending in ".thumb", independent of row/
  // column position (robust to kTilesPerRow changing).
  size_t tile_count() const {
    std::string prefix = root_ + ".vbox.grid.row";
    std::string suffix = ".thumb";
    size_t n = 0;
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (!elem || path.rfind(prefix, 0) != 0)
        continue;
      if (path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
        ++n;
    }
    return n;
  }

  // Finds a tile's thumbnail element by its caption text (the tile's
  // filename) -- robust to sort order/position, unlike addressing by a
  // fixed row/column index.
  wish::ui_element_ptr find_thumb_for(const std::string& filename) const {
    std::string caption_suffix = ".caption";
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (!elem || path.size() < caption_suffix.size())
        continue;
      if (path.compare(path.size() - caption_suffix.size(), caption_suffix.size(), caption_suffix) != 0)
        continue;
      if (elem->get_as<std::string>("text"_key, "") != filename)
        continue;
      std::string thumb_path = path.substr(0, path.size() - caption_suffix.size()) + ".thumb";
      auto it = ctx_->ui_objects.find(thumb_path);
      return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
    }
    return {};
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

// ── Tree construction ────────────────────────────────────────────────────────

TEST_F(AssetWindowTest, InstantiationBuildsExpectedWindowTree) {
  instantiate_window();
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_refresh"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.grid"));
}

TEST_F(AssetWindowTest, EmptyResourceDirShowsNoTiles) {
  instantiate_window();
  EXPECT_EQ(tile_count(), 0u);
}

// ── Disk scan ─────────────────────────────────────────────────────────────────

TEST_F(AssetWindowTest, RefreshReflectsAFileWrittenBeforeInstantiation) {
  write_file("a.png");
  instantiate_window();
  EXPECT_EQ(tile_count(), 1u);
}

TEST_F(AssetWindowTest, RefreshButtonRescansAfterAFileIsAddedLater) {
  instantiate_window();
  ASSERT_EQ(tile_count(), 0u);

  write_file("late.png");
  fire("vbox.toolbar.btn_refresh", "clicked"_key);
  EXPECT_EQ(tile_count(), 1u);
}

TEST_F(AssetWindowTest, FilesUnderSubdirectoriesAreFoundToo) {
  write_file("textures/nested.png");
  instantiate_window();
  EXPECT_EQ(tile_count(), 1u);
  EXPECT_TRUE(find_thumb_for("nested.png"));
}

// ── Thumbnail resolution ─────────────────────────────────────────────────────

TEST_F(AssetWindowTest, ImageFileUsesItselfAsThumbnail) {
  write_file("tex.png");
  instantiate_window();

  auto thumb = find_thumb_for("tex.png");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Image"_key);
  EXPECT_EQ(thumb->get_as<std::string>("src"_key, ""), "tex.png");
}

TEST_F(AssetWindowTest, SidecarThumbnailIsUsedForANonImageAsset) {
  write_file("model.fbx");
  write_file("model.fbx.thumbnail.png");
  instantiate_window();

  auto thumb = find_thumb_for("model.fbx");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Image"_key);
  EXPECT_EQ(thumb->get_as<std::string>("src"_key, ""), "model.fbx.thumbnail.png");
}

TEST_F(AssetWindowTest, GenericIconIsUsedWhenNoThumbnailIsAvailable) {
  write_file("data.bin");
  instantiate_window();

  auto thumb = find_thumb_for("data.bin");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Button"_key);
  EXPECT_EQ(thumb->get_as<std::string>("label"_key, ""), "bin");
}

TEST_F(AssetWindowTest, ThumbnailSidecarFilesAreNeverListedAsTheirOwnRow) {
  write_file("model.fbx");
  write_file("model.fbx.thumbnail.png");
  instantiate_window();

  EXPECT_EQ(tile_count(), 1u); // model.fbx only -- the sidecar is not a row
  EXPECT_FALSE(find_thumb_for("model.fbx.thumbnail.png"));
}

// ── Drag payload ──────────────────────────────────────────────────────────────

TEST_F(AssetWindowTest, ImageTileCarriesTheExpectedDragTypeAndPayload) {
  write_file("tex.png");
  instantiate_window();

  auto thumb = find_thumb_for("tex.png");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_type"_key, ""), "GenieAsset");
  EXPECT_EQ(thumb->get_as<std::string>("drag_payload"_key, ""), "TextureAsset|tex.png");
}

TEST_F(AssetWindowTest, NonImageFileTileCarriesNoDragType) {
  write_file("data.bin");
  instantiate_window();

  auto thumb = find_thumb_for("data.bin");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_type"_key, ""), "");
}

// ── Stamped-widget concrete type ─────────────────────────────────────────────

// A dynamically stamped "HorizontalLayout" row must be a real
// wish::ui_horizontal_layout, not a type-sliced plain ui_element carrying
// only the CLASS field: wish's render_horizontal_layout() static_casts the
// node to ui_horizontal_layout and reads a member off it (align_field_),
// which is an out-of-bounds read -- and a hard crash -- on a plain
// ui_element. Regression test for that segfault on the first frame.
TEST_F(AssetWindowTest, StampedRowIsARealHorizontalLayout) {
  write_file("tex.png");
  instantiate_window();

  auto it = ctx_->ui_objects.find(root_ + ".vbox.grid.row0");
  ASSERT_NE(it, ctx_->ui_objects.end());
  ASSERT_TRUE(it->second);
  EXPECT_EQ(it->second->as<bison::key_t>(dynamic::CLASS), "HorizontalLayout"_key);
  EXPECT_NE(dynamic_cast<wish::ui_horizontal_layout*>(it->second.get()), nullptr);
}
