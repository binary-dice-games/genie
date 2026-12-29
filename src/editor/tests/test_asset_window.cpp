// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/asset_preview_scene.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/render/png_encode.hpp"
#include "src/editor/png_tag.hpp"
#include "tests/bake_fixture.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/asset_window.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/info_commands.hpp"
#include "src/editor/package_commands.hpp"
#include "src/events/event_manager.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/scene.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>
#include <imgui_internal.h>

#include "src/rmi/rmi.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <iterator>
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

// An AssetWindow instantiated -- mirrors HierarchyWindowTest/
// InspectorWindowTest: instantiated over RMI against a headless
// genie::server (GenieSessionTest). No scene is loaded (AssetWindow reads only
// the filesystem, never scene_manager/editor_manager).
class AssetWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  // Writes a file directly into the test session's sandboxed resource_dir --
  // AssetWindow scans this exact directory, so no upload/file_service round
  // trip is needed to set up a fixture.
  void write_file(const std::string& relative_path, const std::string& content = "x") {
    auto full = ctx_->resource_dir / relative_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary) << content;  // some fixtures are PNGs
  }

  // Instantiates AssetWindow (on_init() runs its first refresh_from_disk()
  // synchronously) -- called after any fixture files a test wants present
  // from the start are already written.
  void instantiate_window() {
    proxy_.emplace(client_->instantiate("genie"_key, "AssetWindow"_key).get());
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

  // The disk is scanned on a worker thread: waits until the panel shows it.
  void wait_for_scan() {
    auto* window = dynamic_cast<genie::asset_window*>(ctx_->top_level_handlers.at(root_));
    ASSERT_NE(window, nullptr);
    for (int i = 0; i < 1000 && window->scanning(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_FALSE(window->scanning());
  }

  void refresh() {
    fire("vbox.toolbar.btn_refresh", "clicked"_key);
    wait_for_scan();
  }

  // Path of the widget next to the thumbnail of @p filename, e.g. ".menu".
  std::string beside_thumb(const std::string& filename, const std::string& name) const {
    const auto thumb = find_thumb_for(filename);
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (thumb && elem == thumb)
        return path.substr(root_.size() + 1, path.size() - root_.size() - 1 - std::string(".thumb").size()) + name;
    return {};
  }

  // Number of file tiles in the current view -- every ".thumb" under the
  // wrapping grid that isn't a folder (a file's caption is a Selectable, a
  // folder's a plain Label).
  size_t tile_count() const {
    std::string prefix = root_ + ".vbox.body.files.grid.t";
    std::string suffix = ".thumb";
    size_t n = 0;
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (!elem || path.rfind(prefix, 0) != 0)
        continue;
      if (path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0)
        continue;
      auto cap = ctx_->ui_objects.find(path.substr(0, path.size() - suffix.size()) + ".caption");
      if (cap != ctx_->ui_objects.end() && cap->second && cap->second->class_key() == "Selectable"_key)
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
      // The renderer ellipsizes long captions; the tooltip has the full path
      // (first line: a described asset adds its description below).
      std::string tip = elem->get_as<std::string>("tooltip"_key, "");
      tip = tip.substr(0, tip.find('\n'));
      const bool tip_matches = tip.size() >= filename.size() &&
          tip.compare(tip.size() - filename.size(), filename.size(), filename) == 0 &&
          (tip.size() == filename.size() || tip[tip.size() - filename.size() - 1] == '/');
      if (elem->get_as<std::string>("text"_key, "") != filename && !tip_matches)
        continue;
      std::string thumb_path = path.substr(0, path.size() - caption_suffix.size()) + ".thumb";
      auto it = ctx_->ui_objects.find(thumb_path);
      return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
    }
    return {};
  }

  // Navigates the tile view into @p folder via its folder tile (or the
  // breadcrumb/tree, which share the same handler).
  void open_folder(const std::string& folder) {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(root_ + ".vbox.body.files.grid.t", 0) == 0 && elem->class_key() == "Button"_key &&
          elem->get_as<std::string>("tooltip"_key, "") == folder) {
        fire(path.substr(root_.size() + 1), "clicked"_key);
        return;
      }
    ADD_FAILURE() << "no folder tile for " << folder;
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
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.search"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.body.folders"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.body.files.grid"));
  EXPECT_EQ(ctx_->ui_objects.at(root_ + ".vbox.body.files.grid")->class_key(), "WrapLayout"_key);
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
  refresh();
  EXPECT_EQ(tile_count(), 1u);
}

TEST_F(AssetWindowTest, FilesUnderSubdirectoriesAreFoundToo) {
  write_file("textures/nested.png");
  instantiate_window();
  EXPECT_EQ(tile_count(), 0u) << "the root shows the textures folder, not its files";
  open_folder("textures");
  EXPECT_EQ(tile_count(), 1u);
  EXPECT_TRUE(find_thumb_for("nested.png"));
}

// ── Thumbnail resolution ─────────────────────────────────────────────────────

TEST_F(AssetWindowTest, ImageFileUsesItselfAsThumbnail) {
  write_file("tex.png");
  instantiate_window();

  auto thumb = find_thumb_for("tex.png");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Button"_key);
  EXPECT_EQ(thumb->get_as<std::string>("icon"_key, ""), "tex.png");
}

TEST_F(AssetWindowTest, SidecarThumbnailIsUsedForANonImageAsset) {
  write_file("model.fbx");
  write_file("model.fbx.thumbnail.png");
  instantiate_window();

  auto thumb = find_thumb_for("model.fbx");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Button"_key);
  EXPECT_EQ(thumb->get_as<std::string>("icon"_key, ""), "model.fbx.thumbnail.png");
}

TEST_F(AssetWindowTest, GenericIconIsUsedWhenNoThumbnailIsAvailable) {
  write_file("data.bin");
  instantiate_window();

  auto thumb = find_thumb_for("data.bin");
  ASSERT_TRUE(thumb);
  // The file type's icon on a clickable tile (no thumbnail of its own).
  EXPECT_EQ(thumb->as<bison::key_t>(dynamic::CLASS), "Button"_key);
  EXPECT_EQ(thumb->get_as<std::string>("icon"_key, ""), genie::wish_icon("file"));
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

TEST_F(AssetWindowTest, AnimFilesAreListedAndDraggable) {
  write_file("animations/Hero.anim", "{}");
  instantiate_window();
  open_folder("animations");

  auto thumb = find_thumb_for("Hero.anim");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_type"_key, ""), "GenieAsset");
  EXPECT_EQ(thumb->get_as<std::string>("drag_payload"_key, ""), "AnimationAsset|animations/Hero.anim");
}

TEST_F(AssetWindowTest, EffectsAreListedWithoutTheirCompiledPasses) {
  write_file("postfx/crt.postfx", "{}");
  write_file("postfx/crt.main.frag.spv");
  write_file("postfx/crt.main.frag.glsl");
  instantiate_window();
  open_folder("postfx");

  EXPECT_EQ(tile_count(), 1u);
  auto thumb = find_thumb_for("crt.postfx");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_payload"_key, ""), "PostEffectAsset|postfx/crt.postfx");
}

TEST_F(AssetWindowTest, SpriteShadersAreListedWithoutTheirCompiledFiles) {
  write_file("shaders/tint.shader", "{}");
  write_file("shaders/tint.frag.spv");
  write_file("shaders/tint.frag.glsl");
  write_file("shaders/loose.frag.glsl");
  instantiate_window();
  open_folder("shaders");

  EXPECT_EQ(tile_count(), 2u);
  EXPECT_TRUE(find_thumb_for("tint.shader"));
  EXPECT_TRUE(find_thumb_for("loose.frag.glsl"));
}

TEST_F(AssetWindowTest, EffectsAndShadersRequestAThumbnailUnlessItIsCurrent) {
  const auto tagged = [](int version) {
    const std::vector<uint8_t> pixel(4, 255);
    const auto png = genie::tag_png(
        genie::encode_png_rgba(pixel.data(), 1, 1, 4), "genie:asset_preview", std::to_string(version));
    return std::string(png.begin(), png.end());
  };
  const auto base = [](const std::string& path) {
    return genie::test::baked_postfx(R"({"prelude_version": 1, "base": ")" + path + "\"}");
  };
  write_file("tint.shader", "{}");
  write_file("missing.postfx", "{}");
  write_file("current.postfx", "{}");
  write_file("current.postfx.thumbnail.png", tagged(genie::kAssetPreviewVersion));
  write_file("other_version.postfx", "{}");
  write_file("other_version.postfx.thumbnail.png", tagged(genie::kAssetPreviewVersion + 1));
  write_file("older.postfx", "{}");
  write_file("older.postfx.thumbnail.png", tagged(genie::kAssetPreviewVersion));
  write_file("preset.postfx", base("older.postfx"));
  write_file("preset.postfx.thumbnail.png", tagged(genie::kAssetPreviewVersion));
  // The file of "older" (and so the base of "preset") was written last.
  const auto now = std::filesystem::file_time_type::clock::now();
  std::filesystem::last_write_time(ctx_->resource_dir / "older.postfx", now + std::chrono::hours(1));
  instantiate_window();

  ASSERT_TRUE(ctx_->thumbnails);
  EXPECT_TRUE(ctx_->thumbnails->requested("tint.shader"));
  EXPECT_TRUE(ctx_->thumbnails->requested("missing.postfx"));
  EXPECT_FALSE(ctx_->thumbnails->requested("current.postfx"));
  EXPECT_TRUE(ctx_->thumbnails->requested("other_version.postfx"));
  EXPECT_TRUE(ctx_->thumbnails->requested("older.postfx"));
  EXPECT_TRUE(ctx_->thumbnails->requested("preset.postfx"));
}

TEST_F(AssetWindowTest, ClickingAnAnimTileSelectsItForTheInspector) {
  write_file("animations/Hero.anim", "{}");
  instantiate_window();
  open_folder("animations");

  auto thumb = find_thumb_for("Hero.anim");
  ASSERT_TRUE(thumb);
  auto h = ctx_->top_level_handlers.find(root_);
  ASSERT_NE(h, ctx_->top_level_handlers.end());
  h->second->on_event((*thumb)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});

  auto picked = ctx_->editor_manager->current_asset();
  ASSERT_TRUE(picked.has_value());
  EXPECT_EQ(picked->first, "AnimationAsset");
  EXPECT_EQ(picked->second, "animations/Hero.anim");
}

