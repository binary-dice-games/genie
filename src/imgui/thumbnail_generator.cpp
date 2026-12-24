// MIT License © 2026 Binary Dice Games
/// @file thumbnail_generator.cpp
#include "src/imgui/thumbnail_generator.hpp"
#include "src/animation/animation_manager.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/logging/genie_log.hpp"
#include "src/render/png_encode.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/pose_component.hpp"
#include "src/toolchains/thumbnail.hpp"
#include "src/video/video_manager.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr int kThumbnailSize = 128;
constexpr int kMaxFramesPerJob = 240; ///< gives up waiting for asset loads
const key_t kScratchScene{"__thumbnail_scene"};

bool has_suffix(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/// @brief World-space bounds of everything drawable (mesh cells; other cell
///        kinds contribute their object's origin). Empty if nothing is.
bool scene_bounds(scene& sc, rect& out) {
  constexpr float inf = std::numeric_limits<float>::infinity();
  rect b{{inf, inf}, {-inf, -inf}};
  auto grow = [&](vec2 p) {
    b.min.x = std::min(b.min.x, p.x);
    b.min.y = std::min(b.min.y, p.y);
    b.max.x = std::max(b.max.x, p.x);
    b.max.y = std::max(b.max.y, p.y);
  };
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    for (const mesh_cell_ref& cell : lyr.query(rect{{-1e7f, -1e7f}, {1e7f, 1e7f}})) {
      if (!cell.obj)
        continue;
      const transform2d world = cell.obj->world_transform();
      auto* mesh = dynamic_cast<sprite_component*>(cell.obj->find_component("SpriteComponent"_key));
      if (cell.cell_index >= kTilemapCell || !mesh) {
        grow(world.apply({0.0f, 0.0f}));
        continue;
      }
      const rect local = mesh->local_cell_rect(cell.cell_index);
      grow(world.apply({local.min.x, local.min.y}));
      grow(world.apply({local.max.x, local.min.y}));
      grow(world.apply({local.max.x, local.max.y}));
      grow(world.apply({local.min.x, local.max.y}));
    }
  });
  if (b.min.x > b.max.x)
    return false;
  out = b;
  return true;
}

bool has_enabled_camera(scene& sc) {
  bool found = false;
  sc.for_each_component<camera_component>(
      "CameraComponent"_key, [&](layer&, object&, camera_component& cam) { found = found || cam.enabled(); });
  return found;
}

bool any_visible_pixel(const std::vector<uint8_t>& rgba) {
  for (size_t i = 3; i < rgba.size(); i += 4)
    if (rgba[i] != 0)
      return true;
  return false;
}


} // namespace

thumbnail_generator::write_result thumbnail_generator::write_png_atomically(
    const std::string& path, const std::filesystem::path& target, const std::vector<uint8_t>& rgba, int width,
    int height, const std::optional<scene_preview_info>& preview) {
  write_result result{path, false};
  if (preview && !write_preview_levels(target, rgba, width, height))
    return result;
  auto png = encode_png_rgba(rgba.data(), width, height, width * 4);
  if (preview)
    png = tag_scene_preview(png, *preview);
  if (png.empty())
    return result;
  auto tmp = target;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!out)
      return result;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, target, ec);
  result.ok = !ec;
  return result;
}

bool thumbnail_generator::write_preview_levels(
    const std::filesystem::path& target, std::vector<uint8_t> rgba, int width, int height) {
  const int last = scene_preview_max_level(width, height);
  for (int level = 1; level <= last; ++level) {
    rgba = halve_scene_preview(rgba, width, height);
    if (!write_png_atomically({}, scene_preview_level_file(target.string(), level), rgba, width, height).ok)
      return false;
  }
  return true;
}

bool thumbnail_generator::is_direct(const std::string& path) {
  return has_suffix(path, ".ttf") || has_suffix(path, ".otf") || has_suffix(path, ".ogv");
}

void thumbnail_generator::request(const std::string& path) {
  if (!known_.insert(path).second)
    return;
  (is_direct(path) ? direct_queue_ : queue_).push_back(path);
}

void thumbnail_generator::start_direct(context& gs, const std::string& path) {
  // Fonts and video need no GPU: render/decode and write on a worker thread.
  const std::filesystem::path source = gs.resource_dir / path;
  const std::filesystem::path target = gs.resource_dir / (path + ".thumbnail.png");
  writers_.push_back(std::async(std::launch::async, [path, source, target]() -> write_result {
    write_result result{path, false};
    std::vector<uint8_t> rgba;
    if (has_suffix(path, ".ttf") || has_suffix(path, ".otf")) {
      toolchains::thumbnail_image image;
      if (!toolchains::render_text_thumbnail(source, "Abc", image))
        return result;
      rgba = std::move(image.rgba);
    } else {
      if (!decode_video_thumbnail(source, kThumbnailSize, rgba))
        return result;
    }
    return write_png_atomically(path, target, rgba, kThumbnailSize, kThumbnailSize);
  }));
}

