// MIT License © 2026 Binary Dice Games
/// @file texture_atlas_toolchain.cpp
#include "src/toolchains/texture_atlas_toolchain.hpp"

#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_file.hpp"
#include "src/math/texture_filter.hpp"
#include "src/toolchains/atlas_naming.hpp"
#include "src/toolchains/slice_grid.hpp"

#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#include <stb_rect_pack.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <unordered_map>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

// ── Naming convention parser ────────────────────────────────────────────

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool is_all_digits(const std::string& s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

std::vector<std::string> split_underscore(const std::string& s) {
  std::vector<std::string> tokens;
  size_t start = 0;
  while (start <= s.size()) {
    size_t pos = s.find('_', start);
    if (pos == std::string::npos) {
      tokens.push_back(s.substr(start));
      break;
    }
    tokens.push_back(s.substr(start, pos - start));
    start = pos + 1;
  }
  return tokens;
}

std::string join_underscore(const std::vector<std::string>& tokens, size_t begin, size_t end) {
  std::string out;
  for (size_t i = begin; i < end; ++i) {
    if (!out.empty())
      out += '_';
    out += tokens[i];
  }
  return out;
}

std::optional<atlas_channel> channel_from_token(const std::string& token) {
  std::string t = to_lower(token);
  if (t == "color" || t == "albedo")
    return atlas_channel::Albedo;
  if (t == "normal")
    return atlas_channel::Normal;
  if (t == "depth")
    return atlas_channel::Depth;
  return std::nullopt;
}

const char* channel_name(atlas_channel c) {
  switch (c) {
    case atlas_channel::Albedo:
      return "albedo";
    case atlas_channel::Normal:
      return "normal";
    case atlas_channel::Depth:
      return "depth";
  }
  return "albedo";
}

// ── Directory scan + logical-image grouping ─────────────────────────────

const std::vector<std::string>& source_image_extensions() {
  static const std::vector<std::string> kExts{".png", ".jpg", ".jpeg", ".bmp", ".tga"};
  return kExts;
}

bool is_source_image_extension(const std::string& ext) {
  std::string e = to_lower(ext);
  const auto& exts = source_image_extensions();
  return std::find(exts.begin(), exts.end(), e) != exts.end();
}

/// @brief One (base_name, anim_name, frame) logical image, collecting up to
///        one source file per channel -- see this file's header comment on
///        `texture_atlas_toolchain::process()`.
struct logical_image {
  std::string base_name;
  std::string anim_name;
  int frame = -1;
  std::unordered_map<int, std::filesystem::path> channel_files; // keyed by atlas_channel, cast to int
  int width = 0;
  int height = 0;
  /// Normalized pivot (`[0,1]` of width/height, +y down), resolved from the
  /// `.meta`'s `"default_pivot"`/`"pivots"` by `resolve_pivots()`.
  float pivot_x = 0.5f;
  float pivot_y = 0.5f;
  /// Nine-slice border in pixels (left, top, right, bottom), from the
  /// `.meta`'s `"borders"` (spec/44_game_ui/DESIGN.md section 9.1).
  std::array<int32_t, 4> border{};
  /// Named pivot points (normalized), from the `.meta`'s named `"pivots"`
  /// entries (spec/27_sprite_sorting/DESIGN.md section 3.6).
  std::vector<baked::atlas_point_record> points;
  /// Collider in pixels, from the `.meta`'s `"colliders"` (section 3.8).
  std::optional<baked::atlas_collider_record> collider;
  /// Light occluder polygon in pixels, from the `.meta`'s `"occluders"`
  /// (spec/50_light_occlusion/DESIGN.md section 3.2.1).
  std::optional<baked::atlas_occluder_record> occluder;
  /// The 2:1 picture of a flat cell in isometric art, from the `.meta`'s
  /// `"diamonds"` (spec/75_buildings/DESIGN.md section 3.7).
  bool diamond = false;
  /// Set on a piece cut out of a larger image by a `.meta` `"slices"`
  /// entry (spec/30_tilemaps/DESIGN.md section 3.5): `width`/`height` are
  /// the piece's, the channel files are the source's, and the piece is the
  /// `(crop_x, crop_y)` sub-rect of the source at `source_w x source_h`.
  /// A named piece has no grid: its `slice_cols` is 0.
  bool sliced = false;
  std::string slice_source;
  int slice_col = 0;
  int slice_row = 0;
  int slice_cols = 0;
  int slice_rows = 0;
  int crop_x = 0;
  int crop_y = 0;
  int source_w = 0;
  int source_h = 0;
};

std::string logical_image_key(const std::string& base_name, const std::string& anim_name, int frame) {
  return base_name + "\x1f" + anim_name + "\x1f" + std::to_string(frame);
}

constexpr int32_t round_up(int32_t value, int32_t step) {
  return (value + step - 1) / step * step;
}

/// @brief Gives the transparent pixels within @p reach of a visible one the
///        average colour of the visible pixels next to them, so filtering and
///        mipmaps blend edges without a dark outline. Alpha stays.
void bleed_colors(std::vector<uint8_t>& rgba, int w, int h, int reach) {
  std::vector<int> ring(static_cast<size_t>(w) * static_cast<size_t>(h)); // steps from a visible pixel; -1: none yet
  for (size_t i = 0; i < ring.size(); ++i)
    ring[i] = rgba[i * 4 + 3] ? 0 : -1;
  bool grew = true;
  for (int step = 1; step <= reach && grew; ++step) {
    grew = false;
    for (int i = 0; i < w * h; ++i) {
      if (ring[static_cast<size_t>(i)] >= 0)
        continue;
      const int x = i % w, y = i / w;
      int sum[3] = {}, count = 0;
      for (int ny = std::max(y - 1, 0); ny <= std::min(y + 1, h - 1); ++ny)
        for (int nx = std::max(x - 1, 0); nx <= std::min(x + 1, w - 1); ++nx) {
          const auto n = static_cast<size_t>(ny * w + nx);
          if (ring[n] < 0 || ring[n] == step) // only from the ring before
            continue;
          for (size_t c = 0; c < 3; ++c)
            sum[c] += rgba[n * 4 + c];
          ++count;
        }
      if (count == 0)
        continue;
      for (size_t c = 0; c < 3; ++c)
        rgba[static_cast<size_t>(i) * 4 + c] = static_cast<uint8_t>((sum[c] + count / 2) / count);
      ring[static_cast<size_t>(i)] = step;
      grew = true;
    }
  }
}

/// How far from a diamond's edge its pixels are made opaque.
constexpr float kDiamondEdge = 2.0f;
/// How far from a visible pixel they may lie.
constexpr int kDiamondReach = 3;

/// @brief Where pixel (@p x, @p y) of a @p w x `w / 2` image lies: its distance
///        from the edge of the image's diamond, positive inside. Never 0.
float inside_diamond(int x, int y, int w) {
  const float half = static_cast<float>(w) * 0.5f;
  const float dx = std::abs(static_cast<float>(x) + 0.5f - half);
  const float dy = std::abs(static_cast<float>(y) + 0.5f - half * 0.5f);
  return (half - dx - 2.0f * dy) / std::sqrt(5.0f);
}

/// @brief Makes the drawn pixels along the edge of a diamond opaque, and those
///        beside them: artists' stepped edges differ by a pixel from what the
///        GPU covers, which would leave holes between two tiles. Just outside
///        the edge too, where only filtering reaches.
/// @param rgba  The albedo, after bleed_colors(): pixels further than
///              `kDiamondReach` from a visible one stay transparent.
void fill_diamond_edge(std::vector<uint8_t>& rgba, int w, int h) {
  const auto alpha = [&](int x, int y) -> uint8_t& {
    return rgba[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4 + 3];
  };
  std::vector<uint8_t> drawn(static_cast<size_t>(w) * static_cast<size_t>(h));
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      drawn[static_cast<size_t>(y * w + x)] = alpha(x, y) > 0;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      if (std::abs(inside_diamond(x, y, w)) > kDiamondEdge)
        continue;
      bool near = false;
      for (int ny = std::max(y - kDiamondReach, 0); ny <= std::min(y + kDiamondReach, h - 1) && !near; ++ny)
        for (int nx = std::max(x - kDiamondReach, 0); nx <= std::min(x + kDiamondReach, w - 1) && !near; ++nx)
          near = drawn[static_cast<size_t>(ny * w + nx)] != 0;
      if (near)
        alpha(x, y) = 255;
    }
}

