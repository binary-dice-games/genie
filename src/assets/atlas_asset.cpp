// MIT License © 2026 Binary Dice Games
/// @file atlas_asset.cpp
#include "src/assets/atlas_asset.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <cmath>
#include <fstream>
#include <iterator>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

const char* channel_suffix(atlas_channel c) {
  switch (c) {
    case atlas_channel::Albedo:
      return "albedo";
    case atlas_channel::Normal:
      return "normal";
  }
  return "albedo";
}

key_t channel_field_key(atlas_channel c) {
  return key_t{std::string(channel_suffix(c))};
}

/// @brief Combines (channel, page) into one lookup key for
///        `page_texture_cache_` -- page indices never approach 2^32, so
///        packing them into the high bits alongside the channel leaves no
///        realistic collision.
uint64_t page_cache_key(atlas_channel channel, int32_t page_index) {
  return (static_cast<uint64_t>(channel) << 32) | static_cast<uint32_t>(page_index);
}

} // namespace

std::optional<std::pair<std::string, std::string>> split_atlas_reference(const std::string& reference) {
  auto pos = reference.find('#');
  if (pos == std::string::npos || pos == 0 || pos + 1 == reference.size())
    return std::nullopt;
  return std::make_pair(reference.substr(0, pos), reference.substr(pos + 1));
}

std::string atlas_page_relative_path(
    const std::string& atlas_relative_path, atlas_channel channel, int32_t page_index) {
  std::filesystem::path p{atlas_relative_path};
  std::string stem = (p.parent_path() / p.stem()).generic_string();
  return stem + "." + channel_suffix(channel) + "." + std::to_string(page_index) + ".png";
}

