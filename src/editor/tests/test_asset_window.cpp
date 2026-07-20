// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/asset_window.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Mirrors src/editor/tests/test_hierarchy_window.cpp's tracking_server.
class tracking_server : public genie::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : genie::server(t, std::move(r)) {}

  std::mutex mtx;
  std::vector<genie::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    genie::server::on_session_created(s);
    std::lock_guard<std::mutex> lk(mtx);
    sessions.push_back(&static_cast<genie::context&>(s));
  }
};

// Finds the "__form_..." top-level root key in session.ui_objects (no dot --
// mirrors wish's own tests/test_file_dialog.cpp helper).
std::string find_form_root(const auto& objects) {
  for (const auto& [k, _] : objects) {
    if (k.rfind("__form_", 0) == 0 && k.find('.') == std::string::npos)
      return k;
  }
  return {};
}

// Real RMI client + genie::server over an in-process transport, with an
// AssetWindow instantiated -- mirrors HierarchyWindowTest/InspectorWindowTest.
// No scene is loaded (AssetWindow reads only the filesystem, never
// scene_manager/editor_manager).
class AssetWindowTest : public ::testing::Test {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    srv_ = std::make_unique<tracking_server>(transport_, std::make_unique<wish::null_renderer>());
    srv_->start();
    client_ = std::make_unique<client>(transport_.connect());
    client_->connect();
    {
      std::lock_guard<std::mutex> lk(srv_->mtx);
      ASSERT_EQ(srv_->sessions.size(), 1u);
      ctx_ = srv_->sessions[0];
    }
  }

  void TearDown() override {
    proxy_.reset();
    client_->disconnect();
    client_.reset();
    srv_->stop();
    srv_.reset();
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
    proxy_.emplace(client_->instantiate("genie"_key, "AssetWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = find_form_root(ctx_->ui_objects);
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

  memory_server_transport transport_;
  std::unique_ptr<tracking_server> srv_;
  std::unique_ptr<client> client_;
  std::optional<proxy_t> proxy_;
  std::string root_;
  genie::context* ctx_ = nullptr;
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
