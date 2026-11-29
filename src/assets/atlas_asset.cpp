// MIT License © 2026 Binary Dice Games
/// @file atlas_asset.cpp
#include "src/assets/atlas_asset.hpp"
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
  std::ifstream file(resolved_path);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty())
    return false;

  dynamic_ptr manifest;
  try {
    manifest = extensions::from_json(text);
  } catch (const std::exception&) {
    return false;
  }
  if (!manifest)
    return false;

  int32_t page_size = manifest->get_as<int32_t>("page_size"_key, 0);
  if (page_size <= 0)
    return false;

  auto* channels_field = manifest->findField<dynamic_ptr>("channels"_key);
  if (!channels_field || !*channels_field)
    return false;
  const dynamic_ptr& channels = *channels_field;
  int32_t albedo_pages = channels->get_as<int32_t>(channel_field_key(atlas_channel::Albedo), 0);
  int32_t normal_pages = channels->get_as<int32_t>(channel_field_key(atlas_channel::Normal), 0);
  if (albedo_pages <= 0)
    return false; // Every atlas has at least an albedo page set.

  auto* images_field = manifest->findField<dynamic_ptr>("images"_key);
  if (!images_field || !*images_field)
    return false;
  const dynamic_ptr& images_array = *images_field;

  std::unordered_map<std::string, atlas_image_entry> images;
  for (size_t i = 0; i < images_array->size(); ++i) {
    field& entry_field = (*images_array)[i];
    if (!entry_field.is<dynamic_ptr>())
      continue;
    dynamic_ptr entry = entry_field.as<dynamic_ptr>();
    if (!entry)
      continue;

    std::string name = entry->get_as<std::string>("name"_key, "");
    if (name.empty())
      continue;
    int32_t page = entry->get_as<int32_t>("page"_key, -1);
    int32_t x = entry->get_as<int32_t>("x"_key, 0);
    int32_t y = entry->get_as<int32_t>("y"_key, 0);
    int32_t w = entry->get_as<int32_t>("w"_key, 0);
    int32_t h = entry->get_as<int32_t>("h"_key, 0);
    if (page < 0 || w <= 0 || h <= 0)
      continue;

    atlas_image_entry image;
    image.page = page;
    float inv = 1.0f / static_cast<float>(page_size);
    image.uv = rect{
        {static_cast<float>(x) * inv, static_cast<float>(y) * inv},
        {static_cast<float>(x + w) * inv, static_cast<float>(y + h) * inv}};
    image.anim = entry->get_as<std::string>("anim"_key, "");
    image.frame = entry->get_as<int32_t>("frame"_key, -1);
    // "pivot" (spec/27_sprite_sorting/DESIGN.md section 3.4): only written
    // for non-centre pivots; absent or malformed reads as the centre.
    if (const field* pivot = entry->findField("pivot"_key)) {
      std::vector<float> v;
      if (pivot->is<std::vector<float>>())
        v = pivot->as<std::vector<float>>();
      else if (pivot->is<std::vector<int32_t>>())
        for (int32_t c : pivot->as<std::vector<int32_t>>())
          v.push_back(static_cast<float>(c));
      if (v.size() == 2 && std::isfinite(v[0]) && std::isfinite(v[1]))
        image.pivot = {v[0], v[1]};
    }
    // "slice" (spec/30_tilemaps/DESIGN.md section 3.5); malformed entries
    // are ignored, leaving an ordinary image.
    if (const dynamic_ptr* slice = entry->findField<dynamic_ptr>("slice"_key); slice && *slice) {
      atlas_slice sl;
      sl.source = (*slice)->get_as<std::string>("source"_key, "");
      sl.col = (*slice)->get_as<int32_t>("col"_key, -1);
      sl.row = (*slice)->get_as<int32_t>("row"_key, -1);
      sl.cols = (*slice)->get_as<int32_t>("cols"_key, 0);
      sl.rows = (*slice)->get_as<int32_t>("rows"_key, 0);
      if (!sl.source.empty() && sl.col >= 0 && sl.row >= 0 && sl.col < sl.cols && sl.row < sl.rows)
        image.slice = sl;
    }
    images[name] = image;
  }
  if (images.empty())
    return false;

  // "filter" (spec/13_asset_toolchains/DESIGN.md): absent in manifests baked
  // before it existed, which keeps their linear sampling.
  std::string filter = manifest->get_as<std::string>("filter"_key, std::string{"linear"});
  filter_ = filter == "nearest" ? texture_filter::Nearest : texture_filter::Linear;

  page_size_ = page_size;
  albedo_pages_ = albedo_pages;
  normal_pages_ = normal_pages;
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
