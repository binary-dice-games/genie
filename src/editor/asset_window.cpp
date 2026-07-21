// MIT License © 2026 Binary Dice Games
/// @file asset_window.cpp
/// @brief Implementation of the AssetWindow form.
#include "src/editor/asset_window.hpp"

#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Mirrors imgui_ui_renderer.cpp's own kImageExtensions list (wish's Image
// widget resolves the same set) -- duplicated here rather than shared
// because genie has no dependency on wish's imgui renderer internals, only
// on wish's public Image element contract.
const std::vector<std::string>& image_extensions() {
  static const std::vector<std::string> kExts{"png", "jpg", "jpeg", "bmp", "gif", "webp", "tga"};
  return kExts;
}

constexpr const char* kThumbnailSuffix = ".thumbnail.png";
constexpr int32_t kTilesPerRow = 4;
constexpr int32_t kThumbnailSize = 48;

// Mirrors wish's context.cpp: `populate_resource_dir()` always extracts
// wish's own embedded assets (icons, fonts, the web renderer's static
// files) to `resource_dir / "res"`, for every session, regardless of
// whether this window is even instantiated. Without this exclusion every
// fresh session's Asset window would show ~20 tiles of wish-internal
// engine resources before the user ever adds a single asset of their own.
// wish has no public constant for this reserved name (just the "res"
// literal in context.cpp) -- duplicated here the same way image_extensions()
// above duplicates wish's Image-widget extension list, since genie depends
// only on wish's public contracts, not its internals.
constexpr const char* kEmbeddedResourceDirName = "res";

std::string lowercase(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool has_suffix(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool under_embedded_resource_dir(const std::string& rel_path) {
  return rel_path == kEmbeddedResourceDirName ||
         rel_path.rfind(std::string(kEmbeddedResourceDirName) + "/", 0) == 0;
}

std::string extension_of(const std::string& filename) {
  auto dot = filename.find_last_of('.');
  return dot == std::string::npos ? std::string{} : filename.substr(dot + 1);
}

// pos_x/pos_y placed below app/main.cpp's demo viewport + TransformToolbar
// (20,20 / 20,110) so the three don't default to overlapping (see
// hierarchy_window.cpp's own ImGuiCond_FirstUseEver comment).
constexpr const char* kAssetWindowLayout = R"({
  "type": "Window",
  "title": "Assets",
  "width": 640, "height": 220,
  "pos_x": 20, "pos_y": 650,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "toolbar": {
          "type": "HorizontalLayout",
          "spacing": 8.0,
          "children": {
            "btn_refresh": { "type": "Button", "label": "Refresh", "width": 90 }
          }
        },
        "grid": { "type": "VerticalLayout" }
      }
    }
  }
})";

} // namespace

// ── asset_window ─────────────────────────────────────────────────────────────

asset_window::asset_window(dynamic&& base) : form(std::move(base)) {}

// ── on_init ───────────────────────────────────────────────────────────────────

