// MIT License © 2026 Binary Dice Games
/// @file asset_window.cpp
/// @brief Implementation of the AssetWindow form.
#include "src/imgui/ui_scale.hpp"
#include "src/editor/asset_window.hpp"
#include "src/editor/string_sources.hpp"
#include "src/editor/scene_preview.hpp"

#include "src/editor/asset_files.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_file.hpp"
#include "src/editor/package_commands.hpp"
#include "src/packaging/vfs.hpp"
#include "src/server/package_manager.hpp"
#include "src/metadata/asset_info.hpp"
#include "src/metadata/info_paths.hpp"
#include "src/metadata/tags.hpp"
#include "src/server/scene_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/scene/scene.hpp"

#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/import_pipeline.hpp"
#include "src/toolchains/importer.hpp"
#include "src/editor/info_commands.hpp"
#include "src/events/event_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <system_error>
#include <unordered_set>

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

/// @brief The type icon a file without a thumbnail shows, by extension
///        (spec/21_editor_ux/DESIGN.md section 9.4).
std::string type_icon(const std::string& filename) {
  auto has = [&](const char* suffix) {
    std::string sfx = suffix;
    return filename.size() >= sfx.size() && filename.compare(filename.size() - sfx.size(), sfx.size(), sfx) == 0;
  };
  if (has(".postfx"))
    return genie_icon("shader"); // a post-processing effect (spec/34_post_processing)
  if (has(".shader") || has(".glsl") || has(".spv") || has(".frag") || has(".vert"))
    return genie_icon("shader");
  if (has(".scene"))
    return genie_icon("scene");
  if (has(".world"))
    return genie_icon("scene"); // a map of scenes (docs/worlds.md)
  if (has(".prefab"))
    return genie_icon("prefab"); // spec/24_prefabs
  if (has(".tileset"))
    return genie_icon("tileset"); // spec/30_tilemaps
  if (has(".cursor"))
    return genie_icon("cursor"); // spec/12_input
  if (has(".anim"))
    return genie_icon("sprite"); // spec/37_animation_system
  if (has(".ttf") || has(".otf"))
    return genie_icon("font");
  if (has(".wav") || has(".mp3") || has(".ogg") || has(".flac"))
    return wish_icon("audio");
  if (has(".ogv"))
    return genie_icon("video");
  if (has(".py"))
    return wish_icon("edit"); // a game script (spec/23_scripting)
  if (has(".json") || has(".yaml") || has(".yml") || has(".txt") || has(".md"))
    return wish_icon("document");
  return wish_icon("file");
}

/// @brief A world picked in the panel is the one the World panel edits.
void show_world_of(editor_manager& em, const std::string& asset_class, const std::string& path) {
  if (asset_class == "WorldAsset")
    em.set_world_path(path);
}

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
  // wish's own embedded resources (res/) and genie's editor icons (genie/,
  // editor_icons.hpp) are engine-internal, never user assets.
  for (const char* dir : {static_cast<const char*>(kEmbeddedResourceDirName), static_cast<const char*>(kGenieIconDir)})
    if (rel_path == dir || rel_path.rfind(std::string(dir) + "/", 0) == 0)
      return true;
  return false;
}

std::string extension_of(const std::string& filename) {
  auto dot = filename.find_last_of('.');
  return dot == std::string::npos ? std::string{} : filename.substr(dot + 1);
}

// True if any path component of @p rel_path ends in ".thumbnails" -- the
// texture_atlas toolchain's per-image thumbnail crop directory
// (<output_name>.thumbnails/, src/toolchains/texture_atlas_toolchain.hpp),
// atlas-internal data rather than its own browsable asset. Checked
// generically (not tied to a specific known atlas stem) since a stray
// directory named this way is just as clearly generated/internal by
// convention.
bool under_thumbnails_dir(const std::string& rel_path) {
  std::filesystem::path p{rel_path};
  for (const auto& part : p.parent_path())
    if (has_suffix(part.string(), ".thumbnails"))
      return true;
  return false;
}

// "<effect>.<pass>.frag.{spv,glsl}" beside "<effect>.postfx", and
// "<shader>.frag.{spv,glsl}" beside "<shader>.shader".
bool is_compiled_shader(const std::filesystem::path& file) {
  const std::string name = file.filename().string();
  if (!has_suffix(name, ".frag.spv") && !has_suffix(name, ".frag.glsl"))
    return false;
  std::error_code ec;
  const std::string stem = name.substr(0, name.find('.'));
  return std::filesystem::exists(file.parent_path() / (stem + ".postfx"), ec) ||
         std::filesystem::exists(file.parent_path() / (name.substr(0, name.rfind(".frag.")) + ".shader"), ec);
}

// If @p filename matches "<stem>.<channel>.<page>.png" for one of the
// texture_atlas toolchain's channel suffixes (".depth." only appears in
// resources baked before spec/28_unified_deferred_rendering) and <stem> is a known
// atlas (@p atlas_stems, populated from every "*.atlas" manifest found this
// scan), returns <stem> -- i.e. "this file is a packed page belonging to
// that atlas, exclude it from the flat listing." Returns empty otherwise.
std::string atlas_owning_stem(const std::string& filename, const std::unordered_set<std::string>& atlas_stems) {
  static const char* kChannelMarkers[] = {".albedo.", ".normal.", ".depth."};
  for (const char* marker : kChannelMarkers) {
    auto pos = filename.find(marker);
    if (pos == std::string::npos)
      continue;
    std::string stem = filename.substr(0, pos);
    if (!atlas_stems.count(stem))
      continue;
    std::string rest = filename.substr(pos + std::string(marker).size());
    if (!has_suffix(rest, ".png"))
      continue;
    std::string digits = rest.substr(0, rest.size() - 4);
    if (!digits.empty() && std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
      return stem;
  }
  return {};
}

// Unpositioned, so it docks: EditorShell's DockLayout places it
// (spec/21_editor_ux/DESIGN.md section 3); standalone it floats where ImGui
// puts it.
constexpr const char* kAssetWindowLayout = R"({
  "type": "Window",
  "title": "Assets",
  "width": 640, "height": 220,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "toolbar": {
          "type": "HorizontalLayout",
          "spacing": 4.0,
          "order": 0,
          "children": {
            "add": { "type": "MenuButton", "label": "", "tooltip": "New asset in this folder", "order": -1 },
            "btn_refresh": { "type": "Button", "label": "",
                             "tooltip": "Refresh: bake new and changed source assets", "order": 0 },
            "rebuild": { "type": "MenuButton", "label": "Rebuild", "order": 2,
                         "tooltip": "Rerun the asset toolchains on source files changed outside the editor",
                         "children": {
                           "selected": { "type": "MenuItem", "label": "Selected Asset", "order": 0 },
                           "folder": { "type": "MenuItem", "label": "Current Folder", "order": 1 },
                           "type": { "type": "MenuItem", "label": "All of the Selected Type", "order": 2 },
                           "all": { "type": "MenuItem", "label": "All Assets", "order": 3 },
                           "reimport": { "type": "MenuItem", "label": "Reimport Selected", "order": 4,
                                         "tooltip": "Run the importer that made the selected asset again" } } },
            "btn_bake": { "type": "Button", "label": "Bake Changes", "visible": false, "order": 1,
                          "tooltip": "Bake the assets whose settings or pivots were edited, highlighted in the tree" },
            "btn_explorer": { "type": "Button", "label": "Show in Explorer", "order": 3,
                              "tooltip": "Open the selected asset's source file location in the file explorer" },
            "packages": { "type": "Combo", "label": "##packages", "items": "Linked Packages\nAll Packages",
                          "value": 0, "width": 140, "visible": false, "order": 4,
                          "tooltip": "Linked Packages: files the edited scene may use. All Packages: also files of unlinked packages, dimmed" },
            "btn_link_package": { "type": "Button", "label": "Link Package", "visible": false, "order": 5,
                                  "tooltip": "Link the selected file's package to the edited scene" },
            "crumbs": { "type": "HorizontalLayout", "spacing": 2.0, "order": 7 },
            "spring": { "type": "Spring", "order": 8 },
            "size": { "type": "SliderInt", "label": "##size", "min": 40, "max": 128, "value": 128,
                      "width": 90, "tooltip": "Tile size", "order": 9 },
            "search": { "type": "InputText", "label": "##search", "hint": "Search", "width": 180, "order": 10 }
          }
        },
        "progress": { "type": "ProgressBar", "label": "", "value": 0.0, "width": -1,
                      "visible": false, "order": 1 },
        "body": {
          "type": "Splitter",
          "height": -1,
          "order": 2,
          "children": {
            "folders": { "type": "VerticalLayout", "scroll": true, "width": 180, "order": 0 },
            "files": {
              "type": "VerticalLayout", "scroll": true, "order": 1,
              "children": { "grid": { "type": "WrapLayout", "spacing": 8.0, "width": -1 } }
            }
          }
        }
      }
    }
  }
})";

} // namespace

