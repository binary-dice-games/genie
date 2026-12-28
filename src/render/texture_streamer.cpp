// MIT License © 2026 Binary Dice Games
/// @file texture_streamer.cpp
#include "src/render/texture_streamer.hpp"
#include "src/packaging/vfs.hpp"
#include "src/render/deferred_renderer.hpp"

#include <stb_image.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace bdg::genie {

namespace {

/// Decodes running at a time, and decoded pixels at which no more start.
constexpr size_t kMaxDecodes = 4;
constexpr size_t kMaxWaitingBytes = 64u << 20;
/// Rows per upload: 256 rows of a 4096 px page are 4 MiB.
constexpr int kBandRows = 256;

} // namespace

bool texture_streamer::request(const std::string& file, const std::string& name) {
  if (failed_.count(file))
    return false;
  if (names_by_file_.emplace(file, name).second)
    queued_.push_back({file, name});
  names_.insert(name);
  return true;
}

void texture_streamer::finish(const std::string& file) {
  if (const auto it = names_by_file_.find(file); it != names_by_file_.end()) {
    names_.erase(it->second);
    names_by_file_.erase(it);
  }
}

bool texture_streamer::pump(deferred_capable_renderer& gpu, load_pool& pool, float budget_ms) {
  if (names_by_file_.empty())
    return false;
  std::vector<image> decoded = std::exchange(*decoded_->wlock(), {});
  for (image& ready : decoded) {
    --decoding_;
    if (ready.rgba.empty()) {
      failed_.insert(ready.file);
      finish(ready.file);
    } else {
      uploads_.push_back(std::move(ready));
    }
  }

  const auto start = std::chrono::steady_clock::now();
  while (!uploads_.empty()) {
    image& next = uploads_.front();
    if (!gpu.has_cached_texture(next.file)) { // an offscreen render may have loaded it
      const int rows = std::min(kBandRows, next.height - next.next_row);
      gpu.upload_texture_rows(next.file, next.width, next.height, next.rgba.data(), next.next_row, rows);
      next.next_row += rows;
    } else {
      next.next_row = next.height;
    }
    if (next.next_row >= next.height) {
      finish(next.file);
      uploads_.pop_front();
    }
    const std::chrono::duration<float, std::milli> spent = std::chrono::steady_clock::now() - start;
    if (spent.count() >= budget_ms)
      break;
  }

  size_t waiting = 0;
  for (const image& i : uploads_)
    waiting += i.rgba.size();
  while (!queued_.empty() && decoding_ < kMaxDecodes && waiting < kMaxWaitingBytes) {
    ++decoding_;
    pool.submit([file = std::move(queued_.front().file), results = decoded_]() -> load_pool::finisher {
      image out;
      out.file = file;
      int channels = 0;
      stbi_uc* pixels = nullptr;
      if (const auto data = vfs::read_all(file))
        pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data->data()), static_cast<int>(data->size()),
            &out.width, &out.height, &channels, 4);
      if (pixels) {
        out.rgba.assign(pixels, pixels + static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4u);
        stbi_image_free(pixels);
      }
      results->wlock()->push_back(std::move(out));
      return {};
    });
    queued_.pop_front();
  }
  return !names_by_file_.empty();
}

} // namespace bdg::genie