/// @brief Turns the normals of a diamond from the screen they were drawn on to
///        the cell it is laid on, whose axes run down-right and down-left.
void turn_diamond_normals(std::vector<uint8_t>& rgba) {
  for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
    const float x = (static_cast<float>(rgba[i]) - 128.0f) / 127.0f;
    const float y = (static_cast<float>(rgba[i + 1]) - 128.0f) / 127.0f;
    const auto store = [](float v) {
      return static_cast<uint8_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f + 128.0f));
    };
    constexpr float kHalfRoot = 0.70710678f;
    rgba[i] = store((x + y) * kHalfRoot);
    rgba[i + 1] = store((y - x) * kHalfRoot);
  }
}

/// @brief Padded RGBA blit: copies @p w x @p h pixels from @p src into
///        @p page at (@p px, @p py), then extends a @p pad-pixel border, and
///        on to the next multiple of @p align, by clamping to the nearest
///        source pixel: what keeps neighbouring images out of each other under
///        linear filtering and in the mipmaps.
void blit_padded(std::vector<uint8_t>& page, int page_w, int page_h, int px, int py, int w, int h,
    const unsigned char* src, int pad, int align) {
  auto set_px = [&](int x, int y, const unsigned char* rgba) {
    if (x < 0 || y < 0 || x >= page_w || y >= page_h)
      return;
    size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(page_w) + static_cast<size_t>(x)) * 4;
    page[idx + 0] = rgba[0];
    page[idx + 1] = rgba[1];
    page[idx + 2] = rgba[2];
    page[idx + 3] = rgba[3];
  };
  auto get_src = [&](int sx, int sy) -> const unsigned char* {
    sx = std::clamp(sx, 0, w - 1);
    sy = std::clamp(sy, 0, h - 1);
    return src + (static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 4;
  };
  const int cell_w = round_up(w + 2 * pad, align), cell_h = round_up(h + 2 * pad, align);
  for (int y = -pad; y < cell_h - pad; ++y) {
    for (int x = -pad; x < cell_w - pad; ++x)
      set_px(px + x, py + y, get_src(x, y));
  }
}

std::vector<uint8_t> make_filled_page(int page_w, int page_h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  std::vector<uint8_t> page(static_cast<size_t>(page_w) * static_cast<size_t>(page_h) * 4);
  for (size_t i = 0; i < page.size(); i += 4) {
    page[i + 0] = r;
    page[i + 1] = g;
    page[i + 2] = b;
    page[i + 3] = a;
  }
  return page;
}

// ── Pivots ──────────────────────────────────────────────────────────────

/// @brief Reads a two-number JSON array field (`[x, y]`, stored by
///        `from_json` as `std::vector<int32_t>` when every element is an
///        integer, `std::vector<float>` otherwise).
/// @return `std::nullopt` if @p key is absent; sets @p error (and returns
///         `std::nullopt`) if present but not two finite numbers.
std::optional<std::pair<float, float>> read_pair(
    const dynamic& d, const bdg::bison::key_t& key, const std::string& what, std::string& error) {
  const field* f = d.findField(key);
  if (!f)
    return std::nullopt;
  std::vector<float> v;
  if (f->is<std::vector<float>>()) {
    v = f->as<std::vector<float>>();
  } else if (f->is<std::vector<int32_t>>()) {
    for (int32_t i : f->as<std::vector<int32_t>>())
      v.push_back(static_cast<float>(i));
  }
  if (v.size() != 2 || !std::isfinite(v[0]) || !std::isfinite(v[1])) {
    error = "texture_atlas toolchain: " + what + " must be an array of two finite numbers";
    return std::nullopt;
  }
  return std::make_pair(v[0], v[1]);
}

/// @brief One `.meta` `"pivots"` entry.
struct pivot_rule {
  std::string image;
  std::string name; ///< Empty for the ground pivot, else a named point.
  float x = 0.5f;
  float y = 0.5f;
  bool pixels = false; ///< `"pivot_px"` (pixels) rather than `"pivot"`.
  bool used = false;
};

/// @brief Applies the `.meta`'s `"default_pivot"`/`"pivots"` to every
///        image's `pivot_x`/`pivot_y` (spec/27_sprite_sorting/DESIGN.md
///        section 3.4): the most specific match wins -- logical image name,
///        then `<base>_<anim>`, then base name, then `"default_pivot"`, then
///        the centre. `"pivot_px"` is normalized by each matched image's own
///        size.
/// @return false (with @p error set) for a malformed field, an entry with
///         both or neither pivot form, a duplicate entry, or an entry that
///         matches no image.
bool resolve_pivots(const dynamic_ptr& meta, std::vector<logical_image>& images, std::string& error) {
  if (!meta)
    return true;
  float default_x = 0.5f, default_y = 0.5f;
  if (meta->findField("default_pivot"_key)) {
    auto p = read_pair(*meta, "default_pivot"_key, "\"default_pivot\"", error);
    if (!p)
      return false;
    default_x = p->first;
    default_y = p->second;
  }

  std::vector<pivot_rule> rules;
  if (const field* arr_field = meta->findField("pivots"_key)) {
    if (!arr_field->is<dynamic_ptr>() || !arr_field->as<dynamic_ptr>()) {
      error = "texture_atlas toolchain: \"pivots\" must be an array of {image, pivot | pivot_px} objects";
      return false;
    }
    const dynamic_ptr& arr = arr_field->as<dynamic_ptr>();
    for (size_t i = 0; i < arr->size(); ++i) {
      const field& f = (*arr)[i];
      if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>()) {
        error = "texture_atlas toolchain: \"pivots\" entries must be objects";
        return false;
      }
      const dynamic& entry = *f.as<dynamic_ptr>();
      pivot_rule rule;
      rule.image = entry.get_as<std::string>("image"_key, std::string{});
      rule.name = entry.get_as<std::string>("name"_key, std::string{});
      if (rule.image.empty()) {
        error = "texture_atlas toolchain: a \"pivots\" entry has no \"image\"";
        return false;
      }
      const std::string what =
          (rule.name.empty() ? "pivot" : "pivot \"" + rule.name + "\"") + std::string{" of \""} + rule.image + "\"";
      const bool has_norm = entry.findField("pivot"_key) != nullptr;
      const bool has_px = entry.findField("pivot_px"_key) != nullptr;
      if (has_norm == has_px) {
        error = "texture_atlas toolchain: " + what + " needs exactly one of \"pivot\" or \"pivot_px\"";
        return false;
      }
      auto p = read_pair(entry, has_px ? "pivot_px"_key : "pivot"_key, what, error);
      if (!p)
        return false;
      rule.x = p->first;
      rule.y = p->second;
      rule.pixels = has_px;
      for (const auto& other : rules) {
        if (other.image == rule.image && other.name == rule.name) {
          error = "texture_atlas toolchain: duplicate \"pivots\" entry for " + what;
          return false;
        }
      }
      rules.push_back(std::move(rule));
    }
  }

  for (auto& img : images) {
    const std::string logical =
        atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
    const std::string anim = img.anim_name.empty() ? std::string{} : img.base_name + "_" + img.anim_name;
    auto rank_of = [&](const pivot_rule& rule) {
      return rule.image == logical ? 3 : (!anim.empty() && rule.image == anim) ? 2 : rule.image == img.base_name ? 1 : 0;
    };
    // The most specific rule per point name ("" is the ground pivot).
    std::map<std::string, std::pair<pivot_rule*, int>> best_of;
    for (auto& rule : rules) {
      const int rank = rank_of(rule);
      if (rank == 0)
        continue;
      rule.used = true;
      auto& slot = best_of[rule.name];
      if (rank > slot.second)
        slot = {&rule, rank};
    }
    img.points.clear();
    for (const auto& [name, chosen] : best_of) {
      if (name.empty())
        continue;
      const pivot_rule& r = *chosen.first;
      baked::atlas_point_record pt{name, r.x, r.y};
      if (r.pixels) {
        pt.x = img.width > 0 ? r.x / static_cast<float>(img.width) : 0.5f;
        pt.y = img.height > 0 ? r.y / static_cast<float>(img.height) : 0.5f;
      }
      img.points.push_back(std::move(pt));
    }
    auto ground = best_of.find(std::string{});
    pivot_rule* best = ground == best_of.end() ? nullptr : ground->second.first;
    if (!best) {
      img.pivot_x = default_x;
      img.pivot_y = default_y;
    } else if (best->pixels) {
      img.pivot_x = img.width > 0 ? best->x / static_cast<float>(img.width) : 0.5f;
      img.pivot_y = img.height > 0 ? best->y / static_cast<float>(img.height) : 0.5f;
    } else {
      img.pivot_x = best->x;
      img.pivot_y = best->y;
    }
  }
  for (const auto& rule : rules) {
    if (!rule.used) {
      error = "texture_atlas toolchain: \"pivots\" entry \"" + rule.image + "\" matches no image";
      return false;
    }
  }
  return true;
}

