// MIT License © 2026 Binary Dice Games
/**
 * @file test_isometric_pixels.cpp
 * @brief Isometric art on whole pixels (spec/75_buildings/DESIGN.md section
 *        3.6): the genie app draws a project of noise images on both
 *        backends, and every pixel has to equal its source.
 */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "tests/demo_screenshot.hpp"

#include <stb_image_write.h>

#include <array>
#include <cmath>
#include <map>
#include <random>
#include <sstream>
#include <tuple>

namespace {

using demo_screenshot::fs::path;
namespace fs = demo_screenshot::fs;

constexpr int kDiamond = 64; ///< Width of a cell's diamond, pixels.
constexpr int kWidth = 480, kHeight = 320;
const float kCell = static_cast<float>(kDiamond) * std::sqrt(0.5f);

/// An RGBA picture with its pivot in pixels from the top left.
struct picture {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  int pivot_x = 0, pivot_y = 0;
  const uint8_t* px(int x, int y) const { return &rgba[(static_cast<size_t>(y) * w + x) * 4]; }
  uint8_t* px(int x, int y) { return &rgba[(static_cast<size_t>(y) * w + x) * 4]; }
};

/// Opaque noise: no two neighbouring pixels are alike, so the least blur or
/// shift shows.
picture noise(int w, int h, unsigned seed) {
  picture out{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 255), w / 2, h};
  std::mt19937 random(seed);
  for (size_t i = 0; i < out.rgba.size(); ++i)
    if (i % 4 != 3)
      out.rgba[i] = static_cast<uint8_t>(40 + random() % 200);
  return out;
}