bool atlas_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto bytes = vfs::read_all(resolved_path);
  if (!bytes || bytes->empty())
    return false;
  baked::atlas_data manifest;
  try {
    manifest = baked::decode_atlas(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
  } catch (const std::exception& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  return apply(manifest);
}

bool atlas_asset::apply(const baked::atlas_data& manifest) {
  if (manifest.page_width <= 0 || manifest.page_height <= 0 || manifest.albedo_pages <= 0)
    return false; // Every atlas has at least an albedo page set.

  std::unordered_map<std::string, atlas_image_entry> images;
  const float inv_w = 1.0f / static_cast<float>(manifest.page_width);
  const float inv_h = 1.0f / static_cast<float>(manifest.page_height);
  for (const auto& entry : manifest.images) {
    if (entry.name.empty() || entry.page < 0 || entry.w <= 0 || entry.h <= 0)
      continue;
    atlas_image_entry image;
    image.page = entry.page;
    image.uv = rect{
        {static_cast<float>(entry.x) * inv_w, static_cast<float>(entry.y) * inv_h},
        {static_cast<float>(entry.x + entry.w) * inv_w, static_cast<float>(entry.y + entry.h) * inv_h}};
    image.anim = entry.anim;
    image.frame = entry.frame;
    // Pivot (spec/27_sprite_sorting/DESIGN.md section 3.4): a non-finite
    // value reads as the centre.
    if (std::isfinite(entry.pivot_x) && std::isfinite(entry.pivot_y))
      image.pivot = {entry.pivot_x, entry.pivot_y};
    // Slice (spec/30_tilemaps/DESIGN.md section 3.5); a malformed one is
    // ignored, leaving an ordinary image.
    if (const auto& sl = entry.slice;
        sl && !sl->source.empty() && sl->col >= 0 && sl->row >= 0 && sl->col < sl->cols && sl->row < sl->rows)
      image.slice = atlas_slice{sl->source, sl->col, sl->row, sl->cols, sl->rows};
    image.pixel_size = {static_cast<float>(entry.w), static_cast<float>(entry.h)};
    image.border = {static_cast<float>(std::max(0, entry.border[0])), static_cast<float>(std::max(0, entry.border[1])),
        static_cast<float>(std::max(0, entry.border[2])), static_cast<float>(std::max(0, entry.border[3]))};
    // Named pivots and collider (spec/27_sprite_sorting sections 3.6, 3.7);
    // non-finite or malformed ones are dropped.
    for (const auto& pt : entry.points)
      if (!pt.name.empty() && std::isfinite(pt.x) && std::isfinite(pt.y)) {
        // Events key each point by its name: scripts read the name back.
        bison::register_key_name(bison::key_t{pt.name}.id, pt.name);
        image.points.push_back({pt.name, {pt.x, pt.y}});
      }
    std::sort(image.points.begin(), image.points.end(),
        [](const atlas_point& a, const atlas_point& b) { return a.name < b.name; });
    const auto shape_of = [](const baked::atlas_collider_record& c) -> std::optional<atlas_collider> {
      const auto& v = c.values;
      if (!std::all_of(v.begin(), v.end(), [](float f) { return std::isfinite(f); }))
        return std::nullopt;
      atlas_collider col;
      if (c.shape == "box" && v.size() == 4 && v[2] > 0 && v[3] > 0) {
        col.shape = atlas_collider::kind::Box;
        col.box = rect{{v[0], v[1]}, {v[0] + v[2], v[1] + v[3]}};
        return col;
      }
      if (c.shape == "circle" && v.size() == 3 && v[2] > 0) {
        col.shape = atlas_collider::kind::Circle;
        col.centre = {v[0], v[1]};
        col.radius = v[2];
        return col;
      }
      return std::nullopt;
    };
    if (entry.collider)
      image.collider = shape_of(*entry.collider);
    if (entry.occluder)
      image.occluder = shape_of(*entry.occluder);
    images[entry.name] = image;
  }
  if (images.empty())
    return false;

  filter_ = manifest.filter == "nearest" ? texture_filter::Nearest : texture_filter::Linear;
  page_size_ = {static_cast<float>(manifest.page_width), static_cast<float>(manifest.page_height)};
  // A reload after a rebake: the pages are different images now.
  page_texture_cache_.clear();
  albedo_pages_ = manifest.albedo_pages;
  normal_pages_ = manifest.normal_pages;
  images_ = std::move(images);
  animation_frames_cache_.clear();
  return true;
}

std::optional<atlas_image_entry> atlas_asset::find_image(const std::string& name) const {
  auto it = images_.find(name);
  if (it == images_.end())
    return std::nullopt;
  return it->second;
}

const std::vector<std::string>& atlas_asset::animation_frames(const std::string& full_anim) const {
  auto it = animation_frames_cache_.find(full_anim);
  if (it != animation_frames_cache_.end())
    return it->second;
  std::vector<std::pair<int32_t, std::string>> frames;
  for (const auto& [name, entry] : images_)
    if (entry.anim == full_anim)
      frames.emplace_back(entry.frame, name);
  std::sort(frames.begin(), frames.end());
  std::vector<std::string> names;
  for (auto& [frame, name] : frames)
    names.push_back(std::move(name));
  return animation_frames_cache_.emplace(full_anim, std::move(names)).first->second;
}

std::vector<std::string> atlas_asset::image_names() const {
  std::vector<std::string> names;
  names.reserve(images_.size());
  for (const auto& [name, entry] : images_)
    names.push_back(name);
  std::sort(names.begin(), names.end());
  return names;
}

std::vector<std::pair<std::string, atlas_slice>> atlas_asset::slices_of(const std::string& source) const {
  // One entry per piece position: the plain piece, or the lowest frame of an
  // animated one.
  std::map<std::pair<int32_t, int32_t>, std::pair<int32_t, std::pair<std::string, atlas_slice>>> pieces;
  for (const auto& [name, entry] : images_) {
    if (!entry.slice || entry.slice->source != source)
      continue;
    auto key = std::make_pair(entry.slice->row, entry.slice->col);
    auto it = pieces.find(key);
    if (it == pieces.end() || entry.frame < it->second.first)
      pieces[key] = {entry.frame, {name, *entry.slice}};
  }
  std::vector<std::pair<std::string, atlas_slice>> result;
  result.reserve(pieces.size());
  for (auto& [key, value] : pieces)
    result.push_back(std::move(value.second));
  return result;
}

std::vector<std::string> atlas_asset::slice_sources() const {
  std::set<std::string> sources;
  for (const auto& [name, entry] : images_)
    if (entry.slice)
      sources.insert(entry.slice->source);
  return {sources.begin(), sources.end()};
}

std::vector<std::string> atlas_asset::animation_names(const std::string& base_name) const {
  std::string prefix = base_name + "_";
  std::unordered_set<std::string> seen;
  for (const auto& [name, entry] : images_) {
    if (entry.anim.empty() || entry.anim.compare(0, prefix.size(), prefix) != 0)
      continue;
    seen.insert(entry.anim.substr(prefix.size()));
  }
  std::vector<std::string> result(seen.begin(), seen.end());
  std::sort(result.begin(), result.end());
  return result;
}

std::vector<std::string> atlas_asset::animation_frame_names(
    const std::string& base_name, const std::string& animation_name) const {
  std::string full_anim = base_name + "_" + animation_name;
  std::vector<std::pair<int32_t, std::string>> frames;
  for (const auto& [name, entry] : images_) {
    if (entry.anim == full_anim)
      frames.emplace_back(entry.frame, name);
  }
  std::sort(frames.begin(), frames.end());
  std::vector<std::string> result;
  result.reserve(frames.size());
  for (auto& [frame, name] : frames)
    result.push_back(std::move(name));
  return result;
}

int32_t atlas_asset::page_count(atlas_channel channel) const {
  switch (channel) {
    case atlas_channel::Albedo:
      return albedo_pages_;
    case atlas_channel::Normal:
      return normal_pages_;
  }
  return 0;
}

ImTextureID atlas_asset::cached_page_texture(atlas_channel channel, int32_t page_index) const {
  auto it = page_texture_cache_.find(page_cache_key(channel, page_index));
  return it == page_texture_cache_.end() ? ImTextureID{} : it->second;
}

void atlas_asset::set_cached_page_texture(atlas_channel channel, int32_t page_index, ImTextureID id) {
  page_texture_cache_[page_cache_key(channel, page_index)] = id;
}

void register_atlas_asset() {
  auto proto = dynamic_ptr{"AtlasAsset"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Atlas Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("atlas")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A parsed .atlas texture-atlas manifest -- page size, channels present, and "
                        "each packed image's page/UV rect."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<atlas_asset>("genie"_key, "AtlasAsset"_key));
}

} // namespace bdg::genie