// The renderer cuts a caption by its measured width, so the window hands it
// the whole name and the cell's width.
TEST_F(AssetWindowTest, CaptionsKeepTheWholeNameForTheRendererToEllipsize) {
  const std::string name = "a_very_long_font_file_name_indeed.ttf";
  write_file("fonts/" + name, "x");
  instantiate_window();
  open_folder("fonts");

  wish::ui_element_ptr caption;
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (elem && path.size() > 8 && path.compare(path.size() - 8, 8, ".caption") == 0 &&
        elem->get_as<std::string>("tooltip"_key, "") == "fonts/" + name)
      caption = elem;
  ASSERT_TRUE(caption);
  EXPECT_EQ(caption->get_as<std::string>("label"_key, ""), name);
  EXPECT_TRUE(caption->get_as<bool>("ellipsis"_key, false));
  EXPECT_GT(caption->get_as<float>("width"_key, 0.0f), 0.0f);
}

TEST_F(AssetWindowTest, ClickingACaptionSelectsTheFileAndFontsAreDraggable) {
  write_file("fonts/Face.ttf", "x");
  instantiate_window();
  open_folder("fonts");

  auto thumb = find_thumb_for("Face.ttf");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_payload"_key, ""), "FontAsset|fonts/Face.ttf");

  // The caption sits next to the thumb under the same tile box.
  const std::string caption_path = [&] {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (elem && path.size() > 8 && path.compare(path.size() - 8, 8, ".caption") == 0 &&
          elem->get_as<std::string>("tooltip"_key, "") == "fonts/Face.ttf")
        return path;
    return std::string{};
  }();
  ASSERT_FALSE(caption_path.empty());
  EXPECT_FALSE(ctx_->ui_objects.at(caption_path)->get_as<bool>("selected"_key, true));
  auto h = ctx_->top_level_handlers.find(root_);
  ASSERT_NE(h, ctx_->top_level_handlers.end());
  dynamic payload;
  payload["selected"_key] = true;
  h->second->on_event((*ctx_->ui_objects.at(caption_path))["__wish_id"_key].as<bison::key_t>(), "changed"_key, std::move(payload));
  EXPECT_TRUE(ctx_->ui_objects.at(caption_path)->get_as<bool>("selected"_key, false));
  // Every asset type opens in the Inspector.
  auto asset = ctx_->editor_manager->current_asset();
  ASSERT_TRUE(asset.has_value());
  EXPECT_EQ(asset->first, "FontAsset");
  EXPECT_EQ(asset->second, "fonts/Face.ttf");
}