namespace {

/// Text color of files and folders awaiting a bake.
constexpr const char* kUnbakedColor = "#D8A657";

} // namespace

struct asset_window::rebuild_job {
  std::mutex mtx;                 ///< Guards `window` against ~asset_window().
  asset_window* window = nullptr; ///< Null once the window is destroyed.
  wish::sync_context_ptr sync;
  size_t expected = 0;
  std::atomic<bool> done{false};

  /// @brief Shows @p label and @p value in the panel's progress bar. Takes
  ///        the session lock.
  void show_progress(float value, const std::string& label) {
    auto sess = wish::context_wlock{*sync};
    dispatch_scope scope{*sess};
    std::lock_guard<std::mutex> lock(mtx);
    if (!window || !window->progress_ptr_)
      return;
    (*window->progress_ptr_)["value"_key] = value;
    if (!label.empty())
      (*window->progress_ptr_)["label"_key] = label;
    (*window->progress_ptr_)["visible"_key] = true;
  }
};

/// What scan_disk() found.
struct asset_window::disk_state {
  std::vector<asset_entry> entries; ///< By path.
  std::map<std::string, image_set> image_sets;
  std::vector<std::string> stale_thumbnails; ///< Files whose thumbnail has to be rendered.
};

/// The scan on a worker thread; `sync`'s lock is taken before `window`'s.
struct asset_window::background_scan {
  bison::synchronized<asset_window*> window{nullptr}; ///< Null once the window is destroyed.
  wish::sync_context_ptr sync;
  std::atomic<bool> running{false};
  bool again = false; ///< Under the session lock: scan once more after this.
};

namespace {

/// @brief Make @p children (in this order) the children of @p parent, unless
///        they are already.
void set_children(const wish::ui_element_ptr& parent, const std::vector<wish::ui_element_ptr>& children) {
  if (const auto* current = parent->findField<dynamic_ptr>("children"_key); current && *current) {
    size_t i = 0;
    bool same = true;
    (*current)->forEach([&](key_t key, const field& f) {
      if (key.id >= 0x80000000u) // the container's own fields, after its elements
        return;
      same = same && i < children.size() && f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == children[i].get();
      ++i;
    });
    if (same && i == children.size())
      return;
  }
  auto list = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < children.size(); ++i)
    (*list)[i] = dynamic_ptr{children[i]};
  (*parent)["children"_key] = list;
  parent->refresh_children_order();
}

/// @brief Whether the thumbnail that the editor renders for @p rel_path is
///        missing or out of date.
bool thumbnail_is_stale(const std::filesystem::path& resource_dir, const std::string& rel_path) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path file = resource_dir / rel_path;
  const fs::path sidecar = resource_dir / (rel_path + kThumbnailSuffix);
  const auto newer_than = [&](const fs::path& source) {
    return fs::last_write_time(sidecar, ec) >= fs::last_write_time(source, ec);
  };
  if (!fs::exists(sidecar, ec) || !newer_than(file))
    return true;
  if (is_previewable_asset(rel_path)) {
    if (!asset_thumbnail_current(sidecar))
      return true;
    // A preset looks like its base.
    const std::string base = has_suffix(rel_path, ".postfx") ? effect_base(file) : std::string{};
    return !base.empty() && fs::exists(resource_dir / base, ec) && !newer_than(resource_dir / base);
  }
  // One of a scene made before thumbnails showed all of it is not tagged.
  return has_suffix(rel_path, ".scene") && !read_scene_preview_info(sidecar).has_value();
}

/// @brief @p path up to the first dot of its file name.
std::string without_extensions(const std::string& path) {
  const auto slash = path.rfind('/');
  return path.substr(0, path.find('.', slash == std::string::npos ? 0 : slash + 1));
}

/// @brief The `.info` records of a source directory (spec/31).
class info_reader {
 public:
  explicit info_reader(source_tree sources) : sources_(std::move(sources)) {
    sources_.for_each_file([this](const std::filesystem::path& file, const std::string& rel) {
      if (file.extension() == ".info")
        described_.insert(without_extensions(rel));
    });
  }

  /// @brief The record of @p resource, empty when it has none.
  metadata::asset_info read(const std::string& resource) const {
    // Most assets have none: do not look for each one's source.
    if (!described_.count(without_extensions(resource)))
      return {};
    const auto file = metadata::resolve_info_path(sources_, resource);
    if (!file)
      return {};
    try {
      return metadata::read_asset_info(*file);
    } catch (const metadata::info_error&) {
      return {};
    }
  }

 private:
  source_tree sources_;
  std::unordered_set<std::string> described_; ///< Sources with an `.info`, without extensions.
};