void thumbnail_generator::request_preview(const std::string& path, view_heading heading) {
  const std::string file = scene_preview_file(path, heading);
  if (std::find(queue_.begin(), queue_.end(), file) != queue_.end())
    return;
  known_.insert(file);
  queue_.push_front(file); // shown now, unlike most thumbnails
}

void thumbnail_generator::forget(const std::string& path) {
  known_.erase(path);
}

std::vector<std::string> thumbnail_generator::take_finished() {
  return std::exchange(finished_, {});
}

bool thumbnail_generator::busy() const {
  return !queue_.empty() || !direct_queue_.empty() || current_ || !writers_.empty();
}

bool thumbnail_generator::start(context& gs, const std::string& path) {
  std::shared_ptr<scene> sc;
  if (const auto preview = parse_scene_preview_file(path)) {
    sc = scene::load(preview->first, gs.resource_dir);
  } else if (has_suffix(path, ".scene")) {
    sc = scene::load(path, gs.resource_dir);
  } else if (has_suffix(path, ".prefab")) {
    if (!gs.prefab_manager)
      throw std::runtime_error("no prefab manager");
    auto expanded = gs.prefab_manager->expand(path);
    for_each_subtree_object(*expanded.root, [](object& o) { o["id"_key] = rmi::shared::generate_id(); });
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
    register_key_name(hash("Prefab"), "Prefab");
    sc->add_layer(key_t{"Prefab"}, lyr);
    const std::string root_name = expanded.root->get_as<std::string>("name"_key);
    static_cast<layer*>(lyr.get())
        ->add_object(key_t{root_name.empty() ? std::string{"Root"} : root_name},
            dynamic_ptr{std::static_pointer_cast<dynamic>(expanded.root)});
  } else {
    throw std::runtime_error("not a scene or prefab");
  }
  if (!sc)
    throw std::runtime_error("could not load");
  current_ = std::make_unique<job>();
  current_->path = path;
  current_->scene_ptr = std::move(sc);
  return true;
}

void thumbnail_generator::finish(context& gs, bool ok, std::vector<uint8_t> rgba) {
  const std::string path = current_->path;
  const auto preview = current_->preview;
  const int width = current_->width, height = current_->height;
  current_.reset();
  if (!ok || !any_visible_pixel(rgba)) {
    log_warning(kLogAssets, "thumbnail: nothing to draw for " + path);
    return;
  }
  const std::filesystem::path target = gs.resource_dir / (preview ? path : path + ".thumbnail.png");
  writers_.push_back(
      std::async(std::launch::async, [path, target, width, height, preview, rgba = std::move(rgba)]() -> write_result {
        return write_png_atomically(path, target, rgba, width, height, preview);
      }));
}

thumbnail_generator& thumbnails_of(context& gs) {
  if (!gs.thumbnails)
    gs.thumbnails = std::make_shared<thumbnail_generator>();
  gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
  return *gs.thumbnails;
}

void thumbnail_generator::pump(wish::imgui_renderer& r, context& gs) {
  // Never let an exception reach the render loop (it would terminate the app).
  try {
    step(r, gs);
  } catch (const std::exception& e) {
    log_warning(kLogAssets, std::string("thumbnail: ") + e.what());
    current_.reset();
  } catch (...) {
    log_warning(kLogAssets, "thumbnail: unknown error");
    current_.reset();
  }
}

