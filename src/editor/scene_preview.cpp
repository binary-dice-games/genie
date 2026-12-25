// MIT License © 2026 Binary Dice Games
/// @file scene_preview.cpp
#include "src/editor/scene_preview.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Signature (8) + IHDR (4 length, 4 type, 13 data, 4 crc).
constexpr size_t kAfterHeader = 8 + 25;
constexpr const char* kPreviewKeyword = "genie:area"; ///< Of the PNG text chunk.
constexpr std::array<uint8_t, 8> kPngSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

/// @brief Grows a rectangle point by point.
struct bounds_builder {
  static constexpr float kInf = std::numeric_limits<float>::infinity();
  rect r{{kInf, kInf}, {-kInf, -kInf}};

  void add(vec2 p) {
    r.min = {std::min(r.min.x, p.x), std::min(r.min.y, p.y)};
    r.max = {std::max(r.max.x, p.x), std::max(r.max.y, p.y)};
  }
};

/// @brief The turned (and foreshortened) view a preview is seen in.
view_2d preview_view(view_heading heading) {
  view_2d view;
  view.heading = heading;
  view.pitch = is_diagonal(heading) ? view_pitch::isometric : view_pitch::top;
  return view;
}

/// @brief The picture plane of a preview, for ground points at a height.
struct picture_plane {
  world_plane plane;
  view_2d view;

  vec2 point(vec2 ground, float height) const {
    const vec2 q = view.turn_vector(ground);
    return {q.x, (plane == world_plane::side ? 0.0f : q.y * view.ground_squash()) - height};
  }

  void add(bounds_builder& out, const rect& ground, float height) const {
    for (const vec2 p : {ground.min, ground.max, vec2{ground.min.x, ground.max.y}, vec2{ground.max.x, ground.min.y}})
      out.add(point(p, height));
  }
};

/// @brief Adds the local rectangle @p local of a sprite or text of @p obj.
void add_card(bounds_builder& out, object& obj, const rect& local, bool flat, const picture_plane& picture) {
  const rect drawn = obj.draw_transform().transform_rect(local);
  const float height = placed_height(obj);
  if (flat) {
    picture.add(out, drawn, height);
    return;
  }
  // It stands on its floor point and keeps its shape however the view turns.
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  const vec2 floor = obj.draw_transform().apply(pose ? pose->sort_offset() : vec2{});
  const vec2 base = picture.point(floor, height);
  out.add(base + (drawn.min - floor));
  out.add(base + (drawn.max - floor));
}

void add_tilemap(bounds_builder& out, object& obj, const tilemap_component& map, float level_height,
    const picture_plane& picture) {
  const tile_grid grid = map.grid(map.cached_tileset());
  const float base = placed_height(obj);
  for (const face_ref& at : map.faces()) {
    const auto cells = map.bounds(std::nullopt, at);
    if (!cells)
      continue;
    const auto [x0, y0, x1, y1] = *cells;
    rect local = grid.cell_bounds({x0, y0});
    const rect last = grid.cell_bounds({x1, y1});
    local.min = {std::min(local.min.x, last.min.x), std::min(local.min.y, last.min.y)};
    local.max = {std::max(local.max.x, last.max.x), std::max(local.max.y, last.max.y)};
    const rect ground = map.draw_transform().transform_rect(local);
    const float low = base + static_cast<float>(at.level) * level_height;
    picture.add(out, ground, low);
    if (at.face != tile_face::floor) // walls and ramps reach the level above
      picture.add(out, ground, low + level_height);
  }
}

uint32_t png_crc(const uint8_t* data, size_t size) {
  uint32_t crc = 0xffffffffu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

void put_u32(std::vector<uint8_t>& out, uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8)
    out.push_back(static_cast<uint8_t>(v >> shift));
}

uint32_t get_u32(const uint8_t* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}

} // namespace

world_plane scene_plane(const scene& sc) {
  return sc.vertical_physics() ? world_plane::side : world_plane::floor;
}