/// A project with one scene, `scenes/test.scene`, and an atlas
/// `textures/art.atlas`, in a directory of its own.
class pixel_project {
 public:
  explicit pixel_project(const std::string& name) : dir_(fs::temp_directory_path() / name) {
    fs::remove_all(dir_);
    write("genie.project", R"({"name": "Pixels", "format": 1, "startup_scene": "scenes/test.scene",
        "settings": {"video": {"width": )" + std::to_string(kWidth) + R"(, "height": )" + std::to_string(kHeight) + "}}}");
    write("assets/scenes/test.meta",
        R"({"toolchain": "scene", "sources": [{"role": "scene", "path": "test.scene"}]})");
  }

  void write(const path& file, const std::string& text) const {
    fs::create_directories((dir_ / file).parent_path());
    std::ofstream(dir_ / file, std::ios::binary) << text;
  }

  /// @param own_pivot  False: the atlas is told of none.
  void add_image(const std::string& name, const picture& p, bool own_pivot = true) {
    const path file = dir_ / "assets/textures/art" / (name + "_color.png");
    fs::create_directories(file.parent_path());
    ASSERT_TRUE(stbi_write_png(file.string().c_str(), p.w, p.h, 4, p.rgba.data(), p.w * 4));
    if (own_pivot)
      pivots_ += (pivots_.empty() ? "" : ",") + ("{\"image\": \"" + name + "\", \"pivot_px\": [") +
        std::to_string(p.pivot_x) + "," + std::to_string(p.pivot_y) + "]}";
  }

  /// The object @p name with @p components (JSON, without the pose).
  void add_object(const std::string& name, float x, float y, const std::string& components) {
    std::ostringstream o;
    o << (objects_.empty() ? "" : ",") << R"({"class": "Object", "key": ")" << name << R"(", "id": "#)" << std::hex
      << (0x1000 + ++count_) << std::dec << R"(", "fields": {"name": ")" << name << R"("}, "children": [], "components": [
        {"class": "PoseComponent", "fields": {"position": [)" << x << "," << y << R"(, 0.0]}}, )" << components << "]}";
    objects_ += o.str();
  }

  /// A sprite of @p image, as large as its picture, its pivot at a place.
  void add_sprite(const std::string& name, const std::string& image, const picture& p, float x, float y) {
    add_object(name, x, y, R"({"class": "SpriteComponent", "fields": {"image": "textures/art.atlas#)" + image +
            R"(", "pivot_source": "Image", "size_mode": "Manual", "width": )" + std::to_string(p.w) + R"(.0, "height": )" +
            std::to_string(p.h) + ".0}}");
  }

  /// Declares the tileset `tilesets/city.tileset` with @p buildings (JSON of the
  /// `.meta`'s list) and more members with a leading comma.
  void set_buildings(const std::string& buildings, const std::string& more = {}) const {
    write("assets/tilesets/city.meta", R"({"toolchain": "tileset", "sources": [
        {"role": "images", "path": "../textures/art"}, {"role": "atlas", "path": "../textures/art.meta"}],
        "atlas": "textures/art.atlas", "grid": {"tile_size": [32, 32], "isometric_width": )" +
            std::to_string(kDiamond) + R"(}, "buildings": )" + buildings + more + "}");
  }

  /// A building, or with face 0 a floor tile of the tileset's `"loose"` list.
  struct placed {
    std::string name;
    int x, y, level;
    int face = 10; ///< Front: 10 south, 11 west, 12 north, 13 east.
  };
  /// A map of @p buildings.
  void add_map(const std::vector<placed>& buildings) {
    std::map<std::array<int, 4>, std::array<int, 256>> chunks;
    for (const placed& b : buildings) {
      const int cx = static_cast<int>(std::floor(b.x / 16.0)), cy = static_cast<int>(std::floor(b.y / 16.0));
      chunks[{cx, cy, b.face, b.level}][static_cast<size_t>((b.y - cy * 16) * 16 + b.x - cx * 16)] =
          b.face ? tile_id("building/" + b.name + "#0") : tile_id("loose/" + b.name);
    }
    std::ostringstream o;
    for (const auto& [at, ids] : chunks) {
      o << (o.tellp() > 0 ? "," : "") << R"({"$ints": [)" << at[0] << "," << at[1] << "," << at[2] << "," << at[3];
      for (int id : ids)
        o << "," << id;
      o << "]}";
    }
    add_object("City", 0, 0, R"({"class": "TilemapComponent", "fields": {"tileset": "tilesets/city.tileset",
        "chunks": {"$list": [)" + o.str() + "]}}}");
  }

  /// Bakes and draws the scene with the camera at (@p x, @p y), unsnapped.
  demo_screenshot::render_result render(const std::string& renderer, float x, float y, const std::string& tag,
      const std::string& direction = "North") {
    write("assets/textures/art.meta", R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "art"}],
        "output_name": "art", "page_size": 1024, "filter": "linear", "pivots": [)" + pivots_ + "]" + atlas_ + "}");
    const std::string objects = objects_;
    add_object("Light", 0, 0, R"({"class": "LightComponent", "fields": {"light_type": "Ambient", "intensity": 1.0,
        "color": [1.0, 1.0, 1.0], "range": 300.0}})");
    add_object("Camera", x, y, R"({"class": "CameraComponent", "fields": {"pixel_snap": true, "view_pitch": ")" + pitch_ + R"(",
        "background_color": [0.0, 0.0, 0.0, 1.0], "view_direction": ")" + direction + R"(", "orthographic_size": )" +
            std::to_string(kHeight / 2) + ".0}}");
    write("assets/scenes/test.scene", R"({"genie_scene": 1, "fields": {)" + cells_ + R"(}, "layers": [{"class": "Layer", "key": "World",
        "fields": {"name": "World", "sort_mode": "YSort"}, "objects": [)" + objects_ + "]}]}");
    objects_ = objects;
    return demo_screenshot::render(renderer, "test", "", tag, dir_.string(), true);
  }

  std::string pitch_ = "Isometric";
  std::string cells_ = "\"isometric_cell_width\": " + std::to_string(kDiamond); ///< The scene's fields.
  std::string atlas_; ///< More members of the atlas's `.meta`, with a leading comma.

 private:
  /// What the toolchain makes of a tile's key: maps hold it, so it must never
  /// change.
  static int tile_id(const std::string& key) {
    uint32_t h = 2166136261u;
    for (unsigned char c : key)
      h = (h ^ c) * 16777619u;
    return static_cast<int>((h ^ (h >> 23)) & 0x7fffffu) + 1;
  }

  path dir_;
  std::string pivots_, objects_;
  int count_ = 0;
};