/**
 * @brief Applies the `.meta`'s `"colliders"` (spec/27_sprite_sorting/
 *        DESIGN.md section 3.7) or `"occluders"` (spec/50_light_occlusion/
 *        DESIGN.md section 3.2.1) list into @p member: `[{"image", "box_px": [x, y, w, h]} |
 *        {"image", "circle_px": [cx, cy, r]} | {"image", "none": true}]`,
 *        in image pixels, matched like `"pivots"` (most specific wins;
 *        `"none"` removes a broader entry's collider).
 *        A slice piece is named `<image>@<col>,<row>`: its entries (`@` in the
 *        name) are resolved in the @p pieces pass, after slicing; every other
 *        entry before it.
 * @return false (with @p error set) for a malformed field or entry, a
 *         duplicate entry, or an entry that matches no image.
 */
bool resolve_shapes(const dynamic_ptr& meta, std::vector<logical_image>& images, const char* list_name,
    std::optional<baked::atlas_collider_record> logical_image::*member, bool pieces, std::string& error) {
  const std::string quoted = std::string{"\""} + list_name + "\"";
  if (!meta)
    return true;
  const field* arr_field = meta->findField(bison::key_t{list_name});
  if (!arr_field)
    return true;
  if (!arr_field->is<dynamic_ptr>() || !arr_field->as<dynamic_ptr>()) {
    error = "texture_atlas toolchain: " + quoted + " must be an array of {image, box_px | circle_px | none} objects";
    return false;
  }
  struct collider_rule {
    std::string image;
    std::optional<baked::atlas_collider_record> collider; ///< Empty for "none".
    bool used = false;
  };
  auto numbers = [](const field& f) {
    std::vector<float> v;
    if (f.is<std::vector<float>>())
      v = f.as<std::vector<float>>();
    else if (f.is<std::vector<int32_t>>())
      for (int32_t i : f.as<std::vector<int32_t>>())
        v.push_back(static_cast<float>(i));
    return v;
  };
  std::vector<collider_rule> rules;
  const dynamic_ptr& arr = arr_field->as<dynamic_ptr>();
  for (size_t i = 0; i < arr->size(); ++i) {
    const field& f = (*arr)[i];
    if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>()) {
      error = "texture_atlas toolchain: " + quoted + " entries must be objects";
      return false;
    }
    const dynamic& entry = *f.as<dynamic_ptr>();
    collider_rule rule;
    rule.image = entry.get_as<std::string>("image"_key, std::string{});
    if (rule.image.empty()) {
      error = "texture_atlas toolchain: a " + quoted + " entry has no \"image\"";
      return false;
    }
    const field* box = entry.findField("box_px"_key);
    const field* circle = entry.findField("circle_px"_key);
    const bool none = entry.findField("none"_key) != nullptr;
    const std::string what = std::string{list_name, std::strlen(list_name) - 1} + " of \"" + rule.image + "\"";
    if ((box ? 1 : 0) + (circle ? 1 : 0) + (none ? 1 : 0) != 1) {
      error = "texture_atlas toolchain: " + what + " needs exactly one of \"box_px\", \"circle_px\" or \"none\"";
      return false;
    }
    if (!none) {
      std::vector<float> v = numbers(box ? *box : *circle);
      const bool finite = std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); });
      const bool ok = box ? v.size() == 4 && v[2] > 0 && v[3] > 0 : v.size() == 3 && v[2] > 0;
      if (!finite || !ok) {
        error = "texture_atlas toolchain: " + what +
            (box ? " \"box_px\" must be [x, y, w, h] with a positive size"
                 : " \"circle_px\" must be [cx, cy, radius] with a positive radius");
        return false;
      }
      rule.collider = baked::atlas_collider_record{box ? "box" : "circle", std::move(v)};
    }
    if ((rule.image.find('@') != std::string::npos) != pieces)
      continue;
    for (const auto& other : rules)
      if (other.image == rule.image) {
        error = "texture_atlas toolchain: duplicate " + quoted + " entry for \"" + rule.image + "\"";
        return false;
      }
    rules.push_back(std::move(rule));
  }
  for (auto& img : images) {
    if (pieces && img.base_name.find('@') == std::string::npos)
      continue;
    const std::string logical =
        atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
    const std::string anim = img.anim_name.empty() ? std::string{} : img.base_name + "_" + img.anim_name;
    collider_rule* best = nullptr;
    int best_rank = 0;
    for (auto& rule : rules) {
      const int rank =
          rule.image == logical ? 3 : (!anim.empty() && rule.image == anim) ? 2 : rule.image == img.base_name ? 1 : 0;
      if (rank > 0)
        rule.used = true;
      if (rank > best_rank) {
        best_rank = rank;
        best = &rule;
      }
    }
    img.*member = best ? best->collider : std::nullopt;
  }
  for (const auto& rule : rules)
    if (!rule.used) {
      error = "texture_atlas toolchain: " + quoted + " entry \"" + rule.image + "\" matches no image";
      return false;
    }
  return true;
}

/**
 * @brief Applies the `.meta`'s `"borders"` (`[{"image", "border": [left,
 *        top, right, bottom]}]`, pixels) to the images they name, matched
 *        like `"pivots"`: logical image name, `<base>_<anim>` or base name,
 *        the most specific winning.
 * @return false (with @p error set) for a malformed entry, a negative or
 *         oversized border, or an entry that matches no image.
 */
bool resolve_borders(const dynamic_ptr& meta, std::vector<logical_image>& images, std::string& error) {
  if (!meta)
    return true;
  const field* arr_field = meta->findField("borders"_key);
  if (!arr_field)
    return true;
  if (!arr_field->is<dynamic_ptr>() || !arr_field->as<dynamic_ptr>()) {
    error = "texture_atlas toolchain: \"borders\" must be an array of {image, border} objects";
    return false;
  }
  struct border_rule {
    std::string image;
    std::array<int32_t, 4> border{};
    bool used = false;
  };
  std::vector<border_rule> rules;
  const dynamic_ptr& arr = arr_field->as<dynamic_ptr>();
  for (size_t i = 0; i < arr->size(); ++i) {
    const field& f = (*arr)[i];
    if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>()) {
      error = "texture_atlas toolchain: \"borders\" entries must be objects";
      return false;
    }
    const dynamic& entry = *f.as<dynamic_ptr>();
    border_rule rule;
    rule.image = entry.get_as<std::string>("image"_key, std::string{});
    const field* b = entry.findField("border"_key);
    std::vector<int32_t> v;
    if (b && b->is<std::vector<int32_t>>())
      v = b->as<std::vector<int32_t>>();
    if (rule.image.empty() || v.size() != 4 || *std::min_element(v.begin(), v.end()) < 0) {
      error = "texture_atlas toolchain: a \"borders\" entry needs \"image\" and \"border\": four non-negative "
              "integers (left, top, right, bottom)";
      return false;
    }
    std::copy(v.begin(), v.end(), rule.border.begin());
    rules.push_back(std::move(rule));
  }
  for (auto& img : images) {
    const std::string logical =
        atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
    const std::string anim = img.anim_name.empty() ? std::string{} : img.base_name + "_" + img.anim_name;
    border_rule* best = nullptr;
    int best_rank = 0;
    for (auto& rule : rules) {
      int rank = rule.image == logical ? 3 : (!anim.empty() && rule.image == anim) ? 2 : rule.image == img.base_name ? 1 : 0;
      if (rank > best_rank) {
        best_rank = rank;
        best = &rule;
      }
      if (rank > 0)
        rule.used = true;
    }
    if (!best)
      continue;
    if (best->border[0] + best->border[2] > img.width || best->border[1] + best->border[3] > img.height) {
      error = "texture_atlas toolchain: the border of \"" + best->image + "\" is larger than the image";
      return false;
    }
    img.border = best->border;
  }
  for (const auto& rule : rules) {
    if (!rule.used) {
      error = "texture_atlas toolchain: \"borders\" entry \"" + rule.image + "\" matches no image";
      return false;
    }
  }
  return true;
}