source_tree sources_of(const context& gs) {
  return gs.asset_manager ? gs.asset_manager->sources() : source_tree{};
}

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
    scale_ui_sizes(*elem);
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.toolbar.btn_refresh", [&](const auto& e) {
    btn_refresh_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("refresh");
  });
  tree.with("vbox.toolbar.add", [&](const auto& e) {
    (*e)["icon"_key] = wish_icon("add");
    auto items = dynamic_ptr{key_t{0U}, {}};
    size_t i = 0;
    for (const new_asset_type& type : new_asset_types()) {
      auto item = wish::ui_element_ptr::create("wish"_key, "MenuItem"_key);
      const key_t id = rmi::shared::generate_id();
      c.put_object(id, item);
      (*item)["__wish_id"_key] = id;
      (*item)["label"_key] = type.label;
      (*item)["order"_key] = static_cast<int32_t>(i);
      create_items_[id] = type.id;
      (*items)[i++] = dynamic_ptr{item};
    }
    (*e)["children"_key] = items;
    e->refresh_children_order();
  });
  for (auto [name, scope] : {std::pair{"selected", rebuild_scope::selected}, std::pair{"folder", rebuild_scope::folder},
           std::pair{"type", rebuild_scope::type}, std::pair{"all", rebuild_scope::all},
           std::pair{"reimport", rebuild_scope::reimport}})
    tree.with(std::string("vbox.toolbar.rebuild.") + name, [&, scope = scope](const auto& e) {
      rebuild_items_[wish_id_of(e)] = scope;
    });
  tree.with("vbox.toolbar.btn_bake", [&](const auto& e) {
    btn_bake_ptr_ = e;
    rebuild_items_[wish_id_of(e)] = rebuild_scope::modified;
    (*e)["icon"_key] = wish_icon("refresh");
  });
  tree.with("vbox.toolbar.btn_explorer", [&](const auto& e) {
    btn_explorer_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("folder_open");
  });
  tree.with("vbox.toolbar.packages", [&](const auto& e) {
    packages_combo_id_ = wish_id_of(e);
    packages_combo_ptr_ = e;
  });
  tree.with("vbox.toolbar.btn_link_package", [&](const auto& e) {
    btn_link_package_id_ = wish_id_of(e);
    btn_link_package_ptr_ = e;
    (*e)["icon"_key] = genie_icon("package");
  });
  tree.with("vbox.progress", [&](const auto& e) { progress_ptr_ = e; });
  tree.with("vbox.toolbar.crumbs", [&](const auto& e) { crumbs_ptr_ = e; });
  tree.with("vbox.toolbar.search", [&](const auto& e) { search_id_ = wish_id_of(e); });
  tree.with("vbox.toolbar.size", [&](const auto& e) { size_id_ = wish_id_of(e); });
  tree.with("vbox.body.folders", [&](const auto& e) { folders_ptr_ = e; });
  tree.with("vbox.body.files.grid", [&](const auto& e) { grid_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& init_gs = static_cast<context&>(sess());
  if (init_gs.event_manager) {
    thumbnails_sub_ = subscribe_locked(init_gs, sync_ctx_, "on_asset_thumbnails_ready"_key,
        [this](context& gs, const event&) { refresh_from_disk(gs); });
    info_sub_ = subscribe_locked(init_gs, sync_ctx_, set_asset_info_command::kInfoChannel,
        [this](context& gs, const event&) { refresh_from_disk(gs); });
    // A link or another edited scene changes which files are listed.
    scene_changed_sub_ = subscribe_locked(init_gs, sync_ctx_, "on_editor_scene_changed"_key,
        [this](context& gs, const event&) {
      if (package_signature(gs) != package_signature_ || unbaked_signature(gs) != unbaked_signature_)
        rebuild_view(gs);
    });
  }

  scan_ = std::make_shared<background_scan>();
  *scan_->window.wlock() = this;
  scan_->sync = sync_ctx_;
  if (auto found = scan_disk(init_gs.resource_dir, sources_of(init_gs)))
    show_disk(init_gs, std::move(*found));
  if (init_gs.asset_manager && init_gs.asset_manager->take_import_on_open()) {
    rebuild(init_gs, rebuild_scope::stale_imports);
    if (!job_) // it could not start
      init_gs.asset_manager->end_import_on_open();
  }
}

// ── Disk scan -> tile grid ───────────────────────────────────────────────────

bool asset_window::scanning() const {
  return scan_ && scan_->running;
}

void asset_window::refresh_from_disk(context& gs) {
  if (scan_->running) {
    scan_->again = true;
    return;
  }
  scan_->running = true;
  std::thread([scan = scan_, resource_dir = gs.resource_dir, sources = sources_of(gs)] {
    for (bool again = true; again;) {
      auto found = scan_disk(resource_dir, sources);
      auto sess = wish::context_wlock{*scan->sync};
      dispatch_scope scope{*sess};
      auto window = scan->window.wlock();
      again = std::exchange(scan->again, false) && *window;
      if (found && *window)
        (*window)->show_disk(static_cast<context&>(*sess), std::move(*found));
      scan->running = again;
    }
  }).detach();
}

std::optional<asset_window::disk_state> asset_window::scan_disk(
    const std::filesystem::path& resource_dir, const source_tree& sources) try {
  disk_state found;
  const info_reader infos(sources);
  const auto describe = [&](asset_entry& entry, const metadata::asset_info& info) {
    if (!info.description.empty())
      entry.info_tip = "\n\n" + info.description;
    if (!info.tags.empty())
      entry.info_tip += "\nTags: " + metadata::join_tags(info.tags);
    entry.info_search = lowercase(info.description);
    for (const auto& tag : info.tags)
      entry.info_search += "\n" + lowercase(tag);
  };

  // First pass: every "*.atlas" manifest becomes, not a tile of its own,
  // but one tile per contained logical image (the "no collapse/expand"
  // precedent in spec/09_editor/DESIGN.md's "Component sections have no
  // collapse/expand" section -- flattened into the same grid rather than a real
  // expandable tree node, with the atlas name folded into each tile's caption
  // to keep the grouping visible). atlas_stems collects every manifest's own
  // resource-relative stem (path without ".atlas") so the second pass below can
  // recognize and skip that atlas's packed pages and thumbnail crops -- they're
  // atlas-internal data, not their own browsable assets.
  std::vector<asset_entry> atlas_entries;
  std::unordered_set<std::string> atlas_stems;
  // The files, listed once for both passes.
  struct found_file {
    std::filesystem::path path;
    std::string relative;
  };
  std::vector<found_file> files;
  std::unordered_set<std::string> paths;
  {
    std::error_code ec;
    auto it = std::filesystem::recursive_directory_iterator(
        resource_dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const auto end = std::filesystem::recursive_directory_iterator();
    for (; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file(ec))
        continue;
      // The iterator's paths start with resource_dir as given: no need to ask
      // the file system, as std::filesystem::relative() does for every file.
      files.push_back({it->path(), it->path().lexically_relative(resource_dir).generic_string()});
      paths.insert(files.back().relative);
    }
    for (const auto& [path, atlas_rel] : files) {
      if (path.extension() != ".atlas")
        continue;
      std::string stem = atlas_rel.substr(0, atlas_rel.size() - std::string(".atlas").size());
      atlas_stems.insert(stem);

      baked::atlas_data manifest;
      try {
        const auto bytes = baked::read_file(path);
        manifest = baked::decode_atlas(bytes.data(), bytes.size());
      } catch (const std::exception&) {
        continue;
      }
      const metadata::asset_info info = infos.read(atlas_rel);
      // The set each image is a member of.
      std::vector<const baked::atlas_set_record*> set_of(manifest.images.size());
      for (const auto& set : manifest.sets)
        for (const int32_t first : set.first)
          for (int32_t i = 0; i < set.count; ++i)
            if (const auto member = static_cast<size_t>(first + i); member < set_of.size())
              set_of[member] = &set;
      for (size_t i = 0; i < manifest.images.size(); ++i) {
        const std::string& name = manifest.images[i].name;
        if (name.empty())
          continue;

        asset_entry entry;
        entry.relative_path = atlas_rel + "#" + name;
        // Listed inside the atlas's own virtual folder, so the image name
        // alone is the caption.
        entry.filename = name;
        std::string thumb = stem + ".thumbnails/" + name + ".png";
        if (paths.count(thumb))
          entry.thumbnail_src = thumb;
        entry.drag_class = "AtlasImage";
        if (const auto* set = set_of[i]) {
          entry.folder = atlas_rel + "/" + set->name;
          image_set& shown = found.image_sets[entry.folder];
          ++shown.members;
          if (!set->animated)
            shown.reference = atlas_rel + "#" + set->name;
          if (static_cast<int32_t>(i) == set->first[0])
            shown.thumbnail_src = entry.thumbnail_src;
        }
        describe(entry, info);
        atlas_entries.push_back(std::move(entry));
      }
    }
  }

  for (const auto& [path, rel_path] : files) {
    if (rel_path.rfind(".genie_", 0) == 0)
      continue; // the asset processor's caches and import staging folder
    if (has_suffix(rel_path, kThumbnailSuffix) || is_scene_preview_file(rel_path))
      continue; // a sidecar, not its own asset row
    if (under_embedded_resource_dir(rel_path))
      continue; // wish's own embedded icons/fonts/web assets, not a user asset
    if (path.extension() == ".atlas")
      continue; // replaced by its own images' tiles, gathered above
    if (under_thumbnails_dir(rel_path))
      continue; // an atlas's per-image thumbnail crop, not its own asset
    if (!atlas_owning_stem(rel_path, atlas_stems).empty())
      continue; // a packed atlas page, not its own asset

    if (is_compiled_shader(path))
      continue; // part of an effect or sprite shader, not their own assets

    asset_entry entry;
    entry.relative_path = rel_path;
    entry.filename = path.filename().string();

    std::string ext = lowercase(extension_of(entry.filename));
    bool is_image = std::find(image_extensions().begin(), image_extensions().end(), ext) != image_extensions().end();
    if (is_image) {
      entry.thumbnail_src = rel_path;
      entry.drag_class = "TextureAsset";
    } else {
      if (ext == "anim")
        entry.drag_class = "AnimationAsset"; // an Animation component's slot (spec/37)
      else if (ext == "ttf" || ext == "otf")
        entry.drag_class = "FontAsset"; // a Text component's Font slot
      else if (ext == "wav" || ext == "ogg" || ext == "mp3" || ext == "flac")
        entry.drag_class = "SoundAsset";
      else if (ext == "ogv")
        entry.drag_class = "VideoAsset"; // Ogg Theora (spec/16_video)
      else if (ext == "py")
        entry.drag_class = "ScriptAsset"; // a Script component's slot (spec/23_scripting)
      else if (ext == "prefab")
        entry.drag_class = "PrefabAsset"; // drop onto the Hierarchy to instantiate (spec/24_prefabs)
      else if (ext == "world")
        entry.drag_class = "WorldAsset"; // docs/worlds.md
      else if (ext == "cursor")
        entry.drag_class = "CursorAsset"; // a script parameter's slot (spec/12_input)
      else if (ext == "tileset")
        entry.drag_class = "TilesetAsset"; // a Tilemap's Tileset slot (spec/30_tilemaps)
      else if (ext == "postfx")
        entry.drag_class = "PostEffectAsset"; // a camera's effect slot (spec/34_post_processing)
      else if (ext == "shader")
        entry.drag_class = "ShaderAsset"; // a mesh's Shader slot
      std::string sidecar = rel_path + kThumbnailSuffix;
      if (paths.count(sidecar))
        entry.thumbnail_src = sidecar;
      if ((ext == "scene" || ext == "prefab" || ext == "ttf" || ext == "otf" || ext == "ogv" || ext == "postfx" ||
           ext == "shader") && thumbnail_is_stale(resource_dir, rel_path) && thumbnail_wanted(sources, rel_path))
        found.stale_thumbnails.push_back(rel_path);
      // No assignable asset kind for a non-image file this iteration --
      // entry.drag_class stays empty (see the class doc comment).
    }
    describe(entry, infos.read(rel_path));
    found.entries.push_back(std::move(entry));
  }

  found.entries.insert(found.entries.end(), std::make_move_iterator(atlas_entries.begin()),
      std::make_move_iterator(atlas_entries.end()));
  std::sort(found.entries.begin(), found.entries.end(),
            [](const asset_entry& a, const asset_entry& b) { return a.relative_path < b.relative_path; });
  return found;
} catch (const std::exception& e) {
  log_warning(kLogAssets, std::string("cannot list the resource directory: ") + e.what());
  return std::nullopt;
}

void asset_window::show_disk(context& gs, disk_state&& found) {
  entries_ = std::move(found.entries);
  image_sets_ = std::move(found.image_sets);
  for (const auto& path : found.stale_thumbnails)
    thumbnails_of(gs).request(path);

  // Keep the current folder if it still exists.
  if (!current_folder_.empty()) {
    bool exists = false;
    for (const auto& e : entries_) {
      const std::string folder = folder_of(e);
      if (folder == current_folder_ || folder.rfind(current_folder_ + "/", 0) == 0) {
        exists = true;
        break;
      }
    }
    if (!exists)
      current_folder_.clear();
  }
  rebuild_view(gs);
}

wish::ui_element_ptr asset_window::make_widget(key_t klass) {
  // ui_element_ptr::create() (not the `dynamic&&` ctor) so the node is the
  // actual registered C++ type (e.g. ui_horizontal_layout for
  // "HorizontalLayout", ui_image for "Image") -- wish's per-class render_*
  // functions static_cast the node to that subclass and read typed members
  // off it, which is out-of-bounds on a type-sliced plain ui_element.
  wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, klass);
  key_t id = rmi::shared::generate_id();
  ctx().put_object(id, elem);
  elem["__wish_id"_key] = id;
  scale_ui_sizes(*elem);
  return elem;
}