TEST_F(AssetWindowTest, ClickingAnIconTileOfAnyTypeSelectsItForTheInspector) {
  write_file("sounds/hit.wav", "x");
  instantiate_window();
  open_folder("sounds");
  auto thumb = find_thumb_for("hit.wav");
  ASSERT_TRUE(thumb);
  auto h = ctx_->top_level_handlers.find(root_);
  ASSERT_NE(h, ctx_->top_level_handlers.end());
  h->second->on_event((*thumb)["__wish_id"_key].as<bison::key_t>(), "clicked"_key, dynamic{});
  auto asset = ctx_->editor_manager->current_asset();
  ASSERT_TRUE(asset.has_value());
  EXPECT_EQ(asset->first, "SoundAsset");
  EXPECT_EQ(asset->second, "sounds/hit.wav");
}

TEST_F(AssetWindowTest, ShowInExplorerTargetsTheSourceFileOrTheBakedFile) {
  namespace fs = std::filesystem;
  write_file("fonts/Face.ttf", "x");
  // No source directory: the baked file itself.
  EXPECT_EQ(genie::asset_source_location(*ctx_, "fonts/Face.ttf", ""), ctx_->resource_dir / "fonts/Face.ttf");
  // A missing file falls back to the folder.
  EXPECT_EQ(genie::asset_source_location(*ctx_, "fonts/None.ttf", "fonts"), ctx_->resource_dir / "fonts");

  auto src = fs::temp_directory_path() / "genie_reveal_src";
  fs::remove_all(src);
  fs::create_directories(src / "fonts");
  std::ofstream(src / "fonts/Face-Regular.ttf") << "x";
  std::ofstream(src / "fonts/Face.meta")
      << R"({"toolchain": "font", "sources": [{"role": "font", "path": "Face-Regular.ttf"}]})";
  ctx_->asset_manager->set_source_dir(src);
  EXPECT_EQ(genie::asset_source_location(*ctx_, "fonts/Face.ttf", ""), src / "fonts" / "Face-Regular.ttf");
  fs::remove_all(src);
}

TEST_F(AssetWindowTest, TheAssetProcessorsOwnFilesAreNotListed) {
  write_file("a.txt");
  write_file(".genie_asset_cache.json");
  write_file(".genie_import_cache.json");
  write_file(".genie_import/assets/textures/staged.png");
  instantiate_window();
  EXPECT_EQ(tile_count(), 1u);
}

TEST_F(AssetWindowTest, RebuildWithoutASourceDirectoryDoesNothing) {
  write_file("a.txt", "x");
  instantiate_window();
  fire("vbox.toolbar.rebuild.all", "clicked"_key); // no source dir/processor: logs, no crash
  EXPECT_TRUE(find_thumb_for("a.txt"));
}

TEST_F(AssetWindowTest, AssetsAwaitingABakeAreMarkedAndOfferBakeChanges) {
  write_file("fx/glow.shader");
  write_file("fx/glow.meta.source", "v2"); // stands in for the source .meta
  instantiate_window();
  auto button = [&] { return ctx_->ui_objects.at(root_ + ".vbox.toolbar.btn_bake"); };
  EXPECT_FALSE(button()->get_as<bool>("visible"_key, true));

  const auto meta = ctx_->resource_dir / "fx/glow.meta.source";
  std::filesystem::last_write_time(
      ctx_->resource_dir / "fx/glow.shader", std::filesystem::last_write_time(meta) - std::chrono::hours{1});
  ctx_->editor_manager->unbaked_assets().note_edit({"fx/glow.shader", meta, ctx_->resource_dir / "fx/glow.shader"}, "v1");
  refresh();
  EXPECT_TRUE(button()->get_as<bool>("visible"_key, false));
  open_folder("fx");
  auto marked = [&] {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (elem && elem->get_as<std::string>("text"_key, "") == "glow.shader")
        return !elem->get_as<std::string>("text_color"_key, "").empty();
    return false;
  };
  EXPECT_TRUE(marked());
}

