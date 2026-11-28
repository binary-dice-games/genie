// MIT License © 2026 Binary Dice Games
/// @file texture_atlas_toolchain.cpp
#include "src/toolchains/texture_atlas_toolchain.hpp"

#include "src/toolchains/json_write.hpp"

#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#include <stb_rect_pack.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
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
};

std::string logical_image_key(const std::string& base_name, const std::string& anim_name, int frame) {
  return base_name + "\x1f" + anim_name + "\x1f" + std::to_string(frame);
}

/// @brief Padded RGBA blit: copies @p w x @p h pixels from @p src into
///        @p page at (@p px, @p py), then extends a @p pad-pixel border by
///        clamping to the nearest source pixel (not leaving it at whatever
///        the page's own default fill was) -- this is what keeps adjacent
///        atlas images from bleeding into each other under the renderer's
///        linear-filtering sampler (`sdl3_gpu_renderer`'s `default_sampler_`)
///        at a packed image's own edges.
void blit_padded(
    std::vector<uint8_t>& page, int page_size, int px, int py, int w, int h, const unsigned char* src, int pad) {
  auto set_px = [&](int x, int y, const unsigned char* rgba) {
    if (x < 0 || y < 0 || x >= page_size || y >= page_size)
      return;
    size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(page_size) + static_cast<size_t>(x)) * 4;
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
  for (int y = -pad; y < h + pad; ++y) {
    for (int x = -pad; x < w + pad; ++x)
      set_px(px + x, py + y, get_src(x, y));
  }
}

std::vector<uint8_t> make_filled_page(int page_size, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  std::vector<uint8_t> page(static_cast<size_t>(page_size) * static_cast<size_t>(page_size) * 4);
  for (size_t i = 0; i < page.size(); i += 4) {
    page[i + 0] = r;
    page[i + 1] = g;
    page[i + 2] = b;
    page[i + 3] = a;
  }
  return page;
}