void asset_window::forget_widget(const wish::ui_element_ptr& widget) {
  if (!widget)
    return;
  const key_t id = wish_id_of(widget);
  ctx().objects.erase(id.id);
  folder_targets_.erase(id);
  asset_targets_.erase(id);
  caption_targets_.erase(id);
  menu_targets_.erase(id);
}

std::string asset_window::folder_of(const std::string& relative_path) {
  if (auto hash = relative_path.find('#'); hash != std::string::npos)
    return relative_path.substr(0, hash); // atlas image: the atlas is its folder
  auto slash = relative_path.rfind('/');
  return slash == std::string::npos ? std::string{} : relative_path.substr(0, slash);
}

void asset_window::request_thumbnail(context& gs, const std::string& rel_path) {
  if (thumbnail_is_stale(gs.resource_dir, rel_path) && thumbnail_wanted(gs, rel_path))
    thumbnails_of(gs).request(rel_path);
}

std::filesystem::path asset_source_location(context& gs, const std::string& relative_path, const std::string& folder_rel) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (gs.asset_manager && !gs.asset_manager->source_dir().empty() && !relative_path.empty()) {
    const source_tree& source = gs.asset_manager->sources();
    std::string file = relative_path.substr(0, relative_path.find('#'));
    // A language's table is baked by the .meta of all languages.
    if (has_suffix(file, ".strings"))
      for (const string_source& s : string_sources_of(source, file))
        if (s.language == fs::path(file).stem().string() && fs::exists(s.file, ec))
          return s.file;
    auto slash = file.rfind('/');
    std::string dir = slash == std::string::npos ? std::string{} : file.substr(0, slash + 1);
    std::string name = file.substr(slash == std::string::npos ? 0 : slash + 1);
    const fs::path meta_path = source.resolve(dir + name.substr(0, name.find('.')) + ".meta");
    std::string error;
    if (auto meta = toolchains::parse_asset_meta(meta_path, error); meta && !meta->sources.empty()) {
      fs::path src = meta_path.parent_path() / meta->sources.front().relative_path;
      if (fs::exists(src, ec))
        return src;
    }
  }
  if (!relative_path.empty()) {
    fs::path baked = gs.asset_manager ? gs.asset_manager->file_path(relative_path.substr(0, relative_path.find('#')))
                                      : fs::path{};
    if (!baked.empty() && fs::exists(baked, ec))
      return baked;
  }
  fs::path folder = gs.resource_dir / folder_rel;
  return fs::exists(folder, ec) ? folder : fs::path{};
}

void asset_window::show_in_explorer(context& gs) {
  const auto target = asset_source_location(gs, selected_path_, current_folder_);
  if (target.empty()) {
    log_warning(kLogAssets, "show in explorer: nothing on disk for this selection");
    return;
  }
  namespace fs = std::filesystem;
  std::error_code ec;
  const bool is_dir = fs::is_directory(target, ec);
#ifdef _WIN32
  std::string native = fs::path{target}.make_preferred().string();
  std::string cmd = is_dir ? "explorer \"" + native + "\"" : "explorer /select,\"" + native + "\"";
#elif defined(__APPLE__)
  std::string cmd = (is_dir ? "open \"" : "open -R \"") + target.string() + "\"";
#else
  std::string cmd = "xdg-open \"" + (is_dir ? target : target.parent_path()).string() + "\"";
#endif
  (void)std::system(cmd.c_str()); // explorer.exe reports failure even on success
}