// ── Directions ──────────────────────────────────────────────────────────

/// @brief Reads the `.meta`'s `"directions"` (spec/64_directional_sprites/
///        DESIGN.md section 2.2).
/// @return false (with @p error set) for a malformed or duplicate entry.
bool read_directions(
    const dynamic_ptr& meta, std::vector<baked::atlas_direction_rule>& rules, std::string& error) {
  const field* list = meta ? meta->findField("directions"_key) : nullptr;
  if (!list)
    return true;
  if (!list->is<dynamic_ptr>() || !list->as<dynamic_ptr>()) {
    error = "texture_atlas toolchain: \"directions\" must be an array of {image, mirror} objects";
    return false;
  }
  const dynamic& entries = *list->as<dynamic_ptr>();
  for (size_t i = 0; i < entries.size(); ++i) {
    const field& f = entries[i];
    const dynamic* entry = f.is<dynamic_ptr>() ? f.as<dynamic_ptr>().get() : nullptr;
    const field* mirror = entry ? entry->findField("mirror"_key) : nullptr;
    baked::atlas_direction_rule rule;
    if (entry)
      rule.image = entry->get_as<std::string>("image"_key, std::string{});
    if (rule.image.empty() || (mirror && !mirror->is<bool>())) {
      error = "texture_atlas toolchain: a \"directions\" entry needs an \"image\", and \"mirror\" must be a "
              "boolean";
      return false;
    }
    for (const auto& other : rules)
      if (other.image == rule.image) {
        error = "texture_atlas toolchain: duplicate \"directions\" entry for \"" + rule.image + "\"";
        return false;
      }
    rule.mirror = mirror && mirror->as<bool>();
    rules.push_back(std::move(rule));
  }
  return true;
}

// ── Pixel loading ───────────────────────────────────────────────────────

/// @brief Loads channel @p channel of @p img as tightly packed RGBA at the
///        image's own `width x height`: the source file, resampled to the
///        logical size when its resolution differs (point sampling for
///        nearest atlases), then cropped for a sliced piece.
bool load_channel_pixels(const logical_image& img, int channel, bool nearest, std::vector<uint8_t>& out,
    std::string& error) {
  const std::filesystem::path& file = img.channel_files.at(channel);
  int dw = 0, dh = 0, dcomp = 0;
  unsigned char* pixels = stbi_load(file.string().c_str(), &dw, &dh, &dcomp, 4);
  if (!pixels) {
    error = "texture_atlas toolchain: failed decoding " + file.string();
    return false;
  }
  const int full_w = img.sliced ? img.source_w : img.width;
  const int full_h = img.sliced ? img.source_h : img.height;
  std::vector<uint8_t> full;
  if (dw == full_w && dh == full_h) {
    full.assign(pixels, pixels + static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4);
    stbi_image_free(pixels);
  } else {
    // A channel image doesn't need to be authored at its logical image's
    // exact albedo resolution -- only the *packed rect* (and therefore the
    // UV sub-rect every channel shares) needs to match, so resample to fit
    // rather than requiring pixel-perfect source dimensions from authors.
    unsigned char* resized = nearest
        ? static_cast<unsigned char*>(stbir_resize(pixels, dw, dh, 0, nullptr, full_w, full_h, 0, STBIR_RGBA,
              STBIR_TYPE_UINT8, STBIR_EDGE_CLAMP, STBIR_FILTER_POINT_SAMPLE))
        : stbir_resize_uint8_linear(pixels, dw, dh, 0, nullptr, full_w, full_h, 0, STBIR_RGBA);
    stbi_image_free(pixels);
    if (!resized) {
      error = "texture_atlas toolchain: failed resampling " + file.string();
      return false;
    }
    full.assign(resized, resized + static_cast<size_t>(full_w) * static_cast<size_t>(full_h) * 4);
    free(resized);
  }
  if (!img.sliced) {
    out = std::move(full);
    return true;
  }
  out.assign(static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4, 0);
  for (int y = 0; y < img.height; ++y) {
    const uint8_t* row = full.data() + (static_cast<size_t>(img.crop_y + y) * static_cast<size_t>(full_w) +
                                           static_cast<size_t>(img.crop_x)) * 4;
    std::copy(row, row + static_cast<size_t>(img.width) * 4,
        out.data() + static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4);
  }
  return true;
}

// ── Slices ──────────────────────────────────────────────────────────────

/// @brief Whether any pixel of the `w x h` region at @p x0, @p y0 of the RGBA
///        image @p rgba, @p stride pixels wide, is not fully transparent.
bool region_opaque(const std::vector<uint8_t>& rgba, int stride, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; ++y)
    for (int x = x0; x < x0 + w; ++x)
      if (rgba[(static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)) * 4 + 3])
        return true;
  return false;
}

/// @brief Sets `diamond` on the images the `.meta`'s `"diamonds"` names: an
///        array of names, matched by logical image, animation, base name or
///        sliced source, where a final `*` stands for any ending.
/// @return False with @p error for a malformed list, a name that matches no
///         image, or a matched image that is not twice as wide as high.
bool mark_diamonds(const dynamic_ptr& meta, std::vector<logical_image>& images, std::string& error) {
  const field* list = meta ? meta->findField("diamonds"_key) : nullptr;
  if (!list)
    return true;
  std::vector<std::string> names;
  if (list->is<dynamic_ptr>() && list->as<dynamic_ptr>()) {
    const dynamic& entries = *list->as<dynamic_ptr>();
    for (size_t i = 0; i < entries.size(); ++i)
      names.push_back(entries[i].is<std::string>() ? entries[i].as<std::string>() : std::string{});
  }
  if (names.empty() || std::find(names.begin(), names.end(), "") != names.end()) {
    error = "texture_atlas toolchain: \"diamonds\" must be an array of image names";
    return false;
  }
  for (const std::string& name : names) {
    const bool open = name.ends_with('*');
    const auto is = [&](const std::string& candidate) {
      return !candidate.empty() &&
          (open ? candidate.starts_with(std::string_view{name}.substr(0, name.size() - 1)) : candidate == name);
    };
    bool used = false;
    for (logical_image& img : images) {
      const std::string logical =
          atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
      if (!is(logical) && !is(img.base_name) && !is(img.slice_source) &&
          !is(img.anim_name.empty() ? std::string{} : img.base_name + "_" + img.anim_name))
        continue;
      used = img.diamond = true;
      if (img.width != 2 * img.height || img.height % 2) {
        error = "texture_atlas toolchain: \"diamonds\" image \"" + logical + "\" is " + std::to_string(img.width) + "x" +
            std::to_string(img.height) + ", not twice as wide as high with an even height";
        return false;
      }
    }
    if (!used) {
      error = "texture_atlas toolchain: \"diamonds\" entry \"" + name + "\" matches no image";
      return false;
    }
  }
  return true;
}