std::optional<rect> scene_content_bounds(scene& sc, world_plane plane, view_heading heading) {
  const picture_plane picture{plane, preview_view(heading)};
  bounds_builder out;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible() || lyr.screen_space() || lyr.parallax_scale() != 1.0f)
      return;
    for (const mesh_cell_ref& cell : lyr.query(rect{{-1e7f, -1e7f}, {1e7f, 1e7f}})) {
      if (!cell.obj || cell.cell_index >= kTilemapWallCell)
        continue; // tilemaps and texts are added below
      if (auto* mesh = dynamic_cast<sprite_component*>(cell.obj->find_component("SpriteComponent"_key)))
        add_card(out, *cell.obj, mesh->local_cell_rect(cell.cell_index), mesh->flat_on_ground(), picture);
    }
    lyr.for_each_component<text_component>("TextComponent"_key, [&](object& obj, text_component& text) {
      add_card(out, obj, text.local_rect(), text.flat_on_ground(), picture);
    });
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
      add_tilemap(out, obj, map, sc.cell_size(), picture);
    });
  });
  if (!(out.r.min.x < out.r.max.x) || !(out.r.min.y < out.r.max.y))
    return std::nullopt;
  return out.r;
}

std::vector<uint8_t> tag_scene_preview(const std::vector<uint8_t>& png, const scene_preview_info& info) {
  if (png.size() < kAfterHeader || !std::equal(kPngSignature.begin(), kPngSignature.end(), png.begin()))
    return {};
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text.precision(9);
  text << info.area.min.x << ' ' << info.area.min.y << ' ' << info.area.max.x << ' ' << info.area.max.y << ' '
       << (info.plane == world_plane::side ? "side" : "floor");
  std::vector<uint8_t> chunk{'t', 'E', 'X', 't'};
  chunk.insert(chunk.end(), kPreviewKeyword, kPreviewKeyword + std::strlen(kPreviewKeyword) + 1);
  const std::string value = text.str();
  chunk.insert(chunk.end(), value.begin(), value.end());

  std::vector<uint8_t> out(png.begin(), png.begin() + kAfterHeader);
  put_u32(out, static_cast<uint32_t>(chunk.size() - 4));
  out.insert(out.end(), chunk.begin(), chunk.end());
  put_u32(out, png_crc(chunk.data(), chunk.size()));
  out.insert(out.end(), png.begin() + kAfterHeader, png.end());
  return out;
}

std::optional<scene_preview_info> read_scene_preview_info(const std::filesystem::path& png) {
  std::ifstream in(png, std::ios::binary);
  std::array<uint8_t, kAfterHeader + 8> head{};
  if (!in.read(reinterpret_cast<char*>(head.data()), head.size()) ||
      !std::equal(kPngSignature.begin(), kPngSignature.end(), head.begin()))
    return std::nullopt;
  const uint32_t length = get_u32(head.data() + kAfterHeader);
  const size_t keyword = std::strlen(kPreviewKeyword) + 1;
  if (std::memcmp(head.data() + kAfterHeader + 4, "tEXt", 4) != 0 || length <= keyword || length > 256)
    return std::nullopt;
  std::string body(length, '\0');
  if (!in.read(body.data(), length) || body.compare(0, keyword, std::string(kPreviewKeyword) + '\0') != 0)
    return std::nullopt;
  std::istringstream text(body.substr(keyword));
  text.imbue(std::locale::classic());
  scene_preview_info info;
  std::string plane;
  if (!(text >> info.area.min.x >> info.area.min.y >> info.area.max.x >> info.area.max.y >> plane))
    return std::nullopt;
  info.plane = plane == "side" ? world_plane::side : world_plane::floor;
  // The header chunk starts with them.
  info.width = static_cast<int>(get_u32(head.data() + 16));
  info.height = static_cast<int>(get_u32(head.data() + 20));
  return info;
}

// ── Directions ───────────────────────────────────────────────────────────────

namespace {

constexpr std::array<view_heading, 8> kHeadings{view_heading::north, view_heading::east, view_heading::south,
    view_heading::west, view_heading::north_west, view_heading::north_east, view_heading::south_east,
    view_heading::south_west};

} // namespace

