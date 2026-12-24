// MIT License © 2026 Binary Dice Games
/// @file scene_preview_cache.cpp
#include "src/imgui/scene_preview_cache.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/logging/genie_log.hpp"
#include "src/perf/memory_report.hpp"
#include "src/render/deferred_renderer.hpp"

#include <stb_image.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <memory>

namespace bdg::genie {

namespace {

constexpr size_t kMaxLoads = 2; ///< Files decoded at the same time.
/// Uploaded in one frame, at least one picture: the largest there is.
constexpr uint64_t kMaxUploadBytes = uint64_t{kMaxPreviewPixels} * kMaxPreviewPixels * 4u;

uint64_t level_bytes(const scene_preview_info& info, int level) {
  return uint64_t{4} * static_cast<uint64_t>(scene_preview_level_size(info.width, level)) *
      static_cast<uint64_t>(scene_preview_level_size(info.height, level));
}

/// @brief The largest picture that has no screen pixel to spare: with it one
///        picture pixel covers at most one screen pixel.
int sharp_level(const scene_preview_info& info, float scale) {
  const float units_per_pixel = (info.area.max.x - info.area.min.x) / static_cast<float>(info.width);
  float covered = scale * units_per_pixel * 0.99f; // rounding must not cost a level
  int level = 0;
  for (; level < scene_preview_max_level(info.width, info.height) && covered * 2.0f <= 1.0f; ++level)
    covered *= 2.0f;
  return level;
}

/// @brief What the picture @p level shows: its last column and row can reach
///        past the full-size one's.
rect level_area(const scene_preview_info& info, int level) {
  const vec2 size = info.area.max - info.area.min;
  auto stretch = [&](int full) {
    return static_cast<float>(scene_preview_level_size(full, level) << level) / static_cast<float>(full);
  };
  return {info.area.min, info.area.min + vec2{size.x * stretch(info.width), size.y * stretch(info.height)}};
}

} // namespace

scene_preview_cache::decoded scene_preview_cache::decode(const std::string& file, int level, int width, int height) {
  auto read = [](const std::string& path) {
    decoded out;
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    int channels = 0;
    if (data.empty())
      return out;
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()), static_cast<int>(data.size()),
            &out.width, &out.height, &channels, 4),
        stbi_image_free);
    if (pixels)
      out.rgba.assign(pixels.get(), pixels.get() + static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4u);
    return out;
  };
  decoded out = read(scene_preview_level_file(file, level));
  if (!out.rgba.empty() && out.width == scene_preview_level_size(width, level) &&
      out.height == scene_preview_level_size(height, level))
    return out;
  if (level == 0)
    return {}; // rewritten since: its new write time loads it again
  // Previews from before there were smaller ones.
  out = read(file);
  if (out.rgba.empty() || out.width != width || out.height != height)
    return {};
  for (int i = 0; i < level; ++i)
    out.rgba = halve_scene_preview(out.rgba, out.width, out.height);
  return out;
}

void scene_preview_cache::drop(deferred_capable_renderer& gpu, texture& t) {
  if (t.handle)
    gpu.destroy_dynamic_texture(t.handle);
  resident_ -= t.bytes;
  t = {};
}

void scene_preview_cache::make_room(deferred_capable_renderer& gpu, uint64_t extra) {
  while (resident_ + extra > budget_) {
    texture* oldest = nullptr;
    for (auto& [file, e] : entries_)
      for (texture& t : e.levels)
        if (t.handle && t.last_used < frame_ && (!oldest || t.last_used < oldest->last_used))
          oldest = &t;
    if (!oldest)
      return;
    drop(gpu, *oldest);
  }
}

void scene_preview_cache::finish_loads(deferred_capable_renderer& gpu, int frame) {
  uint64_t uploaded = 0;
  for (auto it = loads_.begin(); it != loads_.end();) {
    if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready ||
        (uploaded > 0 && uploaded + it->bytes > kMaxUploadBytes)) {
      ++it;
      continue;
    }
    load done = std::move(*it);
    it = loads_.erase(it);
    const decoded image = done.result.get();
    entry& e = entries_[done.file];
    if (e.time != done.time)
      continue; // saved again meanwhile
    texture& t = e.levels[static_cast<size_t>(done.level)];
    drop(gpu, t);
    t.time = done.time;
    if (image.rgba.empty()) {
      t.failed = true;
      log_warning(kLogAssets, "could not read the preview " + done.file);
      continue;
    }
    t.handle = gpu.create_dynamic_texture(image.width, image.height);
    gpu.update_dynamic_texture(t.handle, image.rgba.data());
    perf::memory_monitor::instance().label(t.handle, perf::memory_category::textures, "Scene preview");
    t.area = level_area(done.info, done.level);
    t.bytes = done.bytes;
    t.last_used = frame; // about to be
    resident_ += t.bytes;
    uploaded += t.bytes;
  }
}