// The search box sits after the breadcrumb: a rebuild that recreated the
// breadcrumb pushed the box out of the window for a frame, dropping focus.
TEST_F(AssetWindowTest, TypingInTheSearchBoxKeepsItFocused) {
  const std::string outer = "a_folder_with_a_long_name";
  const std::string inner = outer + "/another_long_folder_name";
  write_file(inner + "/hero.png");
  instantiate_window();
  open_folder(outer);
  open_folder(inner);
  auto window = ctx_->ui_objects.at(root_);
  (*window)["width"_key] = int32_t{1200};
  (*window)["height"_key] = int32_t{500};

  ImGuiContext* imgui = ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(1280.0f, 720.0f);
  io.DeltaTime = 1.0f / 60.0f;
  unsigned char* pixels;
  int w, h;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  io.Fonts->SetTexID(ImTextureID{1});
  {
    wish::imgui_renderer renderer;
    // One frame, then the events it raised, as the server's loop does. Under
    // the session's lock, or that loop takes the events and runs their
    // handlers on its own thread, which rebuild the tree being drawn.
    auto frame = [&] {
      decltype(ctx_->pending_events) events;
      renderer.begin_frame();
      with_context([&](genie::context& gs) {
        wish::detail::current_context = &gs;
        for (const auto& [key, top] : gs.top_level_objects)
          if (top) {
            gs.current_top_level_key = key;
            renderer.render_session(*top, gs);
          }
        wish::detail::current_context = nullptr;
        events = std::move(gs.pending_events);
        gs.pending_events.clear();
      });
      renderer.end_frame();
      for (auto& e : events)
        if (auto handler = ctx_->top_level_handlers.find(root_); handler != ctx_->top_level_handlers.end())
          handler->second->on_event(e.id, e.event_name, std::move(e.payload));
    };
    for (int i = 0; i < 4; ++i)
      frame();
    const ImGuiWindow* box = nullptr;
    for (const ImGuiWindow* win : GImGui->Windows)
      if (std::string{win->Name}.find("toolbar.search") != std::string::npos)
        box = win;
    ASSERT_NE(box, nullptr);
    io.AddMousePosEvent(box->Pos.x + 20.0f, box->Pos.y + box->Size.y * 0.5f);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    const ImGuiID focused = GImGui->ActiveId;
    ASSERT_NE(focused, 0u) << "clicking the box focuses it";
    for (char c : std::string{"he"}) {
      io.AddInputCharacter(static_cast<unsigned int>(c));
      for (int i = 0; i < 3; ++i)
        frame();
      EXPECT_EQ(GImGui->ActiveId, focused) << "after typing " << c;
    }
    EXPECT_EQ((*ctx_->ui_objects.at(root_ + ".vbox.toolbar.search"))["value"_key].as<std::string>(), "he");
  }
  ImGui::DestroyContext(imgui);
}

TEST_F(AssetWindowTest, NonImageFileTileCarriesNoDragType) {
  write_file("data.bin");
  instantiate_window();

  auto thumb = find_thumb_for("data.bin");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<std::string>("drag_type"_key, ""), "");
}

// ── Folders, search, tile size ───────────────────────────────────────────────

TEST_F(AssetWindowTest, FoldersNavigateAndTheBreadcrumbLeadsBack) {
  write_file("top.png");
  write_file("sub/nested.png");
  instantiate_window();
  EXPECT_TRUE(find_thumb_for("top.png"));
  EXPECT_FALSE(find_thumb_for("nested.png")) << "only the current folder's files";

  open_folder("sub");
  EXPECT_TRUE(find_thumb_for("nested.png"));
  EXPECT_FALSE(find_thumb_for("top.png"));
  // Breadcrumb: Assets > sub; its first crumb goes back to the root.
  fire("vbox.toolbar.crumbs.c0", "clicked"_key);
  EXPECT_TRUE(find_thumb_for("top.png"));
}

// spec/64_directional_sprites/DESIGN.md section 7.
TEST_F(AssetWindowTest, ADirectionSetIsOneEntryWithItsImagesInside) {
  genie::test::write_baked_atlas(ctx_->resource_dir / "art.atlas", R"({"page_size": 64, "channels": {"albedo": 1}, "images": [
      {"name": "chair", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8},
      {"name": "tree-down", "page": 0, "x": 8, "y": 0, "w": 8, "h": 8},
      {"name": "tree-right", "page": 0, "x": 16, "y": 0, "w": 8, "h": 8},
      {"name": "hero_walk-down_01", "page": 0, "x": 0, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-down", "frame": 1},
      {"name": "hero_walk-up_01", "page": 0, "x": 8, "y": 8, "w": 8, "h": 8, "anim": "hero_walk-up", "frame": 1}]})");
  instantiate_window();
  open_folder("art.atlas");
  EXPECT_EQ(tile_count(), 1u) << "only the chair is an image of its own";
  auto tree = find_thumb_for("tree");
  ASSERT_TRUE(tree);
  EXPECT_EQ(tree["drag_type"_key].as<std::string>(), "GenieAsset");
  EXPECT_EQ(tree["drag_payload"_key].as<std::string>(), "AtlasImage|art.atlas#tree");
  auto walk = find_thumb_for("hero_walk");
  ASSERT_TRUE(walk);
  EXPECT_EQ(walk->get_as<std::string>("drag_payload"_key, ""), "") << "an animation is no sprite image";

  for (const auto& [path, elem] : ctx_->ui_objects)
    if (elem == tree) {
      fire(path.substr(root_.size() + 1), "clicked"_key);
      break;
    }
  EXPECT_EQ(tile_count(), 2u);
  EXPECT_TRUE(find_thumb_for("tree-right"));
}

TEST_F(AssetWindowTest, SearchListsMatchesFromEveryFolder) {
  write_file("a/hero.png");
  write_file("b/hero_back.png");
  write_file("b/villain.png");
  instantiate_window();
  dynamic payload;
  payload["value"_key] = std::string{"HERO"};
  fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  EXPECT_EQ(tile_count(), 2u);
  EXPECT_TRUE(find_thumb_for("hero_back.png"));
}

