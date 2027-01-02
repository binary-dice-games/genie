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

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Counts atlas loads of the process; an atlas's generation is its number.
std::atomic<uint64_t> last_generation{0};
/// Those whose content is in place. Counted after it is published: a reader
/// that sees the new count also sees the new images.
std::atomic<uint64_t> published_loads{0};

} // namespace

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

  if (manifest.images.empty() || manifest.images_by_name.size() != manifest.images.size())
    return false; // no usable image, or build_atlas_tables() was not called

  std::vector<atlas_image_entry> images;
  images.reserve(manifest.images.size());
  const float inv_w = 1.0f / static_cast<float>(manifest.page_width);
  const float inv_h = 1.0f / static_cast<float>(manifest.page_height);
  for (const auto& entry : manifest.images) {
    atlas_image_entry image;
    image.name = entry.name;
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
    image.diamond = entry.diamond;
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
    images.push_back(std::move(image));
  }

  content next;
  next.generation = last_generation.fetch_add(1, std::memory_order_relaxed) + 1;
  next.filter = texture_filter_named(manifest.filter).value_or(texture_filter::Linear);
  next.mip_levels = std::clamp(manifest.mip_levels, 0, kMaxMipLevels);
  next.page_size = {static_cast<float>(manifest.page_width), static_cast<float>(manifest.page_height)};
  next.albedo_pages = manifest.albedo_pages;
  next.normal_pages = manifest.normal_pages;
  next.images = std::move(images);
  next.images_by_name = manifest.images_by_name;
  next.sequences = manifest.sequences;
  next.sets = manifest.sets;
  content_.set(std::move(next));
  published_loads.fetch_add(1, std::memory_order_release);
  return true;
}

namespace {

/// The set of @p name among @p sets (sorted by name, stills first), or -1.
int32_t find_set(const std::vector<baked::atlas_set_record>& sets, std::string_view name, bool animated) {
  const auto it = std::lower_bound(sets.begin(), sets.end(), std::pair{name, animated},
      [](const baked::atlas_set_record& s, const auto& key) {
        return s.name != key.first ? s.name < key.first : s.animated < key.second;
      });
  return it != sets.end() && it->name == name && it->animated == animated ? static_cast<int32_t>(it - sets.begin())
                                                                         : -1;
}

} // namespace

// Each of these takes the content once, so its parts belong together.

int32_t atlas_asset::content::image_index(std::string_view name) const {
  const auto it = std::lower_bound(images_by_name.begin(), images_by_name.end(), name,
      [&](int32_t i, std::string_view n) { return images[static_cast<size_t>(i)].name < n; });
  if (it != images_by_name.end() && images[static_cast<size_t>(*it)].name == name)
    return *it;
  const int32_t set = find_set(sets, name, false);
  return set < 0 ? -1 : sets[static_cast<size_t>(set)].first[0];
}

int32_t atlas_asset::image_index(std::string_view name) const {
  return content_->image_index(name);
}

atlas_handle atlas_asset::find_still(std::string_view name) const {
  const content& c = *content_;
  const int32_t index = c.image_index(name);
  if (index < 0)
    return {c.generation, {}};
  const bool own = c.images[static_cast<size_t>(index)].name == name;
  return {c.generation, {index, 1}, own ? -1 : find_set(c.sets, name, false)};
}

atlas_handle atlas_asset::find_animation(std::string_view full_anim) const {
  const content& c = *content_;
  if (!c.generation)
    return {};
  const auto it = std::lower_bound(c.sequences.begin(), c.sequences.end(), full_anim,
      [](const baked::atlas_sequence_record& s, std::string_view n) { return s.name < n; });
  if (it != c.sequences.end() && it->name == full_anim)
    return {c.generation, {it->first, it->count}};
  const int32_t index = find_set(c.sets, full_anim, true);
  if (index < 0)
    return {c.generation, {}};
  const auto& set = c.sets[static_cast<size_t>(index)];
  return {c.generation, {set.first[0], set.count}, index};
}