void scene_preview_cache::choose_targets() {
  // The largest pictures give way first: find a size limit that fits.
  uint64_t limit = 0;
  for (auto& [file, e] : entries_) {
    e.target = e.wanted;
    e.considered = e.wanted;
    if (e.wanted_frame == frame_)
      limit = std::max(limit, level_bytes(e.info, e.wanted));
  }
  for (;; limit /= 2) {
    uint64_t total = 0;
    bool can_shrink = false;
    for (auto& [file, e] : entries_) {
      if (e.wanted_frame != frame_)
        continue;
      const int smallest = scene_preview_max_level(e.info.width, e.info.height);
      while (e.target < smallest && level_bytes(e.info, e.target) > limit)
        ++e.target;
      can_shrink = can_shrink || e.target < smallest;
      total += level_bytes(e.info, e.target);
    }
    if (total <= budget_ || !can_shrink)
      return;
  }
}

void scene_preview_cache::start_loads(deferred_capable_renderer& gpu) {
  uint64_t coming = 0;
  for (const load& l : loads_)
    coming += l.bytes;
  busy_ = false;
  // Those with nothing to show first.
  for (const bool blank : {true, false})
    for (auto& [file, e] : entries_) {
      const texture& t = e.levels[static_cast<size_t>(e.target)];
      if (e.wanted_frame != frame_ || (t.time == e.time && (t.handle || t.failed)))
        continue;
      if (blank != std::none_of(e.levels.begin(), e.levels.end(), [](const texture& l) { return l.handle; }))
        continue;
      if (std::any_of(loads_.begin(), loads_.end(), [&](const load& l) { return l.file == file && l.time == e.time; }))
        continue;
      if (loads_.size() >= kMaxLoads) {
        busy_ = true;
        return;
      }
      load l{file, e.target, e.time, e.info, level_bytes(e.info, e.target), {}};
      make_room(gpu, coming + l.bytes);
      coming += l.bytes;
      l.result = std::async(std::launch::async, &scene_preview_cache::decode, file, e.target, e.info.width, e.info.height);
      loads_.push_back(std::move(l));
    }
}

void scene_preview_cache::begin_frame(deferred_capable_renderer& gpu, int frame) {
  if (gpu_ != &gpu) { // the textures went with their renderer
    entries_.clear();
    loads_.clear();
    resident_ = 0;
    gpu_ = &gpu;
  }
  // Until here, `frame_` is the last frame that drew: what it did not draw is
  // free to go, and nothing of this frame is drawn yet.
  finish_loads(gpu, frame);
  choose_targets();
  start_loads(gpu);
  make_room(gpu, 0);
  frame_ = frame;
}

std::optional<scene_preview_cache::picture> scene_preview_cache::acquire(deferred_capable_renderer& gpu,
    const std::string& file, std::filesystem::file_time_type time, const scene_preview_info& info, float scale) {
  if (const int frame = ImGui::GetFrameCount(); frame != frame_ || gpu_ != &gpu)
    begin_frame(gpu, frame);
  if (info.width <= 0 || info.height <= 0)
    return std::nullopt;

  entry& e = entries_[file];
  if (e.time != time) {
    e.time = time;
    e.info = info;
    e.target = sharp_level(info, scale);
    e.considered = kScenePreviewLevels;
    e.wanted_frame = -1;
  }
  const int level = sharp_level(info, scale);
  e.wanted = e.wanted_frame == frame_ ? std::min(e.wanted, level) : level; // drawn twice: the sharper
  e.wanted_frame = frame_;

  // The right one, or else the nearest, smaller or larger; one of the picture
  // before the last save only if there is nothing else.
  texture* best = nullptr;
  auto rank = [&](const texture& t) {
    const int l = static_cast<int>(&t - e.levels.data());
    return std::pair{t.time != time, std::abs(l - e.target)};
  };
  for (texture& t : e.levels)
    if (t.handle && (!best || rank(t) < rank(*best)))
      best = &t;
  const texture& target = e.levels[static_cast<size_t>(e.target)];
  if (level < e.considered || target.time != time || !(target.handle || target.failed))
    busy_ = true; // the next frame loads it
  if (!best)
    return std::nullopt;
  best->last_used = frame_;
  return picture{gpu.dynamic_texture_handle(best->handle), best->area};
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