/// @brief How specifically @p name names @p img: 3 for its logical name, 2 for
///        its animation, 1 for its base name, 0 if it does not.
int match_rank(const std::string& name, const logical_image& img) {
  if (name == atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame}))
    return 3;
  if (!img.anim_name.empty() && name == img.base_name + "_" + img.anim_name)
    return 2;
  return name == img.base_name ? 1 : 0;
}

/// @brief The `.meta`'s `"slices"` objects.
/// @return false (with @p error set) if the field or an entry is malformed.
bool read_slice_entries(const dynamic_ptr& meta, std::vector<dynamic_ptr>& entries, std::string& error) {
  const field* arr_field = meta ? meta->findField("slices"_key) : nullptr;
  if (!arr_field)
    return true;
  if (!arr_field->is<dynamic_ptr>() || !arr_field->as<dynamic_ptr>()) {
    error = "texture_atlas toolchain: \"slices\" must be an array of {image, tile_size | pieces} objects";
    return false;
  }
  const dynamic_ptr& arr = arr_field->as<dynamic_ptr>();
  for (size_t i = 0; i < arr->size(); ++i) {
    const field& f = (*arr)[i];
    if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>()) {
      error = "texture_atlas toolchain: \"slices\" entries must be objects";
      return false;
    }
    const dynamic_ptr& entry = f.as<dynamic_ptr>();
    const std::string image = entry->get_as<std::string>("image"_key, std::string{});
    if (image.empty()) {
      error = "texture_atlas toolchain: a \"slices\" entry has no \"image\"";
      return false;
    }
    if (!entry->findField("tile_size"_key) && !entry->findField("pieces"_key)) {
      error = "texture_atlas toolchain: slice \"" + image + "\" has no \"tile_size\" or \"pieces\"";
      return false;
    }
    for (const auto& other : entries) {
      if (other->get_as<std::string>("image"_key, std::string{}) == image) {
        error = "texture_atlas toolchain: duplicate \"slices\" entry for \"" + image + "\"";
        return false;
      }
    }
    entries.push_back(entry);
  }
  return true;
}

/// @brief Cuts the named rectangles (`"pieces"`) of the `.meta`'s `"slices"`
///        out of the images they match. Each becomes an image like any other,
///        called by its own name (with the source's animation and frame), so
///        pivots, borders and shapes can name it. The source goes, unless a
///        `"tile_size"` cuts it as well.
/// @return false (with @p error set) for a malformed piece, one outside its
///         image, a name already taken, or an entry matching no image.
bool cut_named_pieces(const dynamic_ptr& meta, std::vector<logical_image>& images, std::string& error) {
  std::vector<dynamic_ptr> entries;
  if (!read_slice_entries(meta, entries, error))
    return false;
  std::set<std::string> taken;
  for (const auto& img : images)
    taken.insert(img.base_name);
  std::vector<logical_image> pieces;
  std::set<std::string> used_up; // logical names of sources that only had pieces
  for (const auto& entry : entries) {
    const field* list = entry->findField("pieces"_key);
    if (!list)
      continue;
    const std::string source = entry->get_as<std::string>("image"_key, std::string{});
    if (!list->is<dynamic_ptr>() || !list->as<dynamic_ptr>() || list->as<dynamic_ptr>()->size() == 0) {
      error = "texture_atlas toolchain: \"pieces\" of slice \"" + source + "\" must be an array of {name, rect} objects";
      return false;
    }
    bool matched = false;
    for (const auto& img : images) {
      if (match_rank(source, img) == 0)
        continue;
      matched = true;
      if (!entry->findField("tile_size"_key))
        used_up.insert(logical_image_key(img.base_name, img.anim_name, img.frame));
    }
    if (!matched) {
      error = "texture_atlas toolchain: \"slices\" entry \"" + source + "\" matches no image";
      return false;
    }
    const dynamic_ptr& arr = list->as<dynamic_ptr>();
    for (size_t i = 0; i < arr->size(); ++i) {
      const field& f = (*arr)[i];
      const dynamic_ptr piece = f.is<dynamic_ptr>() ? f.as<dynamic_ptr>() : nullptr;
      const std::string name = piece ? piece->get_as<std::string>("name"_key, std::string{}) : std::string{};
      const std::string what = "texture_atlas toolchain: piece \"" + name + "\" of slice \"" + source + "\"";
      if (name.empty() || name.find_first_of("@,_#/\\") != std::string::npos) {
        error = what + " needs a \"name\" without any of @ , _ # / \\";
        return false;
      }
      const field* rect_field = piece->findField("rect"_key);
      const std::vector<int32_t> r = rect_field && rect_field->is<std::vector<int32_t>>()
          ? rect_field->as<std::vector<int32_t>>()
          : std::vector<int32_t>{};
      if (r.size() != 4 || r[0] < 0 || r[1] < 0 || r[2] <= 0 || r[3] <= 0) {
        error = what + " needs a \"rect\" [x, y, width, height] in whole pixels";
        return false;
      }
      if (!taken.insert(name).second) {
        error = what + ": an image of this name exists already";
        return false;
      }
      for (const auto& img : images) {
        if (match_rank(source, img) == 0)
          continue;
        if (r[0] > img.width - r[2] || r[1] > img.height - r[3]) {
          error = what + " reaches outside the image (" + std::to_string(img.width) + "x" +
              std::to_string(img.height) + ")";
          return false;
        }
        logical_image cut = img;
        cut.base_name = name;
        cut.sliced = true;
        cut.crop_x = r[0];
        cut.crop_y = r[1];
        cut.source_w = img.width;
        cut.source_h = img.height;
        cut.width = r[2];
        cut.height = r[3];
        pieces.push_back(std::move(cut));
      }
    }
  }
  std::erase_if(images, [&](const logical_image& img) {
    return used_up.count(logical_image_key(img.base_name, img.anim_name, img.frame)) != 0;
  });
  std::move(pieces.begin(), pieces.end(), std::back_inserter(images));
  return true;
}