std::optional<atlas_image_entry> atlas_asset::find_image(const std::string& name) const {
  const content& c = *content_;
  const int32_t index = c.image_index(name);
  if (index < 0)
    return std::nullopt;
  return c.images[static_cast<size_t>(index)];
}

std::vector<std::string> atlas_asset::animation_frames(const std::string& full_anim) const {
  std::vector<std::string> names;
  const atlas_handle handle = find_animation(full_anim);
  names.reserve(static_cast<size_t>(handle.sequence.count));
  for (int32_t i = 0; i < handle.sequence.count; ++i)
    if (const atlas_image_entry* entry = image_of(handle, i))
      names.push_back(entry->name);
  return names;
}

std::vector<std::string> atlas_asset::image_names() const {
  std::vector<std::string> names;
  const content& c = *content_;
  names.reserve(c.images_by_name.size());
  for (int32_t i : c.images_by_name)
    names.push_back(c.images[static_cast<size_t>(i)].name);
  return names;
}

std::vector<std::pair<std::string, atlas_slice>> atlas_asset::slices_of(const std::string& source) const {
  // One entry per piece position: the plain piece, or the lowest frame of an
  // animated one.
  std::map<std::pair<int32_t, int32_t>, std::pair<int32_t, std::pair<std::string, atlas_slice>>> pieces;
  for (const atlas_image_entry& entry : content_->images) {
    if (!entry.slice || entry.slice->source != source)
      continue;
    auto key = std::make_pair(entry.slice->row, entry.slice->col);
    auto it = pieces.find(key);
    if (it == pieces.end() || entry.frame < it->second.first)
      pieces[key] = {entry.frame, {entry.name, *entry.slice}};
  }
  std::vector<std::pair<std::string, atlas_slice>> result;
  result.reserve(pieces.size());
  for (auto& [key, value] : pieces)
    result.push_back(std::move(value.second));
  return result;
}

std::vector<std::string> atlas_asset::slice_sources() const {
  std::set<std::string> sources;
  for (const atlas_image_entry& entry : content_->images)
    if (entry.slice)
      sources.insert(entry.slice->source);
  return {sources.begin(), sources.end()};
}

std::vector<std::string> atlas_asset::animation_names(const std::string& base_name) const {
  const std::string prefix = base_name + "_";
  std::vector<std::string> result;
  const content& c = *content_;
  for (const auto& set : c.sets)
    if (set.animated && set.name.compare(0, prefix.size(), prefix) == 0)
      result.push_back(set.name.substr(prefix.size()));
  for (const auto& sequence : c.sequences) // sorted by name
    if (sequence.name.compare(0, prefix.size(), prefix) == 0)
      result.push_back(sequence.name.substr(prefix.size()));
  return result;
}

std::vector<std::string> atlas_asset::animation_frame_names(
    const std::string& base_name, const std::string& animation_name) const {
  return animation_frames(base_name + "_" + animation_name);
}

int32_t atlas_asset::page_count(atlas_channel channel) const {
  switch (channel) {
    case atlas_channel::Albedo:
      return content_->albedo_pages;
    case atlas_channel::Normal:
      return content_->normal_pages;
  }
  return 0;
}

ImTextureID atlas_asset::cached_page_texture(atlas_channel channel, int32_t page_index) const {
  if (page_texture_generation_ != generation())
    return {}; // the pages are different images since a reload
  auto it = page_texture_cache_.find(page_cache_key(channel, page_index));
  return it == page_texture_cache_.end() ? ImTextureID{} : it->second;
}

void atlas_asset::set_cached_page_texture(atlas_channel channel, int32_t page_index, ImTextureID id) {
  if (const uint64_t now = generation(); page_texture_generation_ != now) {
    page_texture_cache_.clear();
    page_texture_generation_ = now;
  }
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

uint64_t atlas_asset::load_count() {
  return published_loads.load(std::memory_order_acquire);
}

uint64_t atlas_asset::started_load_count() {
  return last_generation.load(std::memory_order_acquire);
}

} // namespace bdg::genie