void asset_window::rebuild(context& gs, rebuild_scope scope) {
  if (!gs.asset_manager)
    return;
  const source_tree source = gs.asset_manager->sources();
  const auto processor = gs.asset_manager->processor_path();
  if (source.empty() || processor.empty()) {
    log_warning(kLogAssets, "rebuild unavailable: no source asset directory / asset processor in this session");
    return;
  }

  std::vector<std::string> filters; // one processor run each
  std::string filter;
  if (scope == rebuild_scope::reimport) {
    const auto entry = selected_path_.empty() ? std::nullopt
                                              : toolchains::find_import_of(source, meta_path_of(selected_path_));
    if (!entry) {
      log_warning(kLogAssets, "reimport: " + (selected_path_.empty() ? std::string{"no asset selected"}
                                                                     : selected_path_ + " was not imported"));
      return;
    }
    pending_meta_ = entry->owner;
    scope = rebuild_scope::owner;
  }
  const bool imports_only =
      scope == rebuild_scope::owner || scope == rebuild_scope::owner_discard || scope == rebuild_scope::stale_imports;
  const bool only_stale = imports_only || scope == rebuild_scope::stale;
  if (scope == rebuild_scope::owner || scope == rebuild_scope::owner_discard) {
    filter = " --force_imports --only_meta=\"" + pending_meta_ + "\"";
    if (scope == rebuild_scope::owner_discard)
      filter += " --overwrite_edits";
  } else if (scope == rebuild_scope::modified) {
    if (gs.editor_manager)
      for (const auto& e : gs.editor_manager->unbaked_assets().pending())
        filters.push_back(" --only_meta=\"" + source.relative(e.meta).generic_string() + "\"");
    if (filters.empty())
      return;
  } else if (scope == rebuild_scope::meta) {
    filters.push_back(" --only_meta=\"" + pending_meta_ + "\"");
  } else if (scope == rebuild_scope::selected || scope == rebuild_scope::type) {
    if (selected_path_.empty()) {
      log_warning(kLogAssets, "rebuild: no asset selected (click an asset's name first)");
      return;
    }
    const std::string meta_rel = meta_path_of(selected_path_);
    if (scope == rebuild_scope::selected) {
      filter = " --only_meta=\"" + meta_rel + "\"";
    } else {
      std::string error;
      auto meta = toolchains::parse_asset_meta(source.resolve(meta_rel), error);
      if (!meta || meta->toolchain.empty()) {
        log_warning(kLogAssets, "rebuild: " + selected_path_ + " has no source asset (" + error + ")");
        return;
      }
      filter = " --only_toolchain=" + meta->toolchain;
    }
  } else if (scope == rebuild_scope::folder && !current_folder_.empty()) {
    filter = " --only_dir=\"" + current_folder_ + "\"";
  }

  if (rebuild_running()) {
    log_warning(kLogAssets, "rebuild: one is already running");
    return;
  }

  // Rough size of the job, for the progress bar (0 = unknown, shown as 0%
  // until done). Each baked asset prints one line.
  size_t expected = 0;
  {
    std::error_code ec;
    if (scope == rebuild_scope::modified) {
      expected = filters.size();
    } else if (scope == rebuild_scope::selected || scope == rebuild_scope::meta) {
      expected = 1;
    } else if (scope != rebuild_scope::type && !only_stale) {
      source.for_each_file(
          [&](const std::filesystem::path& file, const std::string&) { expected += file.extension() == ".meta"; },
          scope == rebuild_scope::folder ? current_folder_ : std::string{});
    }
  }

  if (filters.empty())
    filters.push_back(filter);
  toolchains::import_options import_opts;
  import_opts.importers_dir = toolchains::find_importers_dir(processor.parent_path());
  std::string project_flag;
  if (const auto project = gs.package_manager ? gs.package_manager->source_project() : std::nullopt) {
    import_opts.project_dir = project->root;
    project_flag = " --project_dir=\"" + project->root.string() + "\"";
  }
  std::vector<std::string> cmds;
  for (const auto& f : filters) {
    std::string cmd = "\"" + processor.string() + "\" --assets_dir=\"" + source.root().string() + "\" --output_dir=\"" +
        gs.resource_dir.string() + "\"" + project_flag + (only_stale ? "" : " --force") + f + " 2>&1";
#ifdef _WIN32
    cmd = "\"" + cmd + "\""; // cmd.exe strips one outer quote pair
#endif
    cmds.push_back(std::move(cmd));
  }
  if (gs.editor_manager)
    gs.editor_manager->unbaked_assets().begin_bake();

  auto job = std::make_shared<rebuild_job>();
  job->window = this;
  job->sync = sync_ctx_;
  job->expected = expected;
  job_ = job;
  const bool only_if_stale = scope == rebuild_scope::stale_imports;
  const bool quiet = scope == rebuild_scope::stale; // logs its end only if it baked or failed
  if (progress_ptr_ && !only_if_stale) {
    (*progress_ptr_)["value"_key] = 0.0f;
    (*progress_ptr_)["label"_key] = std::string{quiet ? "Checking for changed assets..." : "Rebuilding assets..."};
    (*progress_ptr_)["visible"_key] = true;
  }
  if (!only_if_stale && !quiet)
    log_info(kLogAssets, "asset rebuild started");

  std::thread([job, cmds, only_if_stale, quiet, import_opts, source, output = gs.resource_dir]() {
    // On this thread: it may have to hash large art files.
    if (only_if_stale) {
      size_t stale = 0;
      for (const auto& entry : toolchains::find_imports(source))
        if (toolchains::import_status(entry, source, output, import_opts).stale)
          ++stale;
      if (stale == 0) {
        auto sess = wish::context_wlock{*job->sync};
        dispatch_scope scope{*sess};
        std::lock_guard<std::mutex> lock(job->mtx);
        auto& gs = static_cast<context&>(*sess);
        if (gs.editor_manager)
          gs.editor_manager->unbaked_assets().end_bake();
        if (gs.asset_manager)
          gs.asset_manager->end_import_on_open();
        if (job->window)
          job->window->job_.reset();
        job->done = true;
        return;
      }
      job->expected = stale;
      log_info(kLogAssets, "importing " + std::to_string(stale) + " changed source(s) in the background");
      job->show_progress(0.0f, "Importing changed sources...");
    }
    bool ok = true;
    size_t baked = 0;
    for (const std::string& cmd : cmds) {
      int rc = -1;
#ifdef _WIN32
      FILE* pipe = _popen(cmd.c_str(), "r");
#else
      FILE* pipe = popen(cmd.c_str(), "r");
#endif
      if (pipe) {
        std::string line;
        int ch;
        auto flush_line = [&] {
          if (line.empty())
            return;
          const bool failed = line.find("FAILED") != std::string::npos;
          (failed ? log_error : log_info)(kLogAssets, line);
          if (line.find("] baked ") != std::string::npos || (only_if_stale && line.find("] imported ") != std::string::npos))
            ++baked;
          // An import can take minutes: name the one running.
          std::string label;
          if (const auto at = line.find("] | importing "); at != std::string::npos)
            label = "Importing " + line.substr(at + 14);
          else if (line.find("] imported ") != std::string::npos)
            label = "Rebuilding assets...";
          line.clear();
          const float value = job->expected == 0
              ? 0.0f
              : std::min(0.95f, static_cast<float>(baked) / static_cast<float>(job->expected));
          job->show_progress(value, label);
        };
        while ((ch = std::fgetc(pipe)) != EOF) {
          if (ch == 10 || ch == 13)
            flush_line();
          else
            line.push_back(static_cast<char>(ch));
        }
        flush_line();
#ifdef _WIN32
        rc = _pclose(pipe);
#else
        rc = pclose(pipe);
#endif
      } else {
        log_error(kLogAssets, "rebuild: could not start the asset processor");
      }
      ok = ok && rc == 0;
    }

    // Finish on the UI side: reload the assets and rescan, under the session
    // lock; skipped if the window went away meanwhile.
    auto sess = wish::context_wlock{*job->sync};
    dispatch_scope scope{*sess};
    std::lock_guard<std::mutex> lock(job->mtx);
    auto& gs = static_cast<context&>(*sess);
    const bool changed = !quiet || baked > 0;
    if (changed || !ok)
      log_info(kLogAssets, ok ? "asset rebuild finished" : "asset rebuild failed");
    if (gs.editor_manager)
      gs.editor_manager->unbaked_assets().end_bake();
    if (gs.asset_manager)
      gs.asset_manager->end_import_on_open();
    if (job->window) {
      auto* w = job->window;
      if (w->progress_ptr_) {
        (*w->progress_ptr_)["value"_key] = 1.0f;
        (*w->progress_ptr_)["visible"_key] = false;
      }
      if (gs.package_manager)
        gs.package_manager->refresh_declarations(); // the packages of new files
      if (gs.asset_manager && changed)
        gs.asset_manager->reload_all();
      w->refresh_from_disk(gs);
      if (gs.event_manager && changed)
        gs.event_manager->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
      w->job_.reset();
    }
    job->done = true;
  }).detach();
}

bool asset_window::reimport(context& gs, const std::string& owner, bool discard_edits) {
  for (const auto& [id, handler] : gs.top_level_handlers)
    if (auto* window = dynamic_cast<asset_window*>(handler)) {
      window->pending_meta_ = owner;
      window->rebuild(gs, discard_edits ? rebuild_scope::owner_discard : rebuild_scope::owner);
      return true;
    }
  return false;
}

bool asset_window::rebuild_running() const {
  return job_ && !job_->done;
}

asset_window::~asset_window() {
  if (sync_ctx_) {
    auto unsubscribe = [&](const context& gs) {
      if (gs.event_manager) {
        gs.event_manager->unsubscribe(thumbnails_sub_);
        gs.event_manager->unsubscribe(info_sub_);
        gs.event_manager->unsubscribe(scene_changed_sub_);
      }
    };
    // Same rule as hierarchy_window's destructor: it may run with the session
    // lock already held (disconnect cleanup).
    if (wish::detail::current_context) {
      unsubscribe(static_cast<const context&>(*wish::detail::current_context));
    } else {
      auto sess_lock = wish::context_rlock{*sync_ctx_};
      unsubscribe(static_cast<const context&>(*sess_lock));
    }
  }
  // The detached workers may outlive the window: cut their pointers back first.
  if (scan_)
    *scan_->window.wlock() = nullptr;
  if (job_) {
    std::lock_guard<std::mutex> lock(job_->mtx);
    job_->window = nullptr;
  }
}