/// @brief Replaces every image a `.meta` `"slices"` entry with a `"tile_size"` matches (by
///        logical image, `<base>_<anim>` or base name, like `"pivots"`)
///        with its `tile_size` pieces, row-major from the top-left, named
///        `<base>@<col>,<row>` (anim/frame kept), skipping pieces whose
///        albedo is fully transparent, in every frame if animated
///        (spec/30_tilemaps/DESIGN.md section 3.5).
/// @return false (with @p error set) for a malformed entry, a duplicate
///         entry, an entry matching no image, or an image whose size is
///         not a multiple of its `tile_size` (or, with an `"offset"` or
///         `"spacing"`, in which no piece fits).
bool apply_slices(const dynamic_ptr& meta, bool nearest, std::vector<logical_image>& images, std::string& error) {
  std::vector<dynamic_ptr> entries;
  if (!read_slice_entries(meta, entries, error))
    return false;
  struct slice_rule {
    std::string image;
    slice_grid grid;
    bool used = false;
  };
  std::vector<slice_rule> rules;
  for (const auto& entry : entries) {
    if (!entry->findField("tile_size"_key))
      continue;
    slice_rule rule;
    rule.image = entry->get_as<std::string>("image"_key, std::string{});
    // Two whole numbers, none below `least`; absent: 0, 0.
    const auto whole = [&](const bdg::bison::key_t& key, const char* label, int least, int& x, int& y) {
      const std::string what = std::string{label} + " of slice \"" + rule.image + "\"";
      const auto pair = read_pair(*entry, key, what, error);
      if (!pair)
        return error.empty();
      x = static_cast<int>(pair->first);
      y = static_cast<int>(pair->second);
      if (static_cast<float>(x) != pair->first || static_cast<float>(y) != pair->second || x < least || y < least) {
        error = "texture_atlas toolchain: " + what + " must be two " + (least ? "positive" : "non-negative") + " integers";
        return false;
      }
      return true;
    };
    if (!whole("tile_size"_key, "tile_size", 1, rule.grid.w, rule.grid.h) ||
        !whole("offset"_key, "offset", 0, rule.grid.offset_x, rule.grid.offset_y) ||
        !whole("spacing"_key, "spacing", 0, rule.grid.gap_x, rule.grid.gap_y))
      return false;
    rules.push_back(std::move(rule));
  }
  if (rules.empty())
    return true;

  std::vector<logical_image> result;
  std::set<std::string> opaque; // pieces to keep, by name and animation
  for (auto& img : images) {
    const std::string logical =
        atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
    slice_rule* best = nullptr;
    int best_rank = 0;
    for (auto& rule : rules) {
      const int rank = img.sliced ? 0 : match_rank(rule.image, img); // a named piece is not cut again
      if (rank > best_rank) {
        best_rank = rank;
        best = &rule;
      }
      if (rank > 0)
        rule.used = true;
    }
    if (!best) {
      result.push_back(std::move(img));
      continue;
    }
    const slice_grid& grid = best->grid;
    if (!grid.fits(img.width, img.height)) {
      error = "texture_atlas toolchain: image \"" + logical + "\" (" + std::to_string(img.width) + "x" +
          std::to_string(img.height) + ") is not a multiple of its slice tile_size " + std::to_string(grid.w) +
          "x" + std::to_string(grid.h) + ", or no piece fits beside its offset";
      return false;
    }
    const int cols = grid.cols(img.width);
    const int rows = grid.rows(img.height);
    std::vector<uint8_t> albedo;
    if (!load_channel_pixels(img, static_cast<int>(atlas_channel::Albedo), nearest, albedo, error))
      return false;
    for (int row = 0; row < rows; ++row) {
      for (int col = 0; col < cols; ++col) {
        logical_image piece = img;
        piece.sliced = true;
        piece.slice_source = img.base_name;
        piece.slice_col = col;
        piece.slice_row = row;
        piece.slice_cols = cols;
        piece.slice_rows = rows;
        piece.crop_x = grid.x_of(col);
        piece.crop_y = grid.y_of(row);
        piece.source_w = img.width;
        piece.source_h = img.height;
        piece.width = grid.w;
        piece.height = grid.h;
        piece.base_name = img.base_name + "@" + std::to_string(col) + "," + std::to_string(row);
        piece.pivot_x = 0.5f;
        piece.pivot_y = 0.5f;
        // A source's named pivots and collider do not carry over to pieces.
        piece.points.clear();
        piece.collider.reset();
        piece.occluder.reset();
        if (region_opaque(albedo, img.width, piece.crop_x, piece.crop_y, piece.width, piece.height))
          opaque.insert(logical_image_key(piece.base_name, piece.anim_name, -1));
        result.push_back(std::move(piece));
      }
    }
  }
  // An animation keeps a piece in every frame if any of them shows it, so its
  // pieces stay in step (spec/62_glb_import/DESIGN.md section 6).
  std::erase_if(result, [&](const logical_image& piece) {
    return piece.slice_cols > 0 && !opaque.count(logical_image_key(piece.base_name, piece.anim_name, -1));
  });
  for (const auto& rule : rules) {
    if (!rule.used) {
      error = "texture_atlas toolchain: \"slices\" entry \"" + rule.image + "\" matches no image";
      return false;
    }
  }
  images = std::move(result);
  return true;
}

std::vector<baked::atlas_image_record> image_records(const std::vector<logical_image>& images,
    const std::vector<int>& page_of, const std::vector<int>& x_of, const std::vector<int>& y_of) {
  std::vector<baked::atlas_image_record> out;
  out.reserve(images.size());
  for (size_t i = 0; i < images.size(); ++i) {
    const logical_image& img = images[i];
    baked::atlas_image_record r;
    r.name = img.anim_name.empty() && img.frame < 0
        ? img.base_name
        : img.base_name + "_" + img.anim_name + "_" + (img.frame < 10 ? "0" : "") + std::to_string(img.frame);
    r.page = page_of[i];
    r.x = x_of[i];
    r.y = y_of[i];
    r.w = img.width;
    r.h = img.height;
    if (!img.anim_name.empty())
      r.anim = img.base_name + "_" + img.anim_name;
    r.frame = img.frame;
    r.pivot_x = img.pivot_x;
    r.pivot_y = img.pivot_y;
    r.border = img.border;
    r.diamond = img.diamond;
    r.points = img.points;
    r.collider = img.collider;
    r.occluder = img.occluder;
    if (img.slice_cols > 0)
      r.slice = baked::atlas_slice_record{img.slice_source, img.slice_col, img.slice_row, img.slice_cols, img.slice_rows};
    out.push_back(std::move(r));
  }
  return out;
}

// ── Packing ─────────────────────────────────────────────────────────────

/// @brief Where every image landed; vectors are indexed by image.
struct page_layout {
  std::vector<int> page_of, x_of, y_of;
  int num_pages = 0;
};

/// @brief Packs the padded @p rects (`id` is the image index) into as many
///        `width x height` pages as needed; empty if a rect fits no page.
/// @param align  The rects' sides are multiples of it and so are their
///        corners: the texels of the mipmaps belong to one image each.
std::optional<page_layout> pack_pages(std::vector<stbrp_rect> remaining, int width, int height, int pad, int align) {
  for (stbrp_rect& r : remaining) {
    r.w /= align;
    r.h /= align;
  }
  width /= align;
  height /= align;
  page_layout out;
  out.page_of.assign(remaining.size(), -1);
  out.x_of.assign(remaining.size(), 0);
  out.y_of.assign(remaining.size(), 0);
  for (const auto& r : remaining)
    if (r.w > width || r.h > height)
      return std::nullopt;
  if (width <= 0 || height <= 0)
    return std::nullopt;
  while (!remaining.empty()) {
    std::vector<stbrp_node> nodes(static_cast<size_t>(width));
    stbrp_context ctx{};
    stbrp_init_target(&ctx, width, height, nodes.data(), static_cast<int>(nodes.size()));
    stbrp_pack_rects(&ctx, remaining.data(), static_cast<int>(remaining.size()));

    std::vector<stbrp_rect> next_remaining;
    for (const auto& r : remaining) {
      if (r.was_packed) {
        out.page_of[static_cast<size_t>(r.id)] = out.num_pages;
        out.x_of[static_cast<size_t>(r.id)] = r.x * align + pad;
        out.y_of[static_cast<size_t>(r.id)] = r.y * align + pad;
      } else {
        next_remaining.push_back(r);
      }
    }
    if (next_remaining.size() == remaining.size())
      return std::nullopt;
    remaining = std::move(next_remaining);
    ++out.num_pages;
  }
  return out;
}

/// @brief Page sizes worth trying below `max_w x max_h`: each side a power of
///        two or its maximum. Smallest area first, then the squarer one, then
///        the wider one.
std::vector<std::pair<int32_t, int32_t>> smaller_pages(int32_t max_w, int32_t max_h) {
  auto sides = [](int32_t max) {
    std::vector<int32_t> out;
    for (int32_t s = 1; s < max && s <= (1 << 29); s *= 2)
      out.push_back(s);
    out.push_back(max);
    return out;
  };
  std::vector<std::pair<int32_t, int32_t>> out;
  for (int32_t w : sides(max_w))
    for (int32_t h : sides(max_h))
      if (w != max_w || h != max_h)
        out.emplace_back(w, h);
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    const int64_t area_a = static_cast<int64_t>(a.first) * a.second;
    const int64_t area_b = static_cast<int64_t>(b.first) * b.second;
    if (area_a != area_b)
      return area_a < area_b;
    const int32_t long_a = std::max(a.first, a.second), long_b = std::max(b.first, b.second);
    return long_a != long_b ? long_a < long_b : a.first > b.first;
  });
  return out;
}

} // namespace

std::optional<parsed_atlas_image_name> parse_atlas_image_name(const std::string& file_stem) {
  std::vector<std::string> tokens = split_underscore(file_stem);
  for (size_t i = 0; i < tokens.size(); ++i) {
    auto channel = channel_from_token(tokens[i]);
    if (!channel)
      continue;
    if (i == 0)
      return std::nullopt; // channel token with no base name is invalid.

    parsed_atlas_image_name result;
    result.base_name = join_underscore(tokens, 0, i);
    result.channel = *channel;

    size_t after = i + 1;
    if (after < tokens.size()) {
      if (is_all_digits(tokens.back()) && tokens.size() - 1 >= after) {
        result.frame = std::stoi(tokens.back());
        result.anim_name = join_underscore(tokens, after, tokens.size() - 1);
      } else {
        result.anim_name = join_underscore(tokens, after, tokens.size());
      }
    }
    return result;
  }
  return std::nullopt;
}

