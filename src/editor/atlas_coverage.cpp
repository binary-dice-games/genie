// MIT License © 2026 Binary Dice Games
/// @file atlas_coverage.cpp
/// @brief Implementation of the atlas coverage measurement.

#include "src/editor/atlas_coverage.hpp"
#include "src/editor/asset_settings_commands.hpp"
#include "src/baked/baked_file.hpp"
#include "src/perf/memory_report.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cstdio>

namespace bdg::genie {

uint64_t atlas_coverage::total_px() const {
  return static_cast<uint64_t>(page_width) * static_cast<uint64_t>(page_height) * static_cast<uint64_t>(pages);
}

uint64_t atlas_coverage::unused_px() const {
  const uint64_t used = sprite_px + padding_px;
  return used < total_px() ? total_px() - used : 0;
}

uint64_t atlas_coverage::bytes() const {
  return static_cast<uint64_t>(page_width) * static_cast<uint64_t>(page_height) *
      static_cast<uint64_t>(pages + normal_pages) * 4;
}

uint64_t atlas_coverage::unused_bytes() const {
  return static_cast<uint64_t>(static_cast<double>(bytes()) * fraction(unused_px()));
}

double atlas_coverage::fraction(uint64_t px) const {
  return total_px() ? static_cast<double>(px) / static_cast<double>(total_px()) : 0.0;
}

atlas_coverage measure_atlas(const baked::atlas_data& data, int32_t padding) {
  atlas_coverage out;
  out.page_width = data.page_width;
  out.page_height = data.page_height;
  out.pages = data.albedo_pages;
  out.normal_pages = data.normal_pages;
  for (const auto& image : data.images) {
    const int64_t x0 = std::max(image.x - padding, 0);
    const int64_t y0 = std::max(image.y - padding, 0);
    const int64_t x1 = std::min(image.x + image.w + padding, data.page_width);
    const int64_t y1 = std::min(image.y + image.h + padding, data.page_height);
    const int64_t sprite = static_cast<int64_t>(image.w) * image.h;
    out.sprite_px += static_cast<uint64_t>(sprite);
    out.padding_px += static_cast<uint64_t>(std::max<int64_t>((x1 - x0) * (y1 - y0) - sprite, 0));
  }
  return out;
}

int32_t atlas_padding(context& gs, const std::string& atlas_path) {
  const asset_files files = find_asset_files(gs, atlas_path);
  if (!files.meta.empty())
    if (const auto meta = read_json_file(files.meta))
      return meta->value("padding", 1);
  return 1;
}

std::vector<atlas_report> scan_atlases(context& gs) {
  std::vector<atlas_report> out;
  std::error_code ec;
  auto it = std::filesystem::recursive_directory_iterator(
      gs.resource_dir, std::filesystem::directory_options::skip_permission_denied, ec);
  for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec) || it->path().extension() != ".atlas")
      continue;
    baked::atlas_data data;
    try {
      const auto bytes = baked::read_file(it->path());
      data = baked::decode_atlas(bytes.data(), bytes.size());
    } catch (const std::exception&) {
      continue; // stale or broken: the Log reports it when it is loaded
    }
    const std::string path = it->path().lexically_relative(gs.resource_dir).generic_string();
    atlas_report report;
    report.path = path;
    if (!data.images.empty())
      report.first_image = data.images.front().name;
    report.coverage = measure_atlas(data, atlas_padding(gs, path));
    out.push_back(std::move(report));
  }
  std::sort(out.begin(), out.end(), [](const atlas_report& a, const atlas_report& b) {
    const uint64_t ua = a.coverage.unused_bytes(), ub = b.coverage.unused_bytes();
    return ua != ub ? ua > ub : a.path < b.path;
  });
  return out;
}

std::string percent_text(double fraction) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.1f%%", fraction * 100.0);
  return buf;
}

std::string describe_coverage(const atlas_coverage& c) {
  return "Sprites " + percent_text(c.fraction(c.sprite_px)) + " · Padding " +
      percent_text(c.fraction(c.padding_px)) + " · Unused " + percent_text(c.fraction(c.unused_px())) + " (" +
      perf::format_bytes(c.unused_bytes()) + " of " + perf::format_bytes(c.bytes()) + ")";
}

} // namespace bdg::genie