void thumbnail_generator::step(wish::imgui_renderer& r, context& gs) {
  resource_dir_ = gs.resource_dir.string();
  // The render loop only draws frames while something is dirty: keep it going
  // for as long as there is work (renders, texture loads, file writes).
  if (busy())
    gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);

  bool wrote = false;
  for (auto it = writers_.begin(); it != writers_.end();) {
    if (it->wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      ++it;
      continue;
    }
    write_result result = it->get();
    if (result.ok) {
      finished_.push_back(result.path);
      known_.erase(result.path); // a later edit makes the sidecar stale: allow a new request
      wrote = true;
    } else
      log_warning(kLogAssets, "thumbnail: could not write the preview of " + result.path);
    it = writers_.erase(it);
  }

  if (wrote && gs.event_manager)
    gs.event_manager->send("on_asset_thumbnails_ready"_key, key_t{0U}, nullptr);

  if (!direct_queue_.empty() && writers_.size() < 2) {
    const std::string path = direct_queue_.front();
    direct_queue_.pop_front();
    start_direct(gs, path);
  }

  if (!gs.scene_manager)
    return;
  if (!current_) {
    if (queue_.empty())
      return;
    const std::string path = queue_.front();
    queue_.pop_front();
    try {
      start(gs, path);
    } catch (const std::exception& e) {
      log_warning(kLogAssets, "thumbnail: " + path + ": " + e.what());
      return;
    }
  }

  job& j = *current_;
  ++j.frames;

  // The scratch scene is registered only around the render so no per-frame
  // manager ever ticks it.
  scene& sc = *j.scene_ptr;
  rect bounds{};
  const auto preview_file = parse_scene_preview_file(j.path);
  const bool preview = preview_file.has_value();
  const view_heading heading = preview ? preview_file->second : view_heading::north;
  const world_plane plane = preview ? scene_plane(sc) : world_plane::floor;
  const auto content = preview ? scene_content_bounds(sc, plane, heading) : std::nullopt;
  const bool bounded = preview ? content.has_value() : scene_bounds(sc, bounds);
  const bool camera = !preview && has_enabled_camera(sc);
  if (!bounded && !camera) {
    // Meshes can size themselves from an image that is still decoding: retry.
    if (j.frames >= kMaxFramesPerJob) {
      log_warning(kLogAssets, "thumbnail: nothing to draw for " + j.path);
      current_.reset();
    }
    return;
  }
  offscreen_view view;
  view.use_scene_camera = camera;
  j.width = j.height = kThumbnailSize;
  if (preview) {
    // One pixel per unit, less for a scene too big for that.
    bounds = *content;
    const vec2 size = bounds.max - bounds.min;
    view.zoom = std::min(1.0f, static_cast<float>(kMaxPreviewPixels) / std::max(size.x, size.y));
    j.width = std::clamp(static_cast<int>(std::ceil(size.x * view.zoom)), 1, kMaxPreviewPixels);
    j.height = std::clamp(static_cast<int>(std::ceil(size.y * view.zoom)), 1, kMaxPreviewPixels);
    const vec2 center = (bounds.min + bounds.max) * 0.5f;
    const vec2 half = vec2{static_cast<float>(j.width), static_cast<float>(j.height)} * (0.5f / view.zoom);
    const vec2 camera_at = from_scene_preview(center, plane, heading);
    view.center_x = camera_at.x;
    view.center_y = camera_at.y;
    view.heading = heading;
    view.side = plane == world_plane::side;
    view.depth_row = 0.5f * sc.cell_size();
    view.skip_screen_space = true;
    j.preview = scene_preview_info{{center - half, center + half}, plane};
  } else if (bounded) {
    const float extent = std::max({bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, 1e-3f});
    view.center_x = (bounds.min.x + bounds.max.x) * 0.5f;
    view.center_y = (bounds.min.y + bounds.max.y) * 0.5f;
    view.zoom = std::clamp(static_cast<float>(kThumbnailSize) * 0.85f / extent, 0.001f, 64.0f);
  }

  // One animation tick picks each animated sprite's frame (no manager ticks the
  // scratch scene otherwise); harmless for scenes without any.
  if (gs.animation_manager)
    gs.animation_manager->tick(sc);

  const bool idle_before = !gs.asset_manager || gs.asset_manager->loading_count() == 0;
  gs.scene_manager->add_scratch(kScratchScene, j.scene_ptr);
  std::vector<uint8_t> rgba;
  bool rendered = false;
  try {
    rendered = render_scene_offscreen(r, gs, "__thumbnail_scene", j.width, j.height, view, rgba);
  } catch (const std::exception& e) {
    log_warning(kLogAssets, std::string("thumbnail: render failed: ") + e.what());
  }
  gs.scene_manager->unload(kScratchScene);
  ++j.renders;

  if (!rendered) {
    log_warning(kLogAssets, "thumbnail: offscreen rendering is unavailable for " + j.path);
    current_.reset();
    return;
  }
  const bool idle_after = !gs.asset_manager || gs.asset_manager->loading_count() == 0;
  // Final once an earlier render has already requested every asset and
  // nothing was loading before or after this one (or we ran out of patience).
  if ((idle_before && idle_after && j.renders >= 2) || j.frames >= kMaxFramesPerJob)
    finish(gs, true, std::move(rgba));
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