void asset_window::rebuild_view(context& gs) {
  // ── Packages (spec/36_asset_packages section 6.6): the edited scene's
  // visible set filters the files; folders holding a declaration show it.
  package_signature_ = package_signature(gs);
  const key_t scene = edited_scene(gs);
  const auto visible = scene_visible_set(gs, scene);
  const bool filtering = !visible.empty();
  std::map<std::string, std::string> package_folders; // folder -> package
  if (gs.package_manager)
    for (const auto& name : gs.package_manager->package_names()) {
      const std::string decl = gs.package_manager->declaration_file(name);
      if (!decl.empty())
        package_folders[folder_of(decl)] = name;
    }
  std::vector<const asset_entry*> shown;
  std::vector<std::string> shown_package; // parallel to shown
  for (const auto& e : entries_) {
    std::string package =
        gs.package_manager ? gs.package_manager->find_package(e.relative_path.substr(0, e.relative_path.find('#')))
                           : std::string{};
    const bool linked = package.empty() || std::find(visible.begin(), visible.end(), package) != visible.end();
    if (filtering && !linked && !all_packages_)
      continue;
    shown.push_back(&e);
    shown_package.push_back(std::move(package));
  }

  // Every folder: each listed entry's folder and all of its ancestors.
  std::set<std::string> folders{""};
  for (const auto* ep : shown) {
    const auto& e = *ep;
    std::string f = folder_of(e);
    while (!f.empty()) {
      folders.insert(f);
      auto slash = f.rfind('/');
      f = slash == std::string::npos ? std::string{} : f.substr(0, slash);
    }
  }
  auto parent_of = [](const std::string& f) {
    auto slash = f.rfind('/');
    return slash == std::string::npos ? std::string{} : f.substr(0, slash);
  };
  auto leaf_name = [](const std::string& f) {
    auto slash = f.rfind('/');
    return slash == std::string::npos ? f : f.substr(slash + 1);
  };
  auto is_atlas = [](const std::string& f) {
    return f.size() > 6 && f.compare(f.size() - 6, 6, ".atlas") == 0;
  };
  auto folder_icon = [&](const std::string& f) {
    if (package_folders.count(f))
      return genie_icon("package");
    if (image_sets_.count(f))
      return wish_icon("folder_open");
    return is_atlas(f) ? genie_icon("atlas") : wish_icon("folder");
  };
  // A package folder shows its package name when it differs from the folder.
  // Assets awaiting a bake, and every folder above them.
  std::set<std::string> unbaked;
  if (gs.editor_manager)
    for (const auto& e : gs.editor_manager->unbaked_assets().pending())
      for (std::string p = e.asset; !p.empty(); p = parent_of(p))
        unbaked.insert(p);
  unbaked_signature_ = unbaked_signature(gs);
  if (btn_bake_ptr_)
    (*btn_bake_ptr_)["visible"_key] = !unbaked.empty();
  auto folder_label = [&](const std::string& f) {
    auto it = package_folders.find(f);
    std::string leaf = leaf_name(f);
    if (it != package_folders.end() && it->second != leaf)
      leaf += " (" + it->second + ")";
    return leaf;
  };

  // A package folder is the package's reference: drag it onto the Inspector's
  // list to link it. A set of still images is its reference as well.
  auto set_package_drag = [&](wish::ui_element& w, const std::string& f) {
    std::string payload;
    if (auto set = image_sets_.find(f); set != image_sets_.end() && !set->second.reference.empty())
      payload = "AtlasImage|" + set->second.reference;
    else if (auto it = package_folders.find(f); it != package_folders.end())
      payload = "AssetPackage|" + it->second;
    w["drag_type"_key] = std::string{payload.empty() ? "" : "GenieAsset"};
    w["drag_payload"_key] = payload;
  };

  // A widget's place in ui_objects follows its position; the widget itself is
  // that of the same folder or file as before.
  const auto unplace = [&](const std::string& path, const wish::ui_element_ptr& widget) {
    if (auto it = gs.ui_objects.find(path); it != gs.ui_objects.end() && it->second == widget)
      gs.ui_objects.erase(it);
  };

  // ── Folder tree (left pane): nested TreeNodes, a click navigates.
  const std::string tree_base = internal_root_key_ + ".vbox.body.folders";
  for (auto it = folder_nodes_.begin(); it != folder_nodes_.end();) {
    if (folders.count(it->first)) {
      ++it;
      continue;
    }
    unplace(it->second.path, it->second.node);
    forget_widget(it->second.node);
    it = folder_nodes_.erase(it);
  }
  std::map<std::string, std::vector<wish::ui_element_ptr>> node_children;
  const bool navigated = crumb_folder_ != current_folder_;
  int32_t ni = 0;
  for (const auto& f : folders) { // std::set order: a parent before its children
    folder_node& entry = folder_nodes_[f];
    const bool added = !entry.node;
    if (added) {
      entry.node = make_widget("TreeNode"_key);
      (*entry.node)["open_on_arrow"_key] = true;
      // Dropping a Hierarchy row on a folder saves it as a prefab there
      // (spec/24_prefabs/DESIGN.md section 7.3).
      (*entry.node)["drop_type"_key] = std::string{"HierarchyObject"};
      folder_targets_[wish_id_of(entry.node)] = f;
    }
    if (const std::string path = tree_base + ".n" + std::to_string(ni++); path != entry.path) {
      unplace(entry.path, entry.node);
      gs.ui_objects[path] = entry.node;
      entry.path = path;
    }
    auto& node = *entry.node;
    node["label"_key] = f.empty() ? std::string{"Assets"} : folder_label(f);
    node["icon"_key] = f.empty() ? wish_icon("folder_open") : folder_icon(f);
    // The folders the user opened stay open.
    const bool on_path = f.empty() || current_folder_ == f || current_folder_.rfind(f + "/", 0) == 0;
    if (added || (navigated && on_path))
      node["open"_key] = on_path;
    node["selected"_key] = f == current_folder_;
    node["text_color"_key] = std::string{unbaked.count(f) ? kUnbakedColor : ""};
    set_package_drag(node, f);
    if (!f.empty())
      node_children[parent_of(f)].push_back(entry.node);
  }
  for (const auto& [f, entry] : folder_nodes_) {
    const auto& children = node_children[f];
    (*entry.node)["leaf"_key] = children.empty();
    set_children(entry.node, children);
  }
  set_children(folders_ptr_, {folder_nodes_[""].node});

  // ── Breadcrumb: Assets > textures > demo.atlas
  // Kept while the folder is the same: a new widget has no measured width on
  // its first frame, which shifts the search box after it, out of the window
  // and so out of keyboard focus.
  if (navigated) {
    for (const auto& [path, widget] : crumbs_) {
      unplace(path, widget);
      forget_widget(widget);
    }
    crumbs_.clear();
    std::vector<wish::ui_element_ptr> widgets;
    const auto add_crumb = [&](key_t klass, const std::string& name) {
      auto widget = make_widget(klass);
      const std::string path = internal_root_key_ + ".vbox.toolbar.crumbs." + name;
      gs.ui_objects[path] = widget;
      crumbs_.emplace_back(path, widget);
      widgets.push_back(widget);
      return widget;
    };

    std::vector<std::string> chain{""};
    std::string f = current_folder_;
    std::vector<std::string> rev;
    while (!f.empty()) {
      rev.push_back(f);
      f = parent_of(f);
    }
    chain.insert(chain.end(), rev.rbegin(), rev.rend());
    for (size_t i = 0; i < chain.size(); ++i) {
      if (i > 0) {
        auto sep = add_crumb("Label"_key, "s" + std::to_string(i));
        (*sep)["text"_key] = std::string{">"};
        (*sep)["text_color"_key] = std::string{"#8A909A"};
      }
      auto b = add_crumb("Button"_key, "c" + std::to_string(i));
      (*b)["label"_key] = chain[i].empty() ? std::string{"Assets"} : leaf_name(chain[i]);
      folder_targets_[wish_id_of(b)] = chain[i];
    }
    set_children(crumbs_ptr_, widgets);
    crumb_folder_ = current_folder_;
  }

  // ── Tiles: subfolders first, then files (or every match when searching).
  std::unordered_map<std::string, tile_widgets> before; // by target, a folder's with a '/' in front
  const auto key_of = [](const std::string& target, bool is_folder) { return (is_folder ? "/" : "") + target; };
  for (auto& t : tiles_)
    before.emplace(key_of(t.target, t.is_folder), std::move(t));
  tiles_.clear();
  std::vector<wish::ui_element_ptr> boxes;
  const int32_t tile = tile_pixels();
  const bool can_edit_files = !sources_of(gs).empty();
  // The next tile: of a file or folder shown before, or a new one. The caller
  // sets every field that depends on more than its target.
  const auto next_tile = [&](const std::string& target, bool is_folder, const std::string& caption) -> tile_widgets& {
    if (auto it = before.find(key_of(target, is_folder)); it != before.end()) {
      tiles_.push_back(std::move(it->second));
      before.erase(it);
    } else {
      tiles_.push_back(make_tile(target, is_folder));
    }
    tile_widgets& t = tiles_.back();
    if (const bool has_menu = !is_folder && can_edit_files && target.find('#') == std::string::npos;
        has_menu != static_cast<bool>(t.menu)) {
      forget_widget(t.menu);
      t.menu = has_menu ? make_widget("ContextMenu"_key) : wish::ui_element_ptr{};
      if (has_menu) {
        (*t.menu)["lazy"_key] = true; // filled when it opens
        menu_targets_[wish_id_of(t.menu)] = target;
        set_children(t.box, {t.thumb, t.menu, t.caption}); // it opens on the one before it
      }
    }
    t.caption_text = caption;
    size_tile(t, tile);
    boxes.push_back(t.box);
    return t;
  };

  const std::string needle = lowercase(filter_);
  if (needle.empty()) {
    for (const auto& f : folders) {
      if (f.empty() || parent_of(f) != current_folder_)
        continue;
      tile_widgets& t = next_tile(f, true, folder_label(f));
      auto& thumb = *t.thumb;
      std::string icon = folder_icon(f);
      std::string icon_color;
      std::string tip = package_folders.count(f) ? f + "\nPackage \"" + package_folders[f] + "\"" : f;
      if (auto set = image_sets_.find(f); set != image_sets_.end()) {
        if (!set->second.thumbnail_src.empty()) {
          icon = set->second.thumbnail_src;
          icon_color = "#FFFFFF"; // untinted
        }
        tip = f + "\nDirection set, " + std::to_string(set->second.members) + " images" +
            (set->second.reference.empty() ? "" : ". Drag it onto a sprite's Image to use the set.");
      }
      thumb["icon"_key] = icon;
      thumb["icon_color"_key] = icon_color;
      thumb["tooltip"_key] = tip;
      set_package_drag(thumb, f);
      (*t.caption)["text_color"_key] = std::string{unbaked.count(f) ? kUnbakedColor : ""};
    }
  }
  for (size_t si = 0; si < shown.size(); ++si) {
    const auto& entry = *shown[si];
    const std::string& package = shown_package[si];
    if (needle.empty() ? folder_of(entry) != current_folder_ : !matches_search(entry, needle))
      continue;
    const bool unlinked =
        filtering && !package.empty() && std::find(visible.begin(), visible.end(), package) == visible.end();
    const bool unpackaged = filtering && package.empty();
    const bool modified = unbaked.count(entry.relative_path) > 0;

    std::string tip = entry.relative_path + entry.info_tip;
    if (unlinked)
      tip += "\n\nPackage \"" + package + "\" (not linked to the edited scene; dropping it links it)";
    else if (unpackaged)
      tip += "\n\nNot packaged: in no package, so it will not ship";
    else if (!package.empty())
      tip += "\n\nPackage \"" + package + "\"";
    if (modified)
      tip += "\n\nModified: not baked yet (Bake Changes)";

    // Every file tile is a button, so clicking its picture (or type icon)
    // opens the asset in the Inspector.
    tile_widgets& t =
        next_tile(entry.relative_path, false, unlinked ? entry.filename + " [" + package + "]" : entry.filename);
    auto& thumb = *t.thumb;
    asset_targets_[wish_id_of(t.thumb)] = {entry.drag_class, entry.relative_path};
    thumb["icon"_key] = entry.thumbnail_src.empty() ? type_icon(entry.filename) : entry.thumbnail_src;
    thumb["icon_color"_key] =
        std::string{unlinked ? "#5C6068" : (entry.thumbnail_src.empty() ? "" : "#FFFFFF" /* untinted */)};
    thumb["tooltip"_key] = tip;
    // A scene is no asset class of its own, but goes onto the World panel's map.
    const std::string drag_class =
        entry.drag_class.empty() && has_suffix(entry.relative_path, ".scene") ? "SceneAsset" : entry.drag_class;
    thumb["drag_type"_key] = std::string{drag_class.empty() ? "" : "GenieAsset"};
    thumb["drag_payload"_key] = drag_class.empty() ? std::string{} : drag_class + "|" + entry.relative_path;
    (*t.caption)["selected"_key] = entry.relative_path == selected_path_;
    // Orange, like anything else the next build has to deal with; the
    // tooltip says which it is.
    (*t.caption)["text_color"_key] =
        std::string{unlinked ? "#8A909A" : (unpackaged || modified ? kUnbakedColor : "")};
  }
  for (const auto& [target, t] : before)
    forget_tile(gs, t);

  const std::string grid_base = internal_root_key_ + ".vbox.body.files.grid.t";
  for (size_t i = 0; i < tiles_.size(); ++i) {
    tile_widgets& t = tiles_[i];
    const std::string path = grid_base + std::to_string(i);
    const auto place = [&](const char* name, const wish::ui_element_ptr& widget) {
      if (path != t.path)
        unplace(t.path + name, widget);
      if (widget)
        gs.ui_objects[path + name] = widget;
    };
    if (path == t.path && (!t.menu || gs.ui_objects.count(path + ".menu")))
      continue;
    place("", t.box);
    place(".thumb", t.thumb);
    place(".caption", t.caption);
    place(".menu", t.menu);
    t.path = path;
  }
  set_children(grid_ptr_, boxes);
  update_package_controls(gs);
}