TEST_F(AssetWindowTest, TileSizeSliderResizesThumbnails) {
  write_file("tex.png");
  instantiate_window();
  dynamic payload;
  payload["value"_key] = int32_t{100};
  fire("vbox.toolbar.size", "changed"_key, std::move(payload));
  auto thumb = find_thumb_for("tex.png");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<int32_t>("width"_key, 0), 100);
}

// Type and folder icons must keep filling the tile after the view is rebuilt.
TEST_F(AssetWindowTest, IconsKeepTheTileSizeAcrossRebuilds) {
  write_file("data.bin");
  write_file("sub/other.bin");
  instantiate_window();
  auto thumb = find_thumb_for("data.bin");
  ASSERT_TRUE(thumb);
  EXPECT_EQ(thumb->get_as<int32_t>("width"_key, 0), 128);
  EXPECT_FLOAT_EQ(thumb->get_as<float>("icon_size"_key, 0.0f), 120.0f);

  dynamic payload;
  payload["value"_key] = int32_t{80};
  fire("vbox.toolbar.size", "changed"_key, std::move(payload));
  open_folder("sub");
  thumb = find_thumb_for("other.bin");
  ASSERT_TRUE(thumb);
  EXPECT_FLOAT_EQ(thumb->get_as<float>("icon_size"_key, 0.0f), 72.0f);

  fire("vbox.toolbar.crumbs.c0", "clicked"_key);
  size_t folders = 0;
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (elem && path.rfind(root_ + ".vbox.body.files.grid.t", 0) == 0 && elem->class_key() == "Button"_key &&
        elem->get_as<std::string>("tooltip"_key, "") == "sub") {
      EXPECT_FLOAT_EQ(elem->get_as<float>("icon_size"_key, 0.0f), 72.0f);
      ++folders;
    }
  EXPECT_EQ(folders, 1u);
}

// Dragging the slider fires `changed` every step; the tiles must be resized
// in place (not recreated), or the thumbnails flicker while dragging.
TEST_F(AssetWindowTest, TileSizeSliderKeepsTheSameWidgets) {
  write_file("tex.png");
  instantiate_window();
  auto before = find_thumb_for("tex.png");
  ASSERT_TRUE(before);
  for (int32_t size : {70, 80, 90}) {
    dynamic payload;
    payload["value"_key] = size;
    fire("vbox.toolbar.size", "changed"_key, std::move(payload));
  }
  auto after = find_thumb_for("tex.png");
  ASSERT_TRUE(after);
  EXPECT_EQ(after.get(), before.get());
  EXPECT_EQ(after->get_as<int32_t>("width"_key, 0), 90);
}

TEST_F(AssetWindowTest, EngineIconFoldersAreNotListed) {
  write_file("genie/icons/light.png");
  write_file("res/icons/x.png");
  instantiate_window();
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".vbox.body.folders", 0) == 0)
      EXPECT_NE(elem->get_as<std::string>("label"_key, ""), "genie");
}

// ── Stamped-widget concrete type ─────────────────────────────────────────────

// A dynamically stamped "HorizontalLayout" row must be a real
// wish::ui_horizontal_layout, not a type-sliced plain ui_element carrying
// only the CLASS field: wish's render_horizontal_layout() static_casts the
// node to ui_horizontal_layout and reads a member off it (align_field_),
// which is an out-of-bounds read -- and a hard crash -- on a plain
// ui_element. Regression test for that segfault on the first frame.
TEST_F(AssetWindowTest, StampedTileIsARealVerticalLayoutWithAWidth) {
  write_file("tex.png");
  instantiate_window();

  auto it = ctx_->ui_objects.find(root_ + ".vbox.body.files.grid.t0");
  ASSERT_NE(it, ctx_->ui_objects.end());
  ASSERT_TRUE(it->second);
  EXPECT_EQ(it->second->as<bison::key_t>(dynamic::CLASS), "VerticalLayout"_key);
  EXPECT_GT(it->second->get_as<float>("width"_key, 0.0f), 0.0f) << "WrapLayout needs each tile's width";
}

// ── Rebuilding the view ──────────────────────────────────────────────────────

TEST_F(AssetWindowTest, RefreshKeepsTheWidgetsOfWhatIsStillListed) {
  write_file("b.png");
  write_file("d.bin");
  write_file("gone.png");
  write_file("sub/x.png");
  instantiate_window();
  const auto b = find_thumb_for("b.png");
  const auto d = find_thumb_for("d.bin");
  const auto gone = widget_id(beside_thumb("gone.png", ".thumb"));
  const auto folder = ctx_->ui_objects.at(root_ + ".vbox.body.folders.n1");

  write_file("a.png"); // before the others, so they move
  write_file("early/y.png");
  write_file("d.bin.thumbnail.png");
  std::filesystem::remove(ctx_->resource_dir / "gone.png");
  refresh();
  EXPECT_EQ(tile_count(), 3u);
  EXPECT_TRUE(find_thumb_for("a.png"));
  EXPECT_FALSE(find_thumb_for("gone.png"));
  EXPECT_EQ(find_thumb_for("b.png").get(), b.get());
  EXPECT_EQ(find_thumb_for("d.bin").get(), d.get());
  EXPECT_EQ(d->get_as<std::string>("icon"_key, ""), "d.bin.thumbnail.png") << "kept, but brought up to date";
  EXPECT_EQ(ctx_->ui_objects.at(root_ + ".vbox.body.folders.n2").get(), folder.get()) << "\"early\" is before it";
  EXPECT_EQ(folder->get_as<std::string>("label"_key, ""), "sub");
  EXPECT_EQ(ctx_->objects.count(gone.id), 0u);

  // The grid shows two folders and three files, in this order.
  std::vector<std::string> names;
  const auto& grid = ctx_->ui_objects.at(root_ + ".vbox.body.files.grid");
  grid->for_each_child_ordered([&](bison::key_t, wish::ui_element& box) {
    box.for_each_child_ordered([&](bison::key_t, wish::ui_element& child) {
      if (child.class_key() == "Label"_key || child.class_key() == "Selectable"_key)
        names.push_back(child.get_as<std::string>("text"_key, ""));
    });
  });
  EXPECT_EQ(names, (std::vector<std::string>{"early", "sub", "a.png", "b.png", "d.bin"}));
}