std::string atlas_logical_image_name(const parsed_atlas_image_name& parsed) {
  if (parsed.anim_name.empty() && parsed.frame < 0)
    return parsed.base_name;
  std::string frame_str = (parsed.frame < 10 ? "0" : "") + std::to_string(std::max(parsed.frame, 0));
  return parsed.base_name + "_" + parsed.anim_name + "_" + frame_str;
}

bool texture_atlas_toolchain::process(
    const toolchain_input& input, std::vector<std::filesystem::path>& outputs, std::string& error) const {
  auto images_it = input.sources.find("images");
  if (images_it == input.sources.end()) {
    error = "texture_atlas toolchain requires an \"images\" source role";
    return false;
  }
  const std::filesystem::path& images_dir = images_it->second;
  std::error_code ec;
  if (!std::filesystem::is_directory(images_dir, ec) || ec) {
    error = "texture_atlas toolchain's \"images\" source must be a directory: " + images_dir.string();
    return false;
  }

  // The largest page allowed. "page_size" sets both sides.
  const int32_t square = input.meta ? input.meta->get_as<int32_t>("page_size"_key, 4096) : 4096;
  const int32_t max_w = input.meta ? input.meta->get_as<int32_t>("page_width"_key, square) : square;
  const int32_t max_h = input.meta ? input.meta->get_as<int32_t>("page_height"_key, square) : square;
  if (max_w <= 0 || max_h <= 0) {
    error = "texture_atlas toolchain: \"page_size\", \"page_width\" and \"page_height\" must be positive";
    return false;
  }
  // "padding": edge pixels extruded around every packed image so neither
  // linear filtering nor sub-texel UV error samples a neighbour. Default 1,
  // the border every atlas had before the option existed.
  const int32_t padding = input.meta ? input.meta->get_as<int32_t>("padding"_key, 1) : 1;
  if (padding < 0 || padding > 64) {
    error = "texture_atlas toolchain: \"padding\" must be in [0, 64]";
    return false;
  }
  // "mipmaps": how many the renderer uses. A texel of mipmap n covers 2^n
  // pixels and must not reach a neighbour, so they raise the padding.
  const int32_t mip_levels = input.meta ? input.meta->get_as<int32_t>("mipmaps"_key, 0) : 0;
  if (mip_levels < 0 || mip_levels > kMaxMipLevels) {
    error = "texture_atlas toolchain: \"mipmaps\" must be in [0, 6]";
    return false;
  }
  const int32_t kAlign = 1 << mip_levels;
  const int32_t kPad = mip_levels > 0 ? round_up(padding, kAlign) : padding;
  // "filter": recorded in the manifest for the renderer's sampler choice.
  const std::string filter = input.meta ? input.meta->get_as<std::string>("filter"_key, std::string{"linear"}) : "linear";
  if (filter != "linear" && filter != "nearest" && filter != "pixel_art") {
    error = "texture_atlas toolchain: \"filter\" must be \"linear\", \"nearest\" or \"pixel_art\", got \"" + filter +
        "\"";
    return false;
  }
  const bool nearest = filter != "linear"; // resample by whole texels

  atlas_naming naming;
  try {
    naming = atlas_naming{input.meta, input.output_name};
  } catch (const std::runtime_error& e) {
    error = std::string{"texture_atlas toolchain: "} + e.what();
    return false;
  }

  // ── Pass A: discover + group + validate ──────────────────────────────
  std::set<std::string> named_sets; // by a pattern's {direction}
  std::map<std::string, logical_image> grouped;
  for (const auto& entry : std::filesystem::directory_iterator(images_dir, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file())
      continue;
    if (!is_source_image_extension(entry.path().extension().string()))
      continue;

    std::string stem = entry.path().stem().string();
    auto parsed = naming.parse(stem);
    if (!parsed) {
      error = "texture_atlas toolchain: \"" + entry.path().filename().string() +
          (naming.has_pattern() ? "\" does not match \"name_pattern\""
                                : "\" has no recognizable _color/_albedo/_normal suffix");
      return false;
    }
    // Depth maps fed the removed depth buffer
    // (spec/28_unified_deferred_rendering): legacy *_depth sources are
    // recognized and skipped, so older asset directories still bake.
    if (parsed->channel == atlas_channel::Depth)
      continue;

    // '@' and ',' name slice pieces (`<image>@<col>,<row>`).
    if (stem.find_first_of("@,") != std::string::npos) {
      error = "texture_atlas toolchain: \"" + entry.path().filename().string() +
          "\" contains '@' or ',', which are reserved for sliced pieces";
      return false;
    }
    std::string key = logical_image_key(parsed->base_name, parsed->anim_name, parsed->frame);
    logical_image& img = grouped[key];
    img.base_name = parsed->base_name;
    img.anim_name = parsed->anim_name;
    img.frame = parsed->frame;

    int channel_key = static_cast<int>(parsed->channel);
    if (img.channel_files.count(channel_key)) {
      error = "texture_atlas toolchain: duplicate " + std::string(channel_name(parsed->channel)) +
          " source for image \"" + atlas_logical_image_name(*parsed) + "\"";
      return false;
    }
    img.channel_files[channel_key] = entry.path();
    if (!parsed->direction_set.empty())
      named_sets.insert(parsed->direction_set);
  }
  if (grouped.empty()) {
    error = "texture_atlas toolchain: no source images found in " + images_dir.string();
    return false;
  }

  std::vector<logical_image> images;
  images.reserve(grouped.size());
  for (auto& [key, img] : grouped)
    images.push_back(std::move(img));

  bool use_normal = false;
  for (auto& img : images) {
    auto albedo_it = img.channel_files.find(static_cast<int>(atlas_channel::Albedo));
    if (albedo_it == img.channel_files.end()) {
      error = "texture_atlas toolchain: image \"" +
          atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame}) +
          "\" has no albedo/color source";
      return false;
    }
    int w = 0, h = 0, comp = 0;
    if (!stbi_info(albedo_it->second.string().c_str(), &w, &h, &comp)) {
      error = "texture_atlas toolchain: failed reading " + albedo_it->second.string();
      return false;
    }
    img.width = w;
    img.height = h;
    if (img.channel_files.count(static_cast<int>(atlas_channel::Normal)))
      use_normal = true;
  }

  if (!cut_named_pieces(input.meta, images, error))
    return false;
  if (!resolve_pivots(input.meta, images, error))
    return false;
  if (!resolve_borders(input.meta, images, error))
    return false;
  if (!resolve_shapes(input.meta, images, "colliders", &logical_image::collider, false, error) ||
      !resolve_shapes(input.meta, images, "occluders", &logical_image::occluder, false, error))
    return false;
  if (!apply_slices(input.meta, nearest, images, error))
    return false;
  if (!resolve_shapes(input.meta, images, "colliders", &logical_image::collider, true, error) ||
      !resolve_shapes(input.meta, images, "occluders", &logical_image::occluder, true, error))
    return false;

  if (!mark_diamonds(input.meta, images, error))
    return false;

  // ── Pack (largest-first, opening a new page whenever the current one
  //    fills; see stb_rect_pack.h's own recommended usage) ──────────────
  std::vector<stbrp_rect> rects(images.size());
  for (size_t i = 0; i < images.size(); ++i) {
    rects[i].id = static_cast<int>(i);
    rects[i].w = round_up(images[i].width + 2 * kPad, kAlign);
    rects[i].h = round_up(images[i].height + 2 * kPad, kAlign);
  }
  std::sort(rects.begin(), rects.end(), [](const stbrp_rect& a, const stbrp_rect& b) {
    return std::max(a.w, a.h) > std::max(b.w, b.h);
  });

  // Pack at the largest size first, then take the smallest page, by area,
  // that needs no more pages.
  std::optional<page_layout> layout = pack_pages(rects, max_w, max_h, kPad, kAlign);
  if (!layout) {
    error = "texture_atlas toolchain: an image is too large to fit in a " + std::to_string(max_w) + "x" +
        std::to_string(max_h) + " page";
    return false;
  }
  int32_t page_w = max_w, page_h = max_h;
  int64_t packed_area = 0;
  for (const auto& r : rects)
    packed_area += static_cast<int64_t>(r.w) * r.h;
  for (const auto& [w, h] : smaller_pages(max_w, max_h)) {
    if (static_cast<int64_t>(w) * h * layout->num_pages < packed_area)
      continue;
    if (auto smaller = pack_pages(rects, w, h, kPad, kAlign); smaller && smaller->num_pages <= layout->num_pages) {
      page_w = w;
      page_h = h;
      layout = std::move(smaller);
      break;
    }
  }
  const std::vector<int>& page_of = layout->page_of;
  const std::vector<int>& x_of = layout->x_of;
  const std::vector<int>& y_of = layout->y_of;
  const int num_pages = layout->num_pages;

  // ── The manifest and its lookup tables ────────────────────────────────
  baked::atlas_data manifest;
  manifest.page_width = page_w;
  manifest.page_height = page_h;
  manifest.filter = filter;
  manifest.mip_levels = mip_levels;
  manifest.albedo_pages = num_pages;
  manifest.normal_pages = use_normal ? num_pages : 0;
  manifest.images = image_records(images, page_of, x_of, y_of);
  std::vector<baked::atlas_direction_rule> directions;
  if (!read_directions(input.meta, directions, error))
    return false;
  for (const std::string& set : named_sets)
    if (std::none_of(directions.begin(), directions.end(), [&](const auto& rule) { return rule.image == set; }))
      directions.push_back({set, /*mirror=*/false, /*required=*/false});
  std::vector<std::string> warnings;
  try {
    baked::build_atlas_tables(manifest, directions, &warnings);
  } catch (const std::runtime_error& e) {
    error = std::string{"texture_atlas toolchain: "} + e.what();
    return false;
  }
  for (const std::string& warning : warnings)
    std::cerr << (input.meta_path.empty() ? input.output_name : input.meta_path.string()) << ": warning: " << warning
              << "\n";

  // ── Compose page buffers ──────────────────────────────────────────────
  size_t page_area = static_cast<size_t>(page_w) * static_cast<size_t>(page_h) * 4;
  std::vector<std::vector<uint8_t>> albedo_pages(static_cast<size_t>(num_pages), std::vector<uint8_t>(page_area, 0));
  // Flat-normal (128,128,255) / zero-depth (0,0,0) defaults match the
  // renderer's own flat-normal placeholder colour
  // (deferred_capable_renderer::create_solid_texture() in
  // genie_ui_renderer.cpp's render_viewport_deferred()) -- an image with no
  // normal source falls back to the same appearance as an atlas with no
  // normal pages at all.
  std::vector<std::vector<uint8_t>> normal_pages;
  if (use_normal)
    normal_pages.assign(static_cast<size_t>(num_pages), make_filled_page(page_w, page_h, 128, 128, 255, 255));

  for (size_t i = 0; i < images.size(); ++i) {
    logical_image& img = images[i];
    for (int c : {static_cast<int>(atlas_channel::Albedo), static_cast<int>(atlas_channel::Normal)}) {
      auto file_it = img.channel_files.find(c);
      if (file_it == img.channel_files.end())
        continue;
      std::vector<uint8_t>* target = c == static_cast<int>(atlas_channel::Albedo)
          ? &albedo_pages[static_cast<size_t>(page_of[i])]
          : &normal_pages[static_cast<size_t>(page_of[i])];
      std::vector<uint8_t> pixels;
      if (!load_channel_pixels(img, c, nearest, pixels, error))
        return false;
      if (c == static_cast<int>(atlas_channel::Albedo))
        bleed_colors(pixels, img.width, img.height, img.diamond ? std::max(2 * kAlign, kDiamondReach) : 2 * kAlign);
      if (img.diamond && c == static_cast<int>(atlas_channel::Albedo))
        fill_diamond_edge(pixels, img.width, img.height);
      if (img.diamond && c == static_cast<int>(atlas_channel::Normal))
        turn_diamond_normals(pixels);
      blit_padded(*target, page_w, page_h, x_of[i], y_of[i], img.width, img.height, pixels.data(), kPad, kAlign);
    }
  }

  // ── Write page PNGs ────────────────────────────────────────────────────
  auto write_pages = [&](const std::vector<std::vector<uint8_t>>& pages, const char* suffix) -> bool {
    for (size_t p = 0; p < pages.size(); ++p) {
      std::filesystem::path out = input.output_dir / (input.output_name + "." + suffix + "." + std::to_string(p) + ".png");
      if (!stbi_write_png(out.string().c_str(), page_w, page_h, 4, pages[p].data(), page_w * 4)) {
        error = "texture_atlas toolchain: failed writing " + out.string();
        return false;
      }
      outputs.push_back(out);
    }
    return true;
  };
  if (!write_pages(albedo_pages, "albedo"))
    return false;
  if (use_normal && !write_pages(normal_pages, "normal"))
    return false;
  // An earlier bake may have needed more pages: they are consecutive.
  for (const auto& [suffix, count] : {std::pair{"albedo", num_pages}, std::pair{"normal", use_normal ? num_pages : 0}}) {
    for (int p = count;; ++p) {
      const auto stale = input.output_dir / (input.output_name + "." + suffix + "." + std::to_string(p) + ".png");
      if (!std::filesystem::remove(stale, ec))
        break;
    }
  }

  // ── Write per-image thumbnails ─────────────────────────────────────────
  constexpr int kThumbSize = 64;
  std::filesystem::path thumb_dir = input.output_dir / (input.output_name + ".thumbnails");
  std::filesystem::create_directories(thumb_dir);
  for (auto& img : images) {
    const auto& albedo_path = img.channel_files.at(static_cast<int>(atlas_channel::Albedo));
    std::vector<uint8_t> pixels;
    if (!load_channel_pixels(img, static_cast<int>(atlas_channel::Albedo), nearest, pixels, error))
      return false;
    const int dw = img.width, dh = img.height;
    // Pixel art keeps hard texel edges in its thumbnail too.
    unsigned char* thumb = nearest
        ? static_cast<unsigned char*>(stbir_resize(pixels.data(), dw, dh, 0, nullptr, kThumbSize, kThumbSize, 0,
              STBIR_RGBA, STBIR_TYPE_UINT8_SRGB, STBIR_EDGE_CLAMP, STBIR_FILTER_POINT_SAMPLE))
        : stbir_resize_uint8_linear(pixels.data(), dw, dh, 0, nullptr, kThumbSize, kThumbSize, 0, STBIR_RGBA);
    if (!thumb) {
      error = "texture_atlas toolchain: failed generating a thumbnail for " + albedo_path.string();
      return false;
    }
    std::string name = atlas_logical_image_name({img.base_name, atlas_channel::Albedo, img.anim_name, img.frame});
    std::filesystem::path thumb_out = thumb_dir / (name + ".png");
    bool ok = stbi_write_png(thumb_out.string().c_str(), kThumbSize, kThumbSize, 4, thumb, kThumbSize * 4) != 0;
    free(thumb);
    if (!ok) {
      error = "texture_atlas toolchain: failed writing " + thumb_out.string();
      return false;
    }
    outputs.push_back(thumb_out);
  }

  // ── Write the binary .atlas manifest (spec/40_binary_baked_assets) ────
  std::filesystem::path manifest_out = input.output_dir / (input.output_name + ".atlas");
  if (!baked::write_file(manifest_out, baked::encode_atlas(manifest), error)) {
    error = "texture_atlas toolchain: " + error;
    return false;
  }
  outputs.push_back(manifest_out);

  return true;
}

void register_texture_atlas_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<texture_atlas_toolchain>());
}

} // namespace bdg::genie::toolchains