/// The screen pixel whose top left corner the world origin is drawn at, for
/// a North view from (@p x, @p y).
std::pair<int, int> origin_on_screen(float x, float y) {
  const float d = std::sqrt(0.5f);
  return {static_cast<int>(std::lround(kWidth / 2 - (x - y) * d)),
      static_cast<int>(std::lround(kHeight / 2 - (x + y) * d * 0.5f))};
}

/// Differing pixels between @p p, drawn with its pivot at (@p x, @p y), and
/// the screenshot; pixels for which @p covered holds are not compared.
template <typename Fn>
int differing(const demo_screenshot::image& shot, const picture& p, int x, int y, Fn&& covered) {
  int bad = 0, seen = 0;
  for (int j = 0; j < p.h; ++j)
    for (int i = 0; i < p.w; ++i) {
      const int sx = x - p.pivot_x + i, sy = y - p.pivot_y + j;
      if (p.px(i, j)[3] == 0 || sx < 0 || sy < 0 || sx >= shot.w || sy >= shot.h || covered(sx, sy))
        continue;
      ++seen;
      for (int c = 0; c < 3; ++c)
        if (std::abs(shot.px(sx, sy)[c] - p.px(i, j)[c]) > 2) {
          ++bad;
          break;
        }
    }
  EXPECT_GT(seen, p.w * p.h / 8) << "hardly anything to compare";
  return bad;
}

/// What a scene should look like: pictures painted one over the other.
struct canvas {
  std::vector<int> px = std::vector<int>(static_cast<size_t>(kWidth) * kHeight, -1); ///< 0xRRGGBB, -1: not compared.

  void paint(const picture& p, int x, int y) {
    for (int j = 0; j < p.h; ++j)
      for (int i = 0; i < p.w; ++i) {
        const int sx = x - p.pivot_x + i, sy = y - p.pivot_y + j;
        const uint8_t* c = p.px(i, j);
        if (c[3] && sx >= 0 && sy >= 0 && sx < kWidth && sy < kHeight)
          px[static_cast<size_t>(sy) * kWidth + sx] = c[0] << 16 | c[1] << 8 | c[2];
      }
  }

  /// Painted pixels that @p shot has otherwise. The outermost ones are the
  /// window's border.
  int differing(const demo_screenshot::image& shot) const {
    int bad = 0;
    for (int y = 1; y < kHeight - 1; ++y)
      for (int x = 1; x < kWidth - 1; ++x)
        if (const int want = px[static_cast<size_t>(y) * kWidth + x]; want >= 0) {
          const auto* got = shot.px(x, y);
          bad += std::abs(got[0] - (want >> 16)) > 2 || std::abs(got[1] - (want >> 8 & 255)) > 2 ||
              std::abs(got[2] - (want & 255)) > 2;
        }
    return bad;
  }
};

/// Where the corner (@p x, @p y) of the cells, @p level levels up, is on the
/// screen, from the world origin.
std::pair<int, int> corner(int x, int y, int level = 0) {
  return {(x - y) * kDiamond / 2,
      static_cast<int>(std::lround(static_cast<float>((x + y) * kDiamond / 4) - static_cast<float>(level) * kCell))};
}

/// Camera places: on a whole pixel, off it, and far from the origin.
constexpr std::pair<float, float> kCameras[] = {{0.0f, 0.0f}, {13.0f, 50.0f}, {-71.37f, 22.9f}};

class IsometricPixels : public ::testing::TestWithParam<const char*> {};

} // namespace

TEST_P(IsometricPixels, SpriteEqualsItsSource) {
  pixel_project project("iso_sprite");
  const picture art = noise(97, 71, 1);
  project.add_image("art", art);
  // On the corner of cell (1, -1): one diamond right of the origin.
  project.add_sprite("Art", "art", art, kCell, -kCell);
  for (const auto& [x, y] : kCameras) {
    const auto r = project.render(GetParam(), x, y, std::to_string(static_cast<int>(x)));
    if (!r.available)
      GTEST_SKIP() << r.why;
    const auto [ox, oy] = origin_on_screen(x, y);
    EXPECT_EQ(differing(r.img, art, ox + kDiamond, oy, [](int, int) { return false; }), 0) << x << ", " << y;
  }
}