TEST_F(AssetWindowTest, LeavingAFolderDropsItsTiles) {
  write_file("sub/x.png");
  write_file("top.png");
  instantiate_window();
  const size_t widgets = ctx_->ui_objects.size();
  const size_t objects = ctx_->objects.size();
  for (int i = 0; i < 3; ++i) {
    open_folder("sub");
    fire("vbox.toolbar.crumbs.c0", "clicked"_key);
  }
  EXPECT_EQ(ctx_->ui_objects.size(), widgets);
  EXPECT_EQ(ctx_->objects.size(), objects);
}

TEST_F(AssetWindowTest, FoldersTheUserOpenedStayOpen) {
  write_file("a/deep/x.png");
  write_file("b/y.png");
  instantiate_window();
  auto a = ctx_->ui_objects.at(root_ + ".vbox.body.folders.n1");
  ASSERT_EQ(a->get_as<std::string>("label"_key, ""), "a");
  EXPECT_FALSE(a->get_as<bool>("open"_key, true));
  (*a)["open"_key] = true; // as the renderer does for a click on the arrow
  open_folder("b");
  EXPECT_TRUE(a->get_as<bool>("open"_key, false));
  refresh();
  EXPECT_TRUE(a->get_as<bool>("open"_key, false));
}

TEST_F(AssetWindowTest, ATileMenuIsFilledWhenItOpens) {
  namespace fs = std::filesystem;
  const auto src = fs::temp_directory_path() / "genie_tile_menu_src";
  fs::remove_all(src);
  fs::create_directories(src);
  std::ofstream(src / "one.meta") << R"({"toolchain": "copy", "sources": [{"role": "file", "path": "one.png"}]})";
  std::ofstream(src / "one.png") << "x";
  ctx_->asset_manager->set_source_dir(src);
  write_file("one.png");
  write_file("two.png");
  instantiate_window();
  const std::string one = beside_thumb("one.png", ".menu");
  const std::string two = beside_thumb("two.png", ".menu");
  EXPECT_TRUE(ctx_->ui_objects.at(root_ + "." + one)->get_as<bool>("lazy"_key, false));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + "." + one + ".rename.name"));

  fire(one, "opening"_key);
  const auto name = ctx_->ui_objects.at(root_ + "." + one + ".rename.name");
  EXPECT_EQ(name->get_as<std::string>("value"_key, ""), "one");
  refresh(); // e.g. a thumbnail was finished
  EXPECT_EQ(ctx_->ui_objects.at(root_ + "." + one + ".rename.name").get(), name.get()) << "the open menu is kept";

  fire(two, "opening"_key);
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + "." + one + ".rename.name")) << "one menu at a time";
  EXPECT_FALSE(ctx_->ui_objects.at(root_ + "." + one)->has_children());

  fire(one, "opening"_key);
  fire(one + ".delete.confirm", "clicked"_key);
  wait_for_scan();
  EXPECT_FALSE(fs::exists(ctx_->resource_dir / "one.png"));
  EXPECT_FALSE(find_thumb_for("one.png"));
  EXPECT_TRUE(find_thumb_for("two.png"));
  fs::remove_all(src);
}

// ── Agent info (spec/31): tooltip and search ─────────────────────────────────

TEST_F(AssetWindowTest, DescribedAssetsShowTheirInfoInTheTooltipAndAreFoundBySearch) {
  namespace fs = std::filesystem;
  auto src = fs::temp_directory_path() / "genie_info_src";
  fs::remove_all(src);
  fs::create_directories(src / "textures");
  std::ofstream(src / "ship.meta") << "{}";
  std::ofstream(src / "ship.info")
      << R"({"format":1,"description":"A pirate galleon","tags":["theme:pirate"],"authored_by":"human"})";
  ctx_->asset_manager->set_source_dir(src);
  write_file("ship.png");
  write_file("plain.png");
  instantiate_window();
  auto ship = find_thumb_for("ship.png");
  ASSERT_TRUE(ship);
  const std::string tip = ship->get_as<std::string>("tooltip"_key, "");
  EXPECT_NE(tip.find("A pirate galleon"), std::string::npos) << tip;
  EXPECT_NE(tip.find("theme:pirate"), std::string::npos) << tip;
  auto plain = find_thumb_for("plain.png");
  ASSERT_TRUE(plain);
  EXPECT_EQ(plain->get_as<std::string>("tooltip"_key, "").find("Tags:"), std::string::npos);

  dynamic payload;
  payload["value"_key] = std::string{"galleon"}; // by description
  fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  EXPECT_TRUE(find_thumb_for("ship.png"));
  EXPECT_FALSE(find_thumb_for("plain.png"));
  dynamic tag;
  tag["value"_key] = std::string{"pirate"}; // by tag
  fire("vbox.toolbar.search", "changed"_key, std::move(tag));
  EXPECT_TRUE(find_thumb_for("ship.png"));

  // An edited description (the Inspector's command, or its undo) is shown.
  ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::set_asset_info_command>(
      src / "ship.info", R"({"format":1,"description":"A sloop","authored_by":"human"})", "ship.png"));
  ctx_->event_manager->dispatch({genie::set_asset_info_command::kInfoChannel});
  wait_for_scan();
  EXPECT_FALSE(find_thumb_for("ship.png")) << "no longer tagged as searched for";
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  ctx_->event_manager->dispatch({genie::set_asset_info_command::kInfoChannel});
  wait_for_scan();
  EXPECT_TRUE(find_thumb_for("ship.png"));
  fs::remove_all(src);
}