asset_window::tile_widgets asset_window::make_tile(const std::string& target, bool is_folder) {
  tile_widgets t;
  t.target = target;
  t.is_folder = is_folder;
  t.box = make_widget("VerticalLayout"_key);
  t.thumb = make_widget("Button"_key);
  (*t.thumb)["label"_key] = std::string{};
  // A file's caption is a Selectable: clicking it picks the asset (for the
  // Rebuild menu and the Inspector).
  t.caption = make_widget(is_folder ? "Label"_key : "Selectable"_key);
  (*t.caption)["tooltip"_key] = target;
  // The renderer cuts a long name to the cell, by its measured width.
  (*t.caption)["ellipsis"_key] = true;
  if (is_folder)
    folder_targets_[wish_id_of(t.thumb)] = target;
  else
    caption_targets_[wish_id_of(t.caption)] = target;
  set_children(t.box, {t.thumb, t.caption});
  return t;
}

void asset_window::forget_tile(context& gs, const tile_widgets& tile) {
  if (tile.menu && tile.menu == filled_menu_) {
    menu_items_.clear(ctx(), gs);
    filled_menu_ = wish::ui_element_ptr{};
    rename_id_ = delete_id_ = key_t{};
  }
  for (const auto& [name, widget] : {std::pair{"", tile.box}, std::pair{".thumb", tile.thumb},
           std::pair{".caption", tile.caption}, std::pair{".menu", tile.menu}}) {
    if (!widget)
      continue;
    if (auto it = gs.ui_objects.find(tile.path + name); it != gs.ui_objects.end() && it->second == widget)
      gs.ui_objects.erase(it);
    forget_widget(widget);
  }
}

std::string asset_window::package_signature(context& gs) const {
  const key_t scene = edited_scene(gs);
  std::string sig = std::to_string(scene.id);
  for (const auto& p : scene_visible_set(gs, scene))
    sig += "|" + p;
  return sig;
}

std::string asset_window::unbaked_signature(context& gs) const {
  std::string sig;
  if (gs.editor_manager)
    for (const auto& e : gs.editor_manager->unbaked_assets().pending())
      sig += "|" + e.asset;
  return sig;
}

void asset_window::update_package_controls(context& gs) {
  const key_t scene = edited_scene(gs);
  const bool filtering = !scene_visible_set(gs, scene).empty();
  if (packages_combo_ptr_) {
    (*packages_combo_ptr_)["visible"_key] = filtering;
    (*packages_combo_ptr_)["value"_key] = all_packages_ ? 1 : 0;
  }
  link_package_ = selected_path_.empty() ? std::string{} : unlinked_package_of(gs, scene, selected_path_);
  if (btn_link_package_ptr_) {
    (*btn_link_package_ptr_)["visible"_key] = !link_package_.empty();
    (*btn_link_package_ptr_)["label"_key] = "Link \"" + link_package_ + "\"";
  }
}

bool asset_window::matches_search(const asset_entry& entry, const std::string& needle) {
  // Search also finds assets by their description and tags (spec/31).
  return lowercase(entry.filename).find(needle) != std::string::npos ||
         entry.info_search.find(needle) != std::string::npos;
}

int32_t asset_window::tile_pixels() const {
  return static_cast<int32_t>(ui_px(static_cast<float>(std::clamp(tile_size_, 24, 256))));
}

void asset_window::size_tile(const tile_widgets& t, int32_t tile) {
  (*t.box)["width"_key] = static_cast<float>(tile + 12);
  (*t.thumb)["width"_key] = tile;
  (*t.thumb)["height"_key] = tile;
  // Thumbnails, type icons and folder icons all fill the button.
  (*t.thumb)["icon_size"_key] = static_cast<float>(tile - 8);
  (*t.caption)["text"_key] = t.caption_text;
  if (!t.is_folder)
    (*t.caption)["label"_key] = t.caption_text;
  (*t.caption)["width"_key] = static_cast<float>(tile + 8);
}

void asset_window::resize_tiles() {
  const int32_t tile = tile_pixels();
  for (const auto& t : tiles_)
    size_tile(t, tile);
}

// ── Event routing ─────────────────────────────────────────────────────────────