TEST_P(IsometricPixels, BuildingsEqualTheirSource) {
  pixel_project project("iso_buildings");
  // As wide as its box, without a pivot: on the middle of the box.
  picture house = noise(128, 100, 2);
  project.add_image("house", house, false);
  picture factory = noise(171, 190, 3);
  factory.pivot_x = 103;
  factory.pivot_y = 180; // leaves its box on every side
  project.add_image("factory", factory);
  const picture shed = noise(64, 77, 4);
  project.add_image("shed", shed, false);
  project.set_buildings(R"([{"name": "house", "box": [2, 2, 1]}, {"name": "factory", "box": [3, 2, 2]},
      {"name": "shed", "box": [1, 1, 1]}])");
  project.add_map({{"factory", 0, -1, 0}, {"house", -2, -1, 0}, {"shed", 1, 0, 2}});
  for (const auto& [x, y] : kCameras) {
    const auto r = project.render(GetParam(), x, y, std::to_string(static_cast<int>(x)));
    if (!r.available)
      GTEST_SKIP() << r.why;
    const auto [ox, oy] = origin_on_screen(x, y);
    canvas want;
    const std::pair<const picture*, std::pair<int, int>> painted[] = {
        {&house, corner(0, 1)}, {&factory, corner(3, 1)}, {&shed, corner(2, 1, 2)}};
    for (const auto& [art, at] : painted)
      want.paint(*art, ox + at.first, oy + at.second);
    EXPECT_EQ(want.differing(r.img), 0) << x << ", " << y;
  }
}

TEST_P(IsometricPixels, PropsStandRightAroundABuilding) {
  pixel_project project("iso_props");
  const picture factory = noise(160, 160, 5);
  project.add_image("factory", factory, false);
  project.set_buildings(R"([{"name": "factory", "box": [3, 2, 2]}])");
  project.add_map({{"factory", 0, -1, 0}});
  // Along both near walls, and behind the far ones.
  const std::pair<float, float> in_front[] = {{0.5f, 1.25f}, {1.5f, 1.25f}, {2.5f, 1.25f}, {3.25f, 0.5f}, {3.25f, -0.5f}};
  const std::pair<float, float> behind[] = {
      {-0.25f, 0.5f}, {-0.25f, -0.5f}, {0.5f, -1.25f}, {1.5f, -1.25f}, {2.5f, -1.25f}};
  std::vector<std::pair<const picture*, std::pair<int, int>>> painted;
  std::vector<picture> props;
  props.reserve(std::size(in_front) + std::size(behind));
  const auto add = [&](std::pair<float, float> at) {
    const std::string name = "prop" + std::to_string(props.size());
    props.push_back(noise(14, 40, 10 + static_cast<unsigned>(props.size())));
    project.add_image(name, props.back());
    project.add_sprite(name, name, props.back(), at.first * kCell, at.second * kCell);
    painted.push_back({&props.back(), {static_cast<int>((at.first - at.second) * kDiamond / 2),
        static_cast<int>((at.first + at.second) * kDiamond / 4)}});
  };
  for (const auto& at : behind)
    add(at);
  picture centred = factory; // its pivot, found on the middle of its box
  centred.pivot_x = 96;
  painted.push_back({&centred, corner(3, 1)});
  for (const auto& at : in_front)
    add(at);
  const auto r = project.render(GetParam(), 0.0f, 0.0f, "props");
  if (!r.available)
    GTEST_SKIP() << r.why;
  const auto [ox, oy] = origin_on_screen(0.0f, 0.0f);
  canvas want;
  for (const auto& [art, at] : painted)
    want.paint(*art, ox + at.first, oy + at.second);
  EXPECT_EQ(want.differing(r.img), 0);
}

namespace {

/// (@p x, @p y) as a view sees it that looks @p heading quarter turns to the
/// right of North: x to the right, y to the viewer.
template <typename T>
std::pair<T, T> turned(int heading, T x, T y) {
  for (int i = 0; i < heading; ++i)
    std::tie(x, y) = std::pair{y, -x};
  return {x, y};
}

constexpr const char* kHeadings[] = {"North", "East", "South", "West"};

} // namespace

// ── Every view ───────────────────────────────────────────────────────────────