// ── Packages (spec/36_asset_packages step 9) ─────────────────────────────────

namespace {

/// @brief Packages `core` (startup), `sfx` and `music` declared in a source
///        directory; baked files of each plus `misc/loose.png` in no
///        package; scene "Demo" loaded and edited, linking nothing.
class AssetWindowPackagesTest : public AssetWindowTest {
 protected:
  bdg::genie::testing::scratch_dir dir;

  void SetUp() override {
    AssetWindowTest::SetUp();
    std::string cache = R"({"entries": [)";
    bool first = true;
    for (const auto& [package, file] : {std::pair{"core", "core/logo.png"}, std::pair{"sfx", "sfx/beep.png"},
                                        std::pair{"music", "music/theme.png"}}) {
      dir.write(std::string("assets/") + package + "/" + package + ".package.meta", "{}");
      write_file(file);
      cache += std::string(first ? "" : ",") + R"({"meta_path": ")" + package + R"(/x.meta", "signature": "0", )" +
          R"("outputs": [")" + file + R"("]})";
      first = false;
    }
    dir.write(std::string("resources/") + genie::toolchains::kAssetCacheFileName, cache + "]}");
    std::filesystem::create_directories(dir.path / "assets/misc");
    write_file("misc/loose.png");
    genie::project proj;
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.startup_package = "core";
    ctx_->package_manager->configure(proj);
    ctx_->asset_manager->set_source_dir(proj.assets_dir);

    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    std::filesystem::create_directories(ctx_->resource_dir / "levels");
    sc->save("levels/demo.scene", ctx_->resource_dir);
    ctx_->scene_manager->load("levels/demo.scene", "Demo"_key);
    ctx_->editor_manager->set_active_scene("Demo"_key);
  }

  /// @brief Lists every file (search matches all paths with a '.').
  void search_all() {
    dynamic payload;
    payload["value"_key] = std::string{"."};
    fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  }
  std::string tooltip_of(const std::string& filename) const {
    auto thumb = find_thumb_for(filename);
    return thumb ? thumb->get_as<std::string>("tooltip"_key, "") : std::string{};
  }
  genie::scene& demo() { return *ctx_->scene_manager->find("Demo"_key); }
};

} // namespace

TEST_F(AssetWindowPackagesTest, ListsOnlyTheEditedScenesVisibleSet) {
  instantiate_window();
  search_all();
  EXPECT_TRUE(find_thumb_for("logo.png")) << "the startup package is always visible";
  EXPECT_FALSE(find_thumb_for("beep.png")) << "sfx is not linked";
  EXPECT_FALSE(find_thumb_for("theme.png"));
  EXPECT_NE(tooltip_of("loose.png").find("Not packaged"), std::string::npos);

  // Linking a package (any UI, here a command) lists its files.
  ctx_->editor_manager->execute(*ctx_, genie::set_scene_packages_command::link(*ctx_, "Demo"_key, "sfx"));
  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  search_all();
  EXPECT_TRUE(find_thumb_for("beep.png"));
  EXPECT_FALSE(find_thumb_for("theme.png"));
}

TEST_F(AssetWindowPackagesTest, AllPackagesShowsUnlinkedFilesAndLinkPackageLinksThem) {
  instantiate_window();
  dynamic all;
  all["value"_key] = 1;
  fire("vbox.toolbar.packages", "changed"_key, std::move(all));
  search_all();
  ASSERT_TRUE(find_thumb_for("beep.png"));
  EXPECT_NE(tooltip_of("beep.png").find("Package \"sfx\" (not linked"), std::string::npos);

  // Selecting it offers Link "sfx"; the link is one undo step.
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".vbox.body.files.grid.t", 0) == 0 && elem->class_key() == "Selectable"_key &&
        elem->get_as<std::string>("tooltip"_key, "") == "sfx/beep.png") {
      fire(path.substr(root_.size() + 1), "changed"_key);
      break;
    }
  auto link = ctx_->ui_objects.find(root_ + ".vbox.toolbar.btn_link_package");
  ASSERT_NE(link, ctx_->ui_objects.end());
  EXPECT_TRUE(link->second->get_as<bool>("visible"_key, false));
  EXPECT_EQ(link->second->get_as<std::string>("label"_key, ""), "Link \"sfx\"");
  fire("vbox.toolbar.btn_link_package", "clicked"_key);
  EXPECT_EQ(demo().packages(), (std::vector<std::string>{"sfx"}));
  EXPECT_FALSE(link->second->get_as<bool>("visible"_key, true));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(demo().packages().empty());
}

TEST_F(AssetWindowPackagesTest, PackageFoldersShowThePackageIcon) {
  instantiate_window();
  bool core_icon = false;
  for (const auto& [path, elem] : ctx_->ui_objects)
    if (path.rfind(root_ + ".vbox.body.files.grid.t", 0) == 0 && elem->class_key() == "Button"_key &&
        elem->get_as<std::string>("tooltip"_key, "").rfind("core\n", 0) == 0)
    {
      core_icon = elem->get_as<std::string>("icon"_key, "") == genie::genie_icon("package");
      // The folder is the package's draggable reference.
      EXPECT_EQ(elem->get_as<std::string>("drag_type"_key, ""), "GenieAsset");
      EXPECT_EQ(elem->get_as<std::string>("drag_payload"_key, ""), "AssetPackage|core");
    }
  EXPECT_TRUE(core_icon);

}