void asset_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  // Own lock scope; only a link, rename or delete has events to dispatch after
  // it, unlike hierarchy_window/inspector_window.
  event_manager_ptr linked_em; // set when Link Package edited the scene
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    dispatch_scope scope{*sess};
    auto& gs = static_cast<context&>(*sess);

    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }
    if (widget_id == packages_combo_id_ && event_name == "changed"_key) {
      all_packages_ = payload.get_as<int32_t>("value"_key, 0) == 1;
      rebuild_view(gs);
    } else if (widget_id == btn_link_package_id_ && event_name == "clicked"_key) {
      const key_t scene = edited_scene(gs);
      if (!link_package_.empty() && gs.editor_manager && scene.id != 0U &&
          gs.editor_manager->execute(gs, set_scene_packages_command::link(gs, scene, link_package_)))
        linked_em = gs.event_manager;
      rebuild_view(gs);
    } else if (widget_id == btn_refresh_id_ && event_name == "clicked"_key) {
      refresh_from_disk(gs);
      // Files added to the source directory are listed once they are baked.
      if (gs.asset_manager && !gs.asset_manager->sources().empty() && !gs.asset_manager->processor_path().empty())
        rebuild(gs, rebuild_scope::stale);
    } else if (widget_id == btn_explorer_id_ && event_name == "clicked"_key) {
      show_in_explorer(gs);
    } else if (auto type = create_items_.find(widget_id);
               type != create_items_.end() && event_name == "clicked"_key) {
      create_new_asset(gs, type->second);
    } else if (auto m = menu_targets_.find(widget_id); m != menu_targets_.end() && event_name == "opening"_key) {
      fill_tile_menu(gs, m->second);
    } else if (filled_menu_ && widget_id == rename_id_ && event_name == "changed"_key) {
      rename_file(gs, menu_file_, payload.get_as<std::string>("value"_key, std::string{}));
      linked_em = gs.event_manager;
    } else if (filled_menu_ && widget_id == delete_id_ && event_name == "clicked"_key) {
      delete_file(gs, menu_file_);
      linked_em = gs.event_manager;
    } else if (auto sc = rebuild_items_.find(widget_id); sc != rebuild_items_.end() && event_name == "clicked"_key) {
      rebuild(gs, sc->second);
    } else if (auto cap = caption_targets_.find(widget_id);
               cap != caption_targets_.end() && event_name == "changed"_key) {
      selected_path_ = cap->second;
      for (auto& t : tiles_)
        if (!t.is_folder)
          (*t.caption)["selected"_key] = t.target == selected_path_;
      for (const auto& e : entries_)
        if (e.relative_path == selected_path_ && gs.editor_manager) {
          gs.editor_manager->select_asset(e.drag_class, e.relative_path);
          show_world_of(*gs.editor_manager, e.drag_class, e.relative_path);
        }
      update_package_controls(gs);
    } else if (auto it = asset_targets_.find(widget_id);
               it != asset_targets_.end() && event_name == "clicked"_key) {
      if (gs.editor_manager) {
        gs.editor_manager->select_asset(it->second.first, it->second.second);
        show_world_of(*gs.editor_manager, it->second.first, it->second.second);
      }
    } else if (auto it = folder_targets_.find(widget_id); it != folder_targets_.end() && event_name == "dropped"_key) {
      create_prefab_from_drop(gs, it->second, payload);
    } else if (auto it = folder_targets_.find(widget_id); it != folder_targets_.end() && event_name == "clicked"_key) {
      current_folder_ = it->second;
      filter_.clear();
      rebuild_view(gs);
    } else if (widget_id == search_id_ && event_name == "changed"_key) {
      filter_ = payload.get_as<std::string>("value"_key, std::string{});
      rebuild_view(gs);
    } else if (widget_id == size_id_ && event_name == "changed"_key) {
      tile_size_ = payload.get_as<int32_t>("value"_key, tile_size_);
      resize_tiles();
    }
  }
  // Lock released: let the Inspector and Hierarchy see the new link.
  if (linked_em)
    linked_em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

// ── New, renamed and deleted assets ───────────────────────────────────────────

void asset_window::fill_tile_menu(context& gs, const std::string& path) {
  const auto tile = std::find_if(
      tiles_.begin(), tiles_.end(), [&](const tile_widgets& t) { return t.menu && !t.is_folder && t.target == path; });
  if (tile == tiles_.end())
    return;
  auto& c = ctx();
  if (filled_menu_ && filled_menu_ != tile->menu)
    set_children(filled_menu_, {});
  menu_items_.clear(c, gs);
  filled_menu_ = tile->menu;
  menu_file_ = path;
  const std::string filename = path.substr(path.rfind('/') + 1); // 0 without a folder
  const std::string base = tile->path + ".menu";

  auto rename = menu_items_.stamp(c, gs, "Menu"_key, base + ".rename");
  (*rename)["label"_key] = std::string{"Rename"};
  auto name = menu_items_.stamp(c, gs, "InputText"_key, base + ".rename.name");
  (*name)["label"_key] = std::string{"##name"};
  (*name)["value"_key] = filename.substr(0, filename.find('.'));
  (*name)["flags"_key] = int32_t{64}; // EnterReturnsTrue
  (*name)["width"_key] = ui_px(180.0f);
  (*name)["tooltip"_key] = std::string{"Press Enter to rename. References from other assets are not updated."};
  rename_id_ = wish_id_of(name);
  set_children(rename, {name});

  auto remove = menu_items_.stamp(c, gs, "Menu"_key, base + ".delete");
  (*remove)["label"_key] = std::string{"Delete"};
  auto confirm = menu_items_.stamp(c, gs, "MenuItem"_key, base + ".delete.confirm");
  (*confirm)["label"_key] = "Delete " + filename + " and its source files";
  delete_id_ = wish_id_of(confirm);
  set_children(remove, {confirm});

  set_children(filled_menu_, {rename, remove});
}

void asset_window::bake_new_meta(context& gs, const std::string& meta) {
  refresh_from_disk(gs); // the old files are gone already
  pending_meta_ = meta;
  rebuild(gs, rebuild_scope::meta);
}

void asset_window::create_new_asset(context& gs, const std::string& type) {
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty()) {
    log_warning(kLogAssets, "new asset: this session has no source asset directory");
    return;
  }
  std::string error;
  const auto meta = create_asset(gs.asset_manager->sources(), current_folder_, type, error);
  if (!meta) {
    log_warning(kLogAssets, "new asset: " + error);
    return;
  }
  log_info(kLogAssets, "created " + *meta);
  if (type != "package") // a declaration bakes nothing on its own
    bake_new_meta(gs, *meta);
}

void asset_window::rename_file(context& gs, std::string path, const std::string& name) {
  if (!gs.asset_manager)
    return;
  std::string error;
  const auto meta = rename_asset(gs.asset_manager->sources(), gs.resource_dir, path, name, error);
  if (!meta) {
    log_warning(kLogAssets, "rename " + path + ": " + error);
    return;
  }
  log_info(kLogAssets, "renamed " + path + " to " + name);
  selected_path_.clear();
  if (gs.editor_manager)
    gs.editor_manager->clear_selection();
  bake_new_meta(gs, *meta);
}

void asset_window::delete_file(context& gs, std::string path) {
  if (!gs.asset_manager)
    return;
  std::string error;
  if (!delete_asset(gs.asset_manager->sources(), gs.resource_dir, path, error)) {
    log_warning(kLogAssets, "delete " + path + ": " + error);
    return;
  }
  log_info(kLogAssets, "deleted " + path);
  selected_path_.clear();
  if (gs.editor_manager)
    gs.editor_manager->clear_selection();
  refresh_from_disk(gs);
}

void asset_window::create_prefab_from_drop(context& gs, const std::string& folder, const dynamic& payload) {
  if (!gs.editor_manager || !gs.scene_manager || payload.get_as<std::string>("type"_key, std::string{}) != "HierarchyObject")
    return;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  hash_t id = 0;
  try {
    id = static_cast<hash_t>(std::stoull(text));
  } catch (const std::exception&) {
    return;
  }
  const key_t scene_name = gs.editor_manager->active_scene();
  auto sc = gs.scene_manager->find(scene_name);
  object* obj = sc ? sc->find_object(key_t{id}) : nullptr;
  if (!obj)
    return;
  const std::string path = unique_prefab_path(gs.resource_dir, folder, obj->get_as<std::string>("name"_key));
  auto cmd = std::make_unique<create_prefab_command>(object_ref{scene_name, key_t{id}}, path, false);
  auto* raw = cmd.get();
  if (gs.editor_manager->execute(gs, std::move(cmd)) && !raw->error().empty())
    log_warning(kLogEditor, "cannot create prefab: " + raw->error());
  refresh_from_disk(gs);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_asset_window() {
  auto proto = dynamic_ptr{"AssetWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("AssetWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Unity-Project-Window-style asset browser: thumbnails every file under "
      "the session's sandboxed resource directory, draggable onto a compatible "
      "Inspector field to set it. See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<asset_window>("genie"_key, "AssetWindow"_key));
}

} // namespace bdg::genie