TEST_P(IsometricPixels, EveryTurnShowsItsOwnPicture) {
  // One 3 x 2 building with eight pictures, its front to each side, in each
  // view; both pitches share the tileset.
  pixel_project project("iso_turns");
  std::map<std::string, picture> art;
  unsigned seed = 50;
  for (const char* direction : {"down-left", "down-right", "up-right", "up-left"})
    art[direction] = noise(160, 130, ++seed);
  for (const char* direction : {"down", "up"})
    art[direction] = noise(96, 120, ++seed);
  for (const char* direction : {"left", "right"})
    art[direction] = noise(64, 150, ++seed);
  for (const auto& [direction, image] : art)
    project.add_image("house-" + direction, image, false);
  project.set_buildings(R"([{"name": "house", "box": [3, 2, 1]}])");
  const std::array<std::array<int, 2>, 4> at{{{-5, -4}, {1, -4}, {-4, 1}, {1, 1}}};
  std::vector<pixel_project::placed> placed;
  for (int turns = 0; turns < 4; ++turns)
    placed.push_back({"house", at[turns][0], at[turns][1], 0, 10 + turns});
  project.add_map(placed);

  for (const bool isometric : {true, false}) {
    if (!isometric) {
      project.pitch_ = "Top";
      project.cells_ = R"("cell_size": 32.0)";
    }
    for (int heading = 0; heading < 4; ++heading) {
      SCOPED_TRACE(std::string{isometric ? "Isometric " : "Top "} + kHeadings[heading]);
      const auto r = project.render(GetParam(), 0.0f, 0.0f, (isometric ? "i" : "t") + std::to_string(heading),
          kHeadings[heading]);
      if (!r.available)
        GTEST_SKIP() << r.why;
      // Farthest first, as they are drawn.
      std::map<std::pair<int, int>, std::pair<const picture*, std::pair<int, int>>> order;
      for (int turns = 0; turns < 4; ++turns) {
        const auto [ax, ay] = at[turns];
        const auto a = turned(heading, ax, ay);
        const auto b = turned(heading, ax + (turns % 2 ? 2 : 3), ay + (turns % 2 ? 3 : 2));
        const int left = std::min(a.first, b.first), right = std::max(a.first, b.first);
        const int near = std::max(a.second, b.second);
        // South, west, north, east as (x, y).
        constexpr std::pair<int, int> kSides[] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
        const auto [fx, fy] = turned(heading, kSides[turns].first, kSides[turns].second);
        std::string direction;
        std::pair<int, int> foot;
        if (isometric) {
          direction = std::string{fx + fy > 0 ? "down" : "up"} + (fx - fy > 0 ? "-right" : "-left");
          foot = corner(right, near);
          // The picture is centred on the box, whose near corner is not.
          foot.first -= (right - left - std::abs(b.second - a.second)) * kDiamond / 4;
        } else {
          direction = fy > 0 ? "down" : fy < 0 ? "up" : fx > 0 ? "right" : "left";
          foot = {(left + right) * 16, near * 32};
        }
        ASSERT_TRUE(art.contains(direction)) << direction;
        order[{near, left}] = {&art[direction], foot};
      }
      canvas want;
      for (const auto& [key, item] : order)
        want.paint(*item.first, kWidth / 2 + item.second.first, kHeight / 2 + item.second.second);
      EXPECT_EQ(want.differing(r.img), 0);
    }
  }
}

// ── Diamond ground (section 3.7) ─────────────────────────────────────────────

namespace {

/// How far pixel (@p x, @p y) lies inside the diamond of a tile's picture.
float inside(int x, int y) {
  const float half = kDiamond * 0.5f;
  return (half - std::abs(x + 0.5f - half) - 2.0f * std::abs(y + 0.5f - half * 0.5f)) / std::sqrt(5.0f);
}

/// @p p without the pixels less than @p margin inside its diamond.
picture cut(picture p, float margin) {
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < p.w; ++x)
      if (inside(x, y) < margin)
        p.px(x, y)[3] = 0;
  return p;
}

} // namespace