std::string serialize_images(const std::vector<logical_image>& images, const std::vector<int>& page_of,
    const std::vector<int>& x_of, const std::vector<int>& y_of) {
  std::ostringstream oss;
  oss << "[";
  for (size_t i = 0; i < images.size(); ++i) {
    if (i)
      oss << ",";
    const logical_image& img = images[i];
    std::string name = img.anim_name.empty() && img.frame < 0
        ? img.base_name
        : img.base_name + "_" + img.anim_name + "_" + (img.frame < 10 ? "0" : "") + std::to_string(img.frame);
    oss << "\n    {\"name\": " << json_string(name) << ", \"page\": " << page_of[i] << ", \"x\": " << x_of[i]
        << ", \"y\": " << y_of[i] << ", \"w\": " << img.width << ", \"h\": " << img.height;
    if (!img.anim_name.empty())
      oss << ", \"anim\": " << json_string(img.base_name + "_" + img.anim_name);
    if (img.frame >= 0)
      oss << ", \"frame\": " << img.frame;
    oss << "}";
  }
  oss << "\n  ]";
  return oss.str();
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

  int32_t page_size = input.meta ? input.meta->get_as<int32_t>("page_size"_key, 4096) : 4096;
  if (page_size <= 0) {
    error = "texture_atlas toolchain: \"page_size\" must be positive";
    return false;
  }
  // "padding": edge pixels extruded around every packed image so neither
  // linear filtering nor sub-texel UV error samples a neighbour. Default 1,
  // the border every atlas had before the option existed.
  const int32_t kPad = input.meta ? input.meta->get_as<int32_t>("padding"_key, 1) : 1;
  if (kPad < 0 || kPad > 64) {
    error = "texture_atlas toolchain: \"padding\" must be in [0, 64]";
    return false;
  }
  // "filter": recorded in the manifest for the renderer's sampler choice.
  const std::string filter = input.meta ? input.meta->get_as<std::string>("filter"_key, std::string{"linear"}) : "linear";
  if (filter != "linear" && filter != "nearest") {
    error = "texture_atlas toolchain: \"filter\" must be \"linear\" or \"nearest\", got \"" + filter + "\"";
    return false;
  }
  const bool nearest = filter == "nearest";

  // ── Pass A: discover + group + validate ──────────────────────────────
  std::map<std::string, logical_image> grouped;
  for (const auto& entry : std::filesystem::directory_iterator(images_dir, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file())
      continue;
    if (!is_source_image_extension(entry.path().extension().string()))
      continue;

    std::string stem = entry.path().stem().string();
    auto parsed = parse_atlas_image_name(stem);
    if (!parsed) {
      error = "texture_atlas toolchain: \"" + entry.path().filename().string() +
          "\" has no recognizable _color/_albedo/_normal/_depth suffix";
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
  }
  if (grouped.empty()) {
    error = "texture_atlas toolchain: no source images found in " + images_dir.string();
    return false;
  }

  std::vector<logical_image> images;
  images.reserve(grouped.size());
  for (auto& [key, img] : grouped)
    images.push_back(std::move(img));

  bool use_normal = false, use_depth = false;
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
    if (img.channel_files.count(static_cast<int>(atlas_channel::Depth)))
      use_depth = true;
  }

  // ── Pack (largest-first, opening a new page whenever the current one
  //    fills; see stb_rect_pack.h's own recommended usage) ──────────────
  std::vector<stbrp_rect> remaining(images.size());
  for (size_t i = 0; i < images.size(); ++i) {
    remaining[i].id = static_cast<int>(i);
    remaining[i].w = images[i].width + 2 * kPad;
    remaining[i].h = images[i].height + 2 * kPad;
  }
  std::sort(remaining.begin(), remaining.end(), [](const stbrp_rect& a, const stbrp_rect& b) {
    return std::max(a.w, a.h) > std::max(b.w, b.h);
  });

  std::vector<int> page_of(images.size(), -1), x_of(images.size(), 0), y_of(images.size(), 0);
  int num_pages = 0;
  while (!remaining.empty()) {
    std::vector<stbrp_node> nodes(static_cast<size_t>(page_size));
    stbrp_context ctx{};
    stbrp_init_target(&ctx, page_size, page_size, nodes.data(), static_cast<int>(nodes.size()));
    stbrp_pack_rects(&ctx, remaining.data(), static_cast<int>(remaining.size()));

    std::vector<stbrp_rect> next_remaining;
    for (const auto& r : remaining) {
      if (r.was_packed) {
        page_of[static_cast<size_t>(r.id)] = num_pages;
        x_of[static_cast<size_t>(r.id)] = r.x + kPad;
        y_of[static_cast<size_t>(r.id)] = r.y + kPad;
      } else {
        next_remaining.push_back(r);
      }
    }
    if (next_remaining.size() == remaining.size()) {
      error = "texture_atlas toolchain: an image is too large to fit in a " + std::to_string(page_size) + "x" +
          std::to_string(page_size) + " page";
      return false;
    }
    remaining = std::move(next_remaining);
    ++num_pages;
  }

  // ── Compose page buffers ──────────────────────────────────────────────
  size_t page_area = static_cast<size_t>(page_size) * static_cast<size_t>(page_size) * 4;
  std::vector<std::vector<uint8_t>> albedo_pages(static_cast<size_t>(num_pages), std::vector<uint8_t>(page_area, 0));
  // Flat-normal (128,128,255) / zero-depth (0,0,0) defaults match the
  // renderer's own existing no-normal/no-depth placeholder colors
  // (deferred_capable_renderer::create_solid_texture() calls in
  // genie_ui_renderer.cpp's render_viewport_deferred()) -- an image with no
  // normal/depth source correctly falls back to the same appearance at
  // atlas granularity that a materal with no normal/depth texture at all
  // already falls back to today.
  std::vector<std::vector<uint8_t>> normal_pages, depth_pages;
  if (use_normal)
    normal_pages.assign(static_cast<size_t>(num_pages), make_filled_page(page_size, 128, 128, 255, 255));
  if (use_depth)
    depth_pages.assign(static_cast<size_t>(num_pages), make_filled_page(page_size, 0, 0, 0, 255));

  for (size_t i = 0; i < images.size(); ++i) {
    logical_image& img = images[i];
    for (int c = 0; c < 3; ++c) {
      auto file_it = img.channel_files.find(c);
      if (file_it == img.channel_files.end())
        continue;
      std::vector<uint8_t>* target = c == static_cast<int>(atlas_channel::Albedo)
          ? &albedo_pages[static_cast<size_t>(page_of[i])]
          : (c == static_cast<int>(atlas_channel::Normal) ? &normal_pages[static_cast<size_t>(page_of[i])]
                                                            : &depth_pages[static_cast<size_t>(page_of[i])]);
      int dw = 0, dh = 0, dcomp = 0;
      unsigned char* pixels = stbi_load(file_it->second.string().c_str(), &dw, &dh, &dcomp, 4);
      if (!pixels) {
        error = "texture_atlas toolchain: failed decoding " + file_it->second.string();
        return false;
      }
      if (dw == img.width && dh == img.height) {
        blit_padded(*target, page_size, x_of[i], y_of[i], img.width, img.height, pixels, kPad);
        stbi_image_free(pixels);
      } else {
        // A channel image doesn't need to be authored at its logical
        // image's exact albedo resolution -- only the *packed rect* (and
        // therefore the UV sub-rect every channel shares) needs to match,
        // so resample to fit rather than requiring pixel-perfect source
        // dimensions from content authors.
        unsigned char* resized = nearest
            ? static_cast<unsigned char*>(stbir_resize(pixels, dw, dh, 0, nullptr, img.width, img.height, 0,
                  STBIR_RGBA, STBIR_TYPE_UINT8, STBIR_EDGE_CLAMP, STBIR_FILTER_POINT_SAMPLE))
            : stbir_resize_uint8_linear(pixels, dw, dh, 0, nullptr, img.width, img.height, 0, STBIR_RGBA);
        stbi_image_free(pixels);
        if (!resized) {
          error = "texture_atlas toolchain: failed resampling " + file_it->second.string();
          return false;
        }
        blit_padded(*target, page_size, x_of[i], y_of[i], img.width, img.height, resized, kPad);
        free(resized);
      }
    }
  }

  // ── Write page PNGs ────────────────────────────────────────────────────
  auto write_pages = [&](const std::vector<std::vector<uint8_t>>& pages, const char* suffix) -> bool {
    for (size_t p = 0; p < pages.size(); ++p) {
      std::filesystem::path out = input.output_dir / (input.output_name + "." + suffix + "." + std::to_string(p) + ".png");
      if (!stbi_write_png(out.string().c_str(), page_size, page_size, 4, pages[p].data(), page_size * 4)) {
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
  if (use_depth && !write_pages(depth_pages, "depth"))
    return false;

  // ── Write per-image thumbnails ─────────────────────────────────────────
  constexpr int kThumbSize = 64;
  std::filesystem::path thumb_dir = input.output_dir / (input.output_name + ".thumbnails");
  std::filesystem::create_directories(thumb_dir);
  for (auto& img : images) {
    const auto& albedo_path = img.channel_files.at(static_cast<int>(atlas_channel::Albedo));
    int dw = 0, dh = 0, dcomp = 0;
    unsigned char* pixels = stbi_load(albedo_path.string().c_str(), &dw, &dh, &dcomp, 4);
    if (!pixels) {
      error = "texture_atlas toolchain: failed decoding " + albedo_path.string() + " for its thumbnail";
      return false;
    }
    // Pixel art keeps hard texel edges in its thumbnail too.
    unsigned char* thumb = nearest
        ? static_cast<unsigned char*>(stbir_resize(pixels, dw, dh, 0, nullptr, kThumbSize, kThumbSize, 0, STBIR_RGBA,
              STBIR_TYPE_UINT8_SRGB, STBIR_EDGE_CLAMP, STBIR_FILTER_POINT_SAMPLE))
        : stbir_resize_uint8_linear(pixels, dw, dh, 0, nullptr, kThumbSize, kThumbSize, 0, STBIR_RGBA);
    stbi_image_free(pixels);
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

  // ── Write the .atlas manifest (hand-written JSON text -- see
  //    json_write.hpp's doc comment for why: bison::extensions::to_json()
  //    can't produce an array, and this is a fixed on-disk schema meant to
  //    round-trip byte-for-byte, not a bison::dynamic dump) ───────────────
  std::ostringstream manifest;
  manifest << "{\n"
           << "  \"page_size\": " << page_size << ",\n"
           << "  \"filter\": \"" << filter << "\",\n"
           << "  \"channels\": {\"albedo\": " << num_pages << ", \"normal\": " << (use_normal ? num_pages : 0)
           << ", \"depth\": " << (use_depth ? num_pages : 0) << "},\n"
           << "  \"images\": " << serialize_images(images, page_of, x_of, y_of) << "\n"
           << "}\n";
  std::filesystem::path manifest_out = input.output_dir / (input.output_name + ".atlas");
  std::ofstream manifest_file(manifest_out, std::ios::trunc);
  manifest_file << manifest.str();
  if (!manifest_file) {
    error = "texture_atlas toolchain: failed writing " + manifest_out.string();
    return false;
  }
  outputs.push_back(manifest_out);

  return true;
}

void register_texture_atlas_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<texture_atlas_toolchain>());
}

} // namespace bdg::genie::toolchains