std::string scene_preview_file(const std::string& scene, view_heading heading) {
  // A diagonal is named after the direction the view was authored with.
  constexpr const char* kNames[] = {"north", "east", "south", "west"};
  if (heading == view_heading::north)
    return scene + kScenePreviewSuffix;
  return scene + ".preview." + (is_diagonal(heading) ? "iso_" : "") +
      kNames[static_cast<size_t>(quarter_heading(heading))] + ".png";
}

std::optional<std::pair<std::string, view_heading>> parse_scene_preview_file(const std::string& file) {
  for (const view_heading heading : kHeadings) {
    const std::string suffix = scene_preview_file(".scene", heading);
    if (file.size() > suffix.size() && file.compare(file.size() - suffix.size(), suffix.size(), suffix) == 0)
      return std::pair{file.substr(0, file.size() - suffix.size()) + ".scene", heading};
  }
  return std::nullopt;
}

vec2 to_scene_preview(vec2 p, world_plane plane, view_heading heading) {
  const view_2d view = preview_view(heading);
  if (plane == world_plane::side)
    return {view.turn_vector({p.x, 0.0f}).x, p.y};
  const vec2 q = view.turn_vector(p);
  return {q.x, q.y * view.ground_squash()};
}

vec2 from_scene_preview(vec2 q, world_plane plane, view_heading heading) {
  const view_2d view = preview_view(heading);
  if (plane == world_plane::side)
    return {view.unturn_vector({q.x, 0.0f}).x, q.y};
  return view.ground_vector(q);
}

// ── Smaller versions ─────────────────────────────────────────────────────────

std::string scene_preview_level_file(const std::string& file, int level) {
  if (level == 0)
    return file;
  return file.substr(0, file.size() - std::strlen(".png")) + "." + std::to_string(1 << level) + ".png";
}

bool is_scene_preview_file(const std::string& path) {
  const std::string name = std::filesystem::path(path).filename().string();
  return name.find(".scene.preview.") != std::string::npos && name.size() > 4 &&
      name.compare(name.size() - 4, 4, ".png") == 0;
}

int scene_preview_max_level(int width, int height) {
  constexpr int kSmallEnough = 256;
  int level = 0;
  while (level + 1 < kScenePreviewLevels && scene_preview_level_size(std::max(width, height), level) > kSmallEnough)
    ++level;
  return level;
}

std::vector<uint8_t> square_scene_preview(const std::vector<uint8_t>& rgba, int& width, int& height) {
  const int side = std::max(width, height), left = (side - width) / 2, top = (side - height) / 2;
  std::vector<uint8_t> out(static_cast<size_t>(side) * static_cast<size_t>(side) * 4u);
  for (int y = 0; y < height; ++y)
    std::copy_n(rgba.begin() + static_cast<std::ptrdiff_t>(y) * width * 4, width * 4,
        out.begin() + (static_cast<std::ptrdiff_t>(top + y) * side + left) * 4);
  width = height = side;
  return out;
}

std::vector<uint8_t> halve_scene_preview(const std::vector<uint8_t>& rgba, int& width, int& height) {
  const int w = scene_preview_level_size(width, 1), h = scene_preview_level_size(height, 1);
  std::vector<uint8_t> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      // Weighted by alpha, so what is transparent does not tint the edges.
      uint32_t sum[4] = {};
      for (int i = 0; i < 4; ++i) {
        const int sx = std::min(2 * x + (i & 1), width - 1), sy = std::min(2 * y + (i >> 1), height - 1);
        const uint8_t* p = &rgba[(static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)) * 4u];
        for (int c = 0; c < 3; ++c)
          sum[c] += uint32_t{p[c]} * p[3];
        sum[3] += p[3];
      }
      uint8_t* q = &out[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u];
      for (int c = 0; c < 3; ++c)
        q[c] = sum[3] ? static_cast<uint8_t>((sum[c] + sum[3] / 2) / sum[3]) : uint8_t{0};
      q[3] = static_cast<uint8_t>((sum[3] + 2) / 4);
    }
  width = w;
  height = h;
  return out;
}

} // namespace bdg::genie