TEST_P(IsometricPixels, DiamondTilesEqualTheirSourceWithoutHoles) {
  pixel_project project("iso_diamonds");
  // Drawn a pixel short of the edge, as a hand-made diamond may be.
  const picture grass = noise(kDiamond, kDiamond / 2, 60), stone = noise(kDiamond, kDiamond / 2, 61);
  project.add_image("grass", cut(grass, 1.0f), false);
  project.add_image("stone", cut(stone, 1.0f), false);
  project.atlas_ = R"(, "diamonds": ["grass", "sto*"])";
  project.set_buildings("[]", R"(, "loose": ["grass", "stone"])");
  std::vector<pixel_project::placed> floor;
  constexpr int kField = 12;
  for (int y = -kField; y <= kField; ++y)
    for (int x = -kField; x <= kField; ++x)
      floor.push_back({(x + y) % 2 ? "grass" : "stone", x, y, 0, 0});
  project.add_map(floor);
  for (const auto& [x, y] : kCameras) {
    SCOPED_TRACE(std::to_string(x));
    const auto r = project.render(GetParam(), x, y, std::to_string(static_cast<int>(x)));
    if (!r.available)
      GTEST_SKIP() << r.why;
    const auto [ox, oy] = origin_on_screen(x, y);
    canvas want;
    for (const auto& tile : floor) {
      picture art = cut(tile.name == "grass" ? grass : stone, 2.0f);
      art.pivot_y = 0; // the top corner is the cell's north-west
      const auto [cx, cy] = corner(tile.x, tile.y);
      want.paint(art, ox + cx, oy + cy);
    }
    EXPECT_EQ(want.differing(r.img), 0);
    int holes = 0;
    for (int py = 1; py < kHeight - 1; ++py)
      for (int px = 1; px < kWidth - 1; ++px) {
        const auto* got = r.img.px(px, py);
        holes += got[0] < 30 && got[1] < 30 && got[2] < 30;
      }
    EXPECT_EQ(holes, 0);
  }
}

TEST_P(IsometricPixels, DiamondTilesTurnWithTheGroundOnEveryLevel) {
  pixel_project project("iso_diamond_turns");
  // Red at the north-west corner, green north-east, blue south-east, white south-west.
  const std::array<std::array<uint8_t, 3>, 4> colors{{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}}};
  picture tile = noise(kDiamond, kDiamond / 2, 1);
  for (int y = 0; y < tile.h; ++y)
    for (int x = 0; x < tile.w; ++x) {
      const int dx = x - kDiamond / 2, dy = 2 * (y - kDiamond / 4);
      const int side = std::abs(dx) > std::abs(dy) ? (dx > 0 ? 1 : 3) : (dy > 0 ? 2 : 0);
      std::copy(colors[side].begin(), colors[side].end(), tile.px(x, y));
    }
  project.add_image("marks", cut(tile, 0.0f), false);
  project.atlas_ = R"(, "diamonds": ["marks"])";
  project.set_buildings("[]", R"(, "loose": ["marks"])");
  project.add_map({{"marks", 0, 0, 0, 0}, {"marks", -3, 1, 1, 0}});
  for (int heading = 0; heading < 4; ++heading) {
    SCOPED_TRACE(kHeadings[heading]);
    const auto r = project.render(GetParam(), 0.0f, 0.0f, std::to_string(heading), kHeadings[heading]);
    if (!r.available)
      GTEST_SKIP() << r.why;
    for (const auto& [cx, cy, level] : {std::array{0, 0, 0}, std::array{-3, 1, 1}}) {
      constexpr std::pair<float, float> kCorners[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
      for (size_t i = 0; i < 4; ++i) {
        // Most of the way from the middle to the corner.
        const auto [x, y] = turned(heading, static_cast<float>(cx) + 0.5f + (kCorners[i].first - 0.5f) * 0.7f,
            static_cast<float>(cy) + 0.5f + (kCorners[i].second - 0.5f) * 0.7f);
        const int sx = kWidth / 2 + static_cast<int>(std::lround((x - y) * kDiamond / 2));
        const int sy = kHeight / 2 +
            static_cast<int>(std::lround((x + y) * kDiamond / 4 - static_cast<float>(level) * kCell));
        for (size_t c = 0; c < 3; ++c)
          EXPECT_NEAR(r.img.px(sx, sy)[c], colors[i][c], 2) << "corner " << i << " level " << level;
      }
    }
  }
}

INSTANTIATE_TEST_SUITE_P(Backends, IsometricPixels, ::testing::Values("sdl3_gl", "sdl3_gpu"),
    [](const auto& info) { return std::string(info.param); });