// ── Imports (spec/65_import_pipeline) ────────────────────────────────────────

#ifndef _WIN32 // the stand-in processor is a shell script

namespace {

/// A project with an imported atlas "textures/hero" and a stand-in for the
/// asset processor that writes down its arguments.
class AssetWindowImportTest : public AssetWindowTest {
 protected:
  void SetUp() override {
    AssetWindowTest::SetUp();
    source_ = ctx_->resource_dir.parent_path() / (ctx_->resource_dir.filename().string() + "_src");
    std::filesystem::create_directories(source_ / "textures");
    std::ofstream(source_ / "textures/hero.meta")
        << R"({"import": {"importer": "aseprite", "sources": ["hero.aseprite"]}, "toolchain": "texture_atlas",
               "sources": [{"role": "images", "path": "hero"}]})";
    std::ofstream(source_ / "textures/other.meta")
        << R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "other"}]})";
    const auto processor = source_ / "processor.sh";
    std::ofstream(processor) << "#!/bin/sh\necho \"$@\" >> '" << (source_ / "calls").string() << "'\n";
    std::filesystem::permissions(processor, std::filesystem::perms::owner_all);
    ctx_->asset_manager->set_source_dir(source_);
    ctx_->asset_manager->set_processor_path(processor);
    write_file("textures/hero.png");
    write_file("textures/other.png");
  }
  void TearDown() override {
    AssetWindowTest::TearDown();
    std::error_code ec;
    std::filesystem::remove_all(source_, ec);
  }

  // The arguments of the one processor run, once it ended; "" if none did.
  std::string call() {
    for (int i = 0; i < 1000; ++i) {
      std::ifstream in(source_ / "calls");
      const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      if (!text.empty() && text.back() == '\n') {
        std::filesystem::remove(source_ / "calls");
        return text;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return {};
  }

  void select(const std::string& file) {
    fire("vbox.toolbar.search", "changed"_key, [&] {
      dynamic p;
      p["value"_key] = file;
      return p;
    }());
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(root_ + ".vbox.body.files.grid.t", 0) == 0 && elem->class_key() == "Selectable"_key) {
        fire(path.substr(root_.size() + 1), "changed"_key);
        return;
      }
    ADD_FAILURE() << "no tile for " << file;
  }

  std::filesystem::path source_;
};

} // namespace

TEST_F(AssetWindowImportTest, StaleImportsRunOnceWhenTheEditorOpens) {
  ctx_->asset_manager->set_import_on_open(true);
  instantiate_window();
  const std::string args = call();
  EXPECT_NE(args.find("--assets_dir="), std::string::npos) << args;
  EXPECT_EQ(args.find("--force"), std::string::npos) << "only what is stale: " << args;
  EXPECT_FALSE(ctx_->asset_manager->take_import_on_open());
}

TEST_F(AssetWindowImportTest, RefreshBakesAndListsAnAssetAddedToTheSources) {
  instantiate_window();
  // The stand-in bakes the asset that was added while the editor was open.
  const auto baked = ctx_->resource_dir / "textures/added.png";
  std::ofstream(source_ / "processor.sh") << "#!/bin/sh\necho x > '" << baked.string()
                                          << "'\necho '[genie-asset-processor] baked textures/added.meta'\n"
                                          << "echo \"$@\" >> '"
                                          << (source_ / "calls").string() << "'\n";
  fire("vbox.toolbar.btn_refresh", "clicked"_key);
  const std::string args = call();
  EXPECT_NE(args.find("--assets_dir="), std::string::npos) << args;
  EXPECT_EQ(args.find("--force"), std::string::npos) << "only what is stale: " << args;
  EXPECT_EQ(args.find("--only_"), std::string::npos) << "the whole tree: " << args;

  dynamic search;
  search["value"_key] = std::string{"added.png"};
  fire("vbox.toolbar.search", "changed"_key, std::move(search));
  EXPECT_TRUE(wait_until([&](genie::context&) { return static_cast<bool>(find_thumb_for("added.png")); }));
}

TEST_F(AssetWindowImportTest, ReimportSelectedForcesTheImportOfThatAsset) {
  instantiate_window();
  select("hero.png");
  fire("vbox.toolbar.rebuild.reimport", "clicked"_key);
  const std::string args = call();
  EXPECT_NE(args.find("--force_imports --only_meta=textures/hero.meta"), std::string::npos) << args;
  EXPECT_EQ(args.find("--overwrite_edits"), std::string::npos) << args;
}

TEST_F(AssetWindowImportTest, ReimportOfAnAssetThatWasNotImportedRunsNothing) {
  instantiate_window();
  select("other.png");
  fire("vbox.toolbar.rebuild.reimport", "clicked"_key);
  // The next run is accepted, and the only one.
  fire("vbox.toolbar.rebuild.selected", "clicked"_key);
  const std::string args = call();
  EXPECT_NE(args.find("--force --only_meta=textures/other.meta"), std::string::npos) << args;
  EXPECT_EQ(args.find("--force_imports"), std::string::npos) << args;
}

TEST_F(AssetWindowImportTest, DiscardingEditsPassesTheFlag) {
  EXPECT_FALSE(genie::asset_window::reimport(*ctx_, "textures/hero.meta", true)) << "no panel is open";
  instantiate_window();
  EXPECT_TRUE(genie::asset_window::reimport(*ctx_, "textures/hero.meta", true));
  const std::string args = call();
  EXPECT_NE(args.find("--force_imports --only_meta=textures/hero.meta --overwrite_edits"), std::string::npos) << args;
}

#endif // _WIN32