void asset_window::on_init() {
  internal_root_key_ = next_available_key("__form_asset_window_");
  auto tree = wish::import_json(kAssetWindowLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.toolbar.btn_refresh", [&](const auto& e) { btn_refresh_id_ = wish_id_of(e); });
  tree.with("vbox.grid", [&](const auto& e) { grid_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  refresh_from_disk(static_cast<context&>(sess()));
}

// ── Disk scan -> tile grid ───────────────────────────────────────────────────

void asset_window::refresh_from_disk(context& gs) {
  entries_.clear();

  std::error_code ec;
  auto it = std::filesystem::recursive_directory_iterator(
      gs.resource_dir, std::filesystem::directory_options::skip_permission_denied, ec);
  const auto end = std::filesystem::recursive_directory_iterator();
  for (; !ec && it != end; it.increment(ec)) {
    if (!it->is_regular_file(ec))
      continue;

    auto rel = std::filesystem::relative(it->path(), gs.resource_dir, ec);
    if (ec)
      continue;
    std::string rel_path = rel.generic_string();
    if (has_suffix(rel_path, kThumbnailSuffix))
      continue; // a sidecar, not its own asset row
    if (under_embedded_resource_dir(rel_path))
      continue; // wish's own embedded icons/fonts/web assets, not a user asset

    asset_entry entry;
    entry.relative_path = rel_path;
    entry.filename = it->path().filename().string();

    std::string ext = lowercase(extension_of(entry.filename));
    bool is_image = std::find(image_extensions().begin(), image_extensions().end(), ext) != image_extensions().end();
    if (is_image) {
      entry.thumbnail_src = rel_path;
      entry.drag_class = "TextureAsset";
    } else {
      std::string sidecar = rel_path + kThumbnailSuffix;
      if (std::filesystem::exists(gs.resource_dir / sidecar))
        entry.thumbnail_src = sidecar;
      // No assignable asset kind for a non-image file this iteration --
      // entry.drag_class stays empty (see the class doc comment).
    }
    entries_.push_back(std::move(entry));
  }

  std::sort(entries_.begin(), entries_.end(),
            [](const asset_entry& a, const asset_entry& b) { return a.relative_path < b.relative_path; });

  rebuild_grid(gs);
}

wish::ui_element_ptr asset_window::stamp_widget(context& gs, key_t klass, const std::string& path) {
  wish::ui_element_ptr elem{dynamic::instantiate("wish"_key, klass)};
  auto& c = ctx();
  key_t id = rmi::shared::generate_id();
  c.put_object(id, elem);
  elem["__wish_id"_key] = id;
  dynamic_widget_ids_.push_back(id);
  gs.ui_objects[path] = elem;
  dynamic_widget_paths_.push_back(path);
  return elem;
}

void asset_window::rebuild_grid(context& gs) {
  auto* children_p = grid_ptr_->findField<dynamic_ptr>("children"_key);
  if (!children_p)
    return;
  auto& children = *children_p;
  children->clear();

  // Erase the previous rebuild's dynamic widgets before creating fresh ones
  // -- see dynamic_widget_ids_/dynamic_widget_paths_'s doc comments (same
  // two-registration requirement hierarchy_window/inspector_window use).
  auto& c = ctx();
  for (key_t old_id : dynamic_widget_ids_)
    c.objects.erase(old_id.id);
  dynamic_widget_ids_.clear();
  for (const auto& old_path : dynamic_widget_paths_)
    gs.ui_objects.erase(old_path);
  dynamic_widget_paths_.clear();

  const auto total = static_cast<int32_t>(entries_.size());
  const int32_t num_rows = total == 0 ? 0 : (total + kTilesPerRow - 1) / kTilesPerRow;

  for (int32_t r = 0; r < num_rows; ++r) {
    std::string row_path = internal_root_key_ + ".vbox.grid.row" + std::to_string(r);
    auto row = stamp_widget(gs, "HorizontalLayout"_key, row_path);
    auto row_children = dynamic_ptr{key_t{0U}, {}};

    int32_t row_start = r * kTilesPerRow;
    int32_t row_end = std::min(row_start + kTilesPerRow, total);
    for (int32_t i = row_start; i < row_end; ++i) {
      const auto& entry = entries_[static_cast<size_t>(i)];
      int32_t col = i - row_start;
      std::string tile_path = row_path + ".tile" + std::to_string(col);

      auto tile = stamp_widget(gs, "VerticalLayout"_key, tile_path);
      auto tile_children = dynamic_ptr{key_t{0U}, {}};

      wish::ui_element_ptr thumb;
      if (!entry.thumbnail_src.empty()) {
        thumb = stamp_widget(gs, "Image"_key, tile_path + ".thumb");
        (*thumb)["src"_key] = entry.thumbnail_src;
        (*thumb)["width"_key] = kThumbnailSize;
        (*thumb)["height"_key] = kThumbnailSize;
      } else {
        // No image and no thumbnail sidecar -- generic placeholder showing
        // the extension (see the class doc comment; no icon-image pipeline
        // exists in genie today).
        thumb = stamp_widget(gs, "Button"_key, tile_path + ".thumb");
        std::string ext = lowercase(extension_of(entry.filename));
        (*thumb)["label"_key] = ext.empty() ? "?" : ext;
        (*thumb)["width"_key] = kThumbnailSize;
        (*thumb)["height"_key] = kThumbnailSize;
      }
      if (!entry.drag_class.empty()) {
        (*thumb)["drag_type"_key] = std::string{"GenieAsset"};
        (*thumb)["drag_payload"_key] = entry.drag_class + "|" + entry.relative_path;
      }
      (*tile_children)[size_t{0}] = dynamic_ptr{thumb};

      auto caption = stamp_widget(gs, "Label"_key, tile_path + ".caption");
      (*caption)["text"_key] = entry.filename;
      (*tile_children)[size_t{1}] = dynamic_ptr{caption};

      (*tile)["children"_key] = tile_children;
      (*row_children)[static_cast<size_t>(col)] = dynamic_ptr{tile};
    }

    (*row)["children"_key] = row_children;
    (*children)[static_cast<size_t>(r)] = dynamic_ptr{row};
  }
  grid_ptr_->refresh_children_order();
}

// ── Event routing ─────────────────────────────────────────────────────────────

void asset_window::on_event(key_t widget_id, key_t event_name, const dynamic&) {
  // Mirrors transform_toolbar::on_event()'s locked-scope pattern: this form
  // has no editor_manager subscriptions, so refresh_from_disk() (a purely
  // local disk rescan) never needs to publish/drain a channel -- no
  // dispatch() call after the lock releases, unlike hierarchy_window/
  // inspector_window.
  auto sess = wish::context_wlock{*sync_ctx_};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (widget_id == btn_refresh_id_ && event_name == "clicked"_key)
    refresh_from_disk(gs);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_asset_window() {
  auto proto = dynamic_ptr{"AssetWindow"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("AssetWindow"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Unity-Project-Window-style asset browser: thumbnails every file under "
                        "the session's sandboxed resource directory, draggable onto a compatible "
                        "Inspector field to set it. See src/editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<asset_window>("genie"_key, "AssetWindow"_key));
}

} // namespace bdg::genie
