// MIT License © 2026 Binary Dice Games
/// @file test_cull_volumes_render.cpp
/// @brief Cull volumes in the deferred pipeline: what a game view draws,
///        shadows and picks (spec/67_cull_volumes/DESIGN.md section 4),
///        checked through mock_deferred_renderer.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/cull_volume_component.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

using genie::face_ref;
using genie::tile_coord;
using genie::tile_face;
using genie::vec3;

namespace {

constexpr float kCell = 16.0f;

/// What the atlas's images stand for, left to right.
enum image : int { kFloor, kWall, kRoof, kThing };

class CullVolumeRenderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(-10.0f, -10.0f);
    host_.start();
    gs_ = host_.ctx;

    write("textures/t.atlas", test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1}, "images": [
        {"name": "floor", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
        {"name": "wall", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16},
        {"name": "roof", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16},
        {"name": "thing", "page": 0, "x": 48, "y": 0, "w": 16, "h": 16}]})"));
    write("tilesets/t.tileset", test::baked_tileset(R"({"atlas": "textures/t.atlas",
        "grid": {"tile_size": [16, 16]}, "next_tile_id": 5, "tiles": [{"id": 1, "image": "floor"},
        {"id": 2, "image": "wall"}, {"id": 3, "image": "roof"}, {"id": 4, "image": "thing"}]})"));
    wait_loaded("textures/t.atlas", "AtlasAsset"_key);
    wait_loaded("tilesets/t.tileset", "TilesetAsset"_key);

    scene_ = gs_->scene_manager->create("Cull"_key);
    (*scene_)["cell_size"_key] = kCell;
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*layer_)["sort_mode"_key] = "YSort"_key;
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    gs_->scene_manager->set_active("Cull"_key);
    // Zoom 1 on the 200 px viewport.
    camera_ = attach<genie::camera_component>(*add({40.0f, 24.0f, 0.0f}), "CameraComponent");
    (*camera_)["orthographic_size"_key] = 100.0f;
  }

  void TearDown() override {
    scene_.reset();
    host_.stop();
    ImGui::DestroyContext(imgui_);
  }

  void write(const std::string& rel, const std::string& text) {
    const auto full = gs_->resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary | std::ios::trunc) << text;
  }

  void wait_loaded(const std::string& path, bison::key_t klass) {
    auto a = gs_->asset_manager->load(path, klass);
    for (int i = 0; i < 1000 && a->state() == "loading"_key; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_EQ(a->state(), "loaded"_key) << path;
  }

  std::shared_ptr<genie::object> add(vec3 at) {
    const std::string name = "O" + std::to_string(count_++);
    auto obj = genie::object::create(name);
    attach<genie::pose_component>(*obj, "PoseComponent")->set_position(at.x, at.y, at.z);
    layer_->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  }

  template <class T>
  static std::shared_ptr<T> attach(genie::object& obj, const char* klass) {
    auto c = dynamic::instantiate<T>("genie"_key, bison::key_t{klass});
    obj.set_component(bison::key_t{klass}, dynamic_ptr{std::static_pointer_cast<dynamic>(c)});
    return c;
  }

  std::shared_ptr<genie::object> add_sprite(vec3 at) {
    auto obj = add(at);
    auto sprite = attach<genie::sprite_component>(*obj, "SpriteComponent");
    (*sprite)["width"_key] = 16.0f;
    (*sprite)["height"_key] = 16.0f;
    (*sprite)["pivot"_key] = std::vector<float>{0.5f, 1.0f};
    sprite->set_image("textures/t.atlas#thing");
    layer_->mark_dirty(*obj);
    return obj;
  }

  /// A box from @p lo to @p hi, in cells.
  std::shared_ptr<genie::cull_volume_component> add_volume(vec3 lo, vec3 hi, const char* mode = "Exclude") {
    const vec3 size = (hi - lo) * kCell;
    auto v = attach<genie::cull_volume_component>(
        *add({(lo.x + hi.x) * 0.5f * kCell, (lo.y + hi.y) * 0.5f * kCell, lo.z * kCell}), "CullVolumeComponent");
    (*v)["size"_key] = std::vector<float>{size.x, size.y, size.z};
    (*v)["mode"_key] = bison::key_t{mode};
    return v;
  }

  static void set_weight(genie::cull_volume_component& v, float weight) {
    v.fade().seen = true;
    v.fade().weight = weight;
  }

  /// A house over cells (0, 0)..(4, 2) in one map: ground from (-2, -2) to
  /// (6, 4), a south wall three storeys high along rows -1 (the room's back
  /// wall, whose cells' floor is the ground outside) and 2 (its front), and a
  /// roof on level 3.
  std::shared_ptr<genie::tilemap_component> add_house() {
    auto map = attach<genie::tilemap_component>(*add({}), "TilemapComponent");
    map->set_tileset("tilesets/t.tileset");
    const auto paint = [&](int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t id, face_ref at) {
      std::vector<tile_coord> cells;
      for (int32_t y = y0; y <= y1; ++y)
        for (int32_t x = x0; x <= x1; ++x)
          cells.push_back({x, y});
      map->set_tiles(cells, std::vector<int32_t>(cells.size(), id), std::nullopt, at);
    };
    paint(-2, -2, 6, 4, 1, {});
    for (int32_t level = 0; level < 3; ++level) {
      paint(0, -1, 4, -1, 2, {tile_face::south, level});
      paint(0, 2, 4, 2, 2, {tile_face::south, level});
    }
    paint(0, 0, 4, 2, 3, {tile_face::floor, 3});
    return map;
  }

  std::vector<test::captured_quad> render(bool game_view = true) {
    auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp)["width"_key] = int32_t{200};
    (*vp)["height"_key] = int32_t{200};
    (*vp)["scene"_key] = std::string{"Cull"};
    (*vp)["game_view"_key] = game_view;
    renderer_ = std::make_unique<test::mock_deferred_renderer>();
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(*renderer_, *vp, *gs_);
    ImGui::End();
    ImGui::EndFrame();
    return test::geometry_quads(*renderer_, 200.0f, 200.0f);
  }

  static int image_of(const test::captured_quad& q) {
    return static_cast<int>(std::lround(std::min(q.uv1.x, q.uv3.x) * 4.0f));
  }

  /// How many quads show each image.
  static std::array<int, 4> tally(const std::vector<test::captured_quad>& quads) {
    std::array<int, 4> n{};
    for (const auto& q : quads)
      ++n.at(static_cast<size_t>(image_of(q)));
    return n;
  }

  /// Alphas of the quads showing @p image, which must all be equal.
  static float alpha_of(const std::vector<test::captured_quad>& quads, int image) {
    std::optional<float> a;
    for (const auto& q : quads) {
      if (image_of(q) != image)
        continue;
      if (a)
        EXPECT_FLOAT_EQ(q.v0.a, *a);
      a = q.v0.a;
    }
    return a.value_or(-1.0f);
  }

  ImGuiContext* imgui_ = nullptr;
  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
  std::shared_ptr<genie::camera_component> camera_;
  std::unique_ptr<test::mock_deferred_renderer> renderer_;
  int count_ = 0;
};

using quads_t = std::vector<test::captured_quad>;

bool same_quad(const test::captured_quad& a, const test::captured_quad& b) {
  return std::memcmp(&a, &b, sizeof(a)) == 0;
}

/// Whether two quads share more than an edge on the screen (separating axes).
bool overlap(const test::captured_quad& a, const test::captured_quad& b) {
  const std::array<ImVec2, 4> pa{a.p1, a.p2, a.p3, a.p4}, pb{b.p1, b.p2, b.p3, b.p4};
  for (const auto& ring : {pa, pb}) {
    for (size_t i = 0; i < 4; ++i) {
      const ImVec2 from = ring[i], to = ring[(i + 1) % 4];
      const float nx = to.y - from.y, ny = from.x - to.x, length = std::hypot(nx, ny);
      if (length < 1e-3f)
        continue;
      const auto span = [&](const std::array<ImVec2, 4>& points) {
        std::array<float, 2> out{1e9f, -1e9f};
        for (const ImVec2& p : points) {
          const float d = (p.x * nx + p.y * ny) / length;
          out = {std::min(out[0], d), std::max(out[1], d)};
        }
        return out;
      };
      const auto sa = span(pa), sb = span(pb);
      if (sa[1] <= sb[0] + 0.05f || sb[1] <= sa[0] + 0.05f)
        return false;
    }
  }
  return true;
}

} // namespace

// ── Objects ──

TEST_F(CullVolumeRenderTest, AnUnaffectedFrameHasTheSameDraws) {
  add_house();
  add_sprite({20.0f, 30.0f, 0.0f});
  render();
  const auto uploads = renderer_->uploads;
  const size_t batches = renderer_->batches.size();
  auto off = add_volume({0, 0, 0}, {5, 3, 5});
  (*off)["enabled"_key] = false;
  render();
  EXPECT_EQ(renderer_->uploads, uploads);
  EXPECT_EQ(renderer_->batches.size(), batches);
  add_volume({100, 100, 0}, {101, 101, 1}); // in effect, far off
  render();
  EXPECT_EQ(renderer_->uploads, uploads);
  EXPECT_EQ(renderer_->batches.size(), batches);
}

TEST_F(CullVolumeRenderTest, SpritesAreHiddenShownAndHalfFaded) {
  add_sprite({20.0f, 30.0f, 0.0f});
  add_sprite({60.0f, 30.0f, 0.0f});
  ASSERT_EQ(render().size(), 2u);
  auto v = add_volume({0, 0, 0}, {2.5f, 5, 2});
  auto quads = render();
  ASSERT_EQ(quads.size(), 1u);
  EXPECT_NEAR(quads[0].center.x, 120.0f, 0.1f); // the one at x = 60
  set_weight(*v, 0.5f);
  quads = render();
  ASSERT_EQ(quads.size(), 2u);
  std::sort(quads.begin(), quads.end(), [](auto& a, auto& b) { return a.center.x < b.center.x; });
  EXPECT_NEAR(quads[0].v0.a, 0.5f, 0.01f);
  EXPECT_FLOAT_EQ(quads[1].v0.a, 1.0f);
  // The editor's Scene view shows everything.
  EXPECT_FLOAT_EQ(alpha_of(render(false), kThing), 1.0f);
}

TEST_F(CullVolumeRenderTest, ThePreviewHidesInSceneViewsWithoutFades) {
  add_house();
  auto v = add_volume({0, 0, 3}, {5, 3, 5});
  set_weight(*v, 0.25f);
  EXPECT_EQ(tally(render(false))[kRoof], 15);
  gs_->editor_manager->set_cull_preview(true);
  EXPECT_EQ(tally(render(false))[kRoof], 0);
  EXPECT_EQ(tally(render())[kRoof], 15); // the game's own view still fades
}

TEST_F(CullVolumeRenderTest, TextParticlesAndTileSpritesFollowTheirObject) {
  std::filesystem::create_directories(gs_->resource_dir / "fonts");
  std::filesystem::copy_file(GENIE_TEST_FONT, gs_->resource_dir / "fonts/test.ttf",
      std::filesystem::copy_options::overwrite_existing);
  wait_loaded("fonts/test.ttf", "FontAsset"_key);
  auto words = attach<genie::text_component>(*add({20.0f, 20.0f, 0.0f}), "TextComponent");
  (*words)["width"_key] = 40.0f;
  (*words)["height"_key] = 20.0f;
  (*words)["text"_key] = std::string{"Hi"};
  words->set_font_name("fonts/test.ttf");

  auto emitter = attach<genie::particle_emitter_component>(*add({20.0f, 20.0f, 0.0f}), "ParticleEmitterComponent");
  (*emitter)["image"_key] = std::string{"textures/t.atlas#thing"};
  (*emitter)["spawn_rate"_key] = 1e4f;
  (*emitter)["max_particles"_key] = int32_t{5};
  (*emitter)["life"_key] = std::vector<float>{1e6f, 1e6f};
  (*emitter)["initial_speed"_key] = std::vector<float>{0.0f, 0.0f};
  for (int i = 0; i < 3; ++i)
    gs_->particle_manager->debug_step(*scene_, 0.016f);

  auto card = attach<genie::tile_sprite_component>(*add({20.0f, 20.0f, 0.0f}), "TileSpriteComponent");
  card->set_tileset("tilesets/t.tileset");
  card->set_tiles({{0, 0}, {3, 0}, {0, 1}}, {2, 2, 2}); // reaches out of the box

  auto count = [&](const quads_t& quads) {
    int glyphs = renderer_->text_vertex_count() / 4, particles = 0, tiles = 0;
    for (const auto& q : quads) {
      particles += image_of(q) == kThing;
      tiles += image_of(q) == kWall;
    }
    return std::array<int, 3>{glyphs, particles, tiles};
  };
  render();
  const auto shown = count(render());
  EXPECT_EQ(shown[0], 2);
  EXPECT_GE(shown[1], 5);
  EXPECT_GE(shown[2], 3);
  auto v = add_volume({1, 1, 0}, {2, 2, 1});
  EXPECT_TRUE(render().empty());
  set_weight(*v, 0.5f);
  const auto quads = render();
  EXPECT_EQ(count(quads), shown);
  for (const auto& q : quads)
    EXPECT_LT(q.v0.a, 0.6f);
}

TEST_F(CullVolumeRenderTest, FadesMultiplyWithSight) {
  auto obj = add_sprite({20.0f, 30.0f, 0.0f});
  auto target = attach<genie::sight_target_component>(*obj, "SightTargetComponent");
  (*target)["hide_when_unseen"_key] = true;
  target->state().evaluated = true;
  target->state().alpha = 0.5f;
  set_weight(*add_volume({0, 0, 0}, {5, 5, 2}), 0.5f);
  EXPECT_NEAR(alpha_of(render(), kThing), 0.25f, 0.01f);
}

TEST_F(CullVolumeRenderTest, TargetsAnswerTogetherOrNotAtAll) {
  auto body = add_sprite({20.0f, 30.0f, 0.0f});
  auto head = genie::object::create("Head");
  attach<genie::pose_component>(*head, "PoseComponent")->set_position(0.0f, -40.0f);
  auto sprite = attach<genie::sprite_component>(*head, "SpriteComponent");
  sprite->set_image("textures/t.atlas#thing");
  body->add_child("Head"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(head)});
  layer_->mark_dirty(*body);
  ASSERT_EQ(render().size(), 2u);
  add_volume({0, 0, 0}, {5, 5, 2}, "Include"); // holds the body only
  EXPECT_EQ(render().size(), 1u);
  auto target = attach<genie::cull_target_component>(*body, "CullTargetComponent");
  EXPECT_EQ(render().size(), 2u);
  add_volume({0, 0, 0}, {5, 5, 2});
  EXPECT_EQ(render().size(), 0u);
  (*target)["response"_key] = "Ignore"_key;
  EXPECT_EQ(render().size(), 2u);
}

// ── Tilemaps ──

TEST_F(CullVolumeRenderTest, TheRoofGoesAndTheRoomsStayInEveryView) {
  add_house();
  add_sprite({40.0f, 30.0f, 0.0f});  // in the room
  add_sprite({40.0f, 30.0f, 48.0f}); // on the roof
  auto v = add_volume({0, 0, 3}, {5, 3, 5});
  for (const char* sort : {"YSort", "Index"}) {
    (*layer_)["sort_mode"_key] = bison::key_t{sort};
    for (const char* pitch : {"Top", "Isometric", "Side"}) {
      for (const char* direction : {"North", "East", "South", "West"}) {
        SCOPED_TRACE(std::string{sort} + " " + pitch + " " + direction);
        (*camera_)["view_pitch"_key] = bison::key_t{pitch};
        (*camera_)["view_direction"_key] = bison::key_t{direction};
        (*v)["enabled"_key] = false;
        const quads_t before = render();
        const auto all = tally(before);
        (*v)["enabled"_key] = true;
        const quads_t after = render();
        auto expected = all;
        expected[kRoof] = 0;
        expected[kThing] = all[kThing] - 1;
        EXPECT_EQ(tally(after), expected);
        if (std::string{pitch} == "Top") {
          EXPECT_EQ(all[kRoof], 15);
          EXPECT_EQ(all[kThing], 2);
        }
        // What is left is drawn over the same things as before. (Faces apart
        // on the screen may change places: the isometric order is free there.)
        std::vector<size_t> was;
        for (const auto& q : after) {
          const auto it = std::find_if(before.begin(), before.end(), [&](const auto& b) { return same_quad(b, q); });
          ASSERT_NE(it, before.end());
          was.push_back(static_cast<size_t>(it - before.begin()));
        }
        for (size_t i = 0; i < after.size(); ++i)
          for (size_t j = i + 1; j < after.size(); ++j)
            EXPECT_FALSE(was[i] > was[j] && overlap(after[i], after[j])) << i << " and " << j;
      }
    }
  }
}

TEST_F(CullVolumeRenderTest, TwoIncludesShowEveryWallButNoGroundOutside) {
  add_house();
  add_volume({0, 0, 0}, {5, 3, 3}, "Include");        // the room
  add_volume({0, -1, 0.25f}, {5, 3, 3}, "Include");   // with its walls
  const auto n = tally(render());
  EXPECT_EQ(n[kFloor], 15);
  EXPECT_EQ(n[kWall], 30);
  EXPECT_EQ(n[kRoof], 0);
}

TEST_F(CullVolumeRenderTest, FadingFacesAreTranslucentInOneRun) {
  add_house();
  render();
  const size_t batches = renderer_->batches.size();
  auto v = add_volume({0, 0, 3}, {3, 3, 5}); // part of the roof
  set_weight(*v, 0.25f);
  const quads_t quads = render();
  EXPECT_EQ(renderer_->batches.size(), batches);
  std::map<int, int> roof;
  for (const auto& q : quads) {
    if (image_of(q) == kRoof)
      ++roof[static_cast<int>(std::lround(q.v0.a * 4.0f))];
    else
      EXPECT_FLOAT_EQ(q.v0.a, 1.0f);
  }
  EXPECT_EQ(roof, (std::map<int, int>{{3, 9}, {4, 6}}));
}

TEST_F(CullVolumeRenderTest, ATargetTakesAMapAsOne) {
  auto map = add_house();
  auto v = add_volume({0, 0, 3}, {5, 3, 5});
  auto target = attach<genie::cull_target_component>(*map->owner(), "CullTargetComponent");
  (*target)["response"_key] = "Ignore"_key;
  EXPECT_EQ(tally(render())[kRoof], 15);
  (*target)["response"_key] = "Together"_key;
  EXPECT_EQ(tally(render())[kRoof], 15); // its object stands on the floor
  add_volume({-1, -1, 0}, {1, 1, 1});
  EXPECT_TRUE(render().empty());
}

// ── Shadows ──

namespace {

struct shadow_vertex {
  float x, y, w, cu, cv, lx, ly, rect[4], color[4];
  uint32_t slots;
};

struct shadow_tally {
  int ground = 0, erase = 0;
  float ground_strength = 0.0f; ///< The largest vertex strength of a stamp.
  float erase_strength = 0.0f;
};

shadow_tally shadows_of(const test::mock_deferred_renderer& r) {
  shadow_tally out;
  for (const auto& d : r.draws) {
    const genie::gpu_pipeline_desc* desc = d.pass_index == 1 ? r.pipeline_desc(d.pipeline) : nullptr;
    if (!desc || desc->vertex_stride != sizeof(shadow_vertex))
      continue;
    const bool erase = desc->blend_mode == genie::gpu_blend_mode::Erase;
    if (r.stamps_receivers(*desc))
      continue;
    std::vector<shadow_vertex> v(static_cast<size_t>(d.vertex_count));
    std::memcpy(v.data(), d.vertex_bytes.data(), v.size() * sizeof(shadow_vertex));
    (erase ? out.erase : out.ground) += static_cast<int>(v.size() / 4);
    for (const shadow_vertex& p : v) {
      float& strength = erase ? out.erase_strength : out.ground_strength;
      strength = std::max({strength, p.color[0], p.color[1], p.color[2], p.color[3]});
    }
  }
  return out;
}

} // namespace

TEST_F(CullVolumeRenderTest, HiddenThingsCastAndHideNoShadowAndFadingOnesFade) {
  auto sun = attach<genie::light_component>(*add({20.0f, 0.0f, 0.0f}), "LightComponent");
  (*sun)["range"_key] = 500.0f;
  (*sun)["cast_shadows"_key] = true;
  (*sun)["floor_pivot"_key] = std::vector<float>{0.0f, 20.0f};
  auto caster = add_sprite({20.0f, 50.0f, 0.0f});
  (*caster->component_as<genie::sprite_component>())["cast_shadows"_key] = true;
  render();
  const shadow_tally full = shadows_of(*renderer_);
  ASSERT_GT(full.ground, 0);
  ASSERT_GT(full.erase, 0);
  EXPECT_FLOAT_EQ(full.erase_strength, 1.0f);

  auto v = add_volume({0, 2, 0}, {3, 5, 2});
  set_weight(*v, 0.5f);
  render();
  const shadow_tally half = shadows_of(*renderer_);
  EXPECT_EQ(half.ground, full.ground);
  EXPECT_NEAR(half.ground_strength, full.ground_strength * 0.5f, 0.01f);
  EXPECT_NEAR(half.erase_strength, 0.5f, 0.01f);

  set_weight(*v, 1.0f);
  render();
  EXPECT_EQ(shadows_of(*renderer_).ground, 0);
  EXPECT_EQ(shadows_of(*renderer_).erase, 0);

  // A sight fade carries over to the shadow too.
  set_weight(*v, 0.0f);
  auto target = attach<genie::sight_target_component>(*caster, "SightTargetComponent");
  (*target)["hide_when_unseen"_key] = true;
  target->state().evaluated = true;
  target->state().alpha = 0.25f;
  render();
  EXPECT_NEAR(shadows_of(*renderer_).ground_strength, full.ground_strength * 0.25f, 0.01f);
}

TEST_F(CullVolumeRenderTest, HiddenWallsCastNoShadow) {
  auto map = add_house();
  (*map)["cast_shadows"_key] = true;
  auto sun = attach<genie::light_component>(*add({40.0f, -60.0f, 0.0f}), "LightComponent");
  (*sun)["range"_key] = 500.0f;
  (*sun)["cast_shadows"_key] = true;
  (*sun)["floor_pivot"_key] = std::vector<float>{0.0f, 80.0f};
  render();
  const shadow_tally full = shadows_of(*renderer_);
  ASSERT_GT(full.ground, 0);
  add_volume({0, -1, 0.25f}, {5, 0, 3}); // the back wall
  render();
  const shadow_tally part = shadows_of(*renderer_);
  EXPECT_GT(part.ground, 0);
  EXPECT_LT(part.ground, full.ground);
  add_volume({0, 0, 0.25f}, {5, 3, 3}); // and the front one
  render();
  EXPECT_EQ(shadows_of(*renderer_).ground, 0);
}

// ── Picking ──

TEST_F(CullVolumeRenderTest, PickingPassesThroughWhatIsHidden) {
  auto map = add_house();
  auto inside = add_sprite({40.0f, 24.0f, 0.0f});
  // Over the roof tiles, which are drawn three levels up.
  genie::view_2d view{{40.0f, 24.0f}, 1.0f, {200.0f, 200.0f}, {0.0f, 0.0f}};
  view.level_height = kCell;
  const genie::vec2 at{100.0f, 92.0f}; // the sprite's middle
  const auto pick = [&] {
    const genie::cull_volume_set volumes = genie::gather_cull_volumes(*scene_);
    return genie::viewport::find_object_at_point(*gs_, *scene_, view, at, {}, nullptr, nullptr, nullptr, &volumes);
  };
  genie::object* covered = genie::viewport::find_object_at_point(*gs_, *scene_, view, at);
  EXPECT_EQ(pick(), covered);
  ASSERT_EQ(covered, map->owner());
  // Without the front wall and the roof, the room's sprite.
  auto front = add_volume({0, 2, 0.25f}, {5, 3, 5});
  add_volume({0, 0, 3}, {5, 3, 5});
  EXPECT_EQ(pick(), inside.get());
  // Without the sprite, the floor.
  add_volume({2, 1, 0.25f}, {3, 2, 1});
  EXPECT_EQ(pick(), map->owner());
  (*front)["enabled"_key] = true;
  add_volume({-2, -2, 0}, {7, 5, 0.25f});
  add_volume({0, -1, 0.25f}, {5, 0, 3});
  EXPECT_EQ(pick(), nullptr);
}

// ── The frame's order ──

TEST_F(CullVolumeRenderTest, AVolumeSwitchedInTheLateTickFadesInTheSameFrame) {
  write("scripts/switch.py", R"(
from genie import Behaviour
class Switch(Behaviour):
    def on_late_tick(self, dt):
        self.object.cull_volume.set_enabled(False, 0)
)");
  auto v = add_volume({0, 0, 0}, {5, 5, 2});
  test::mock_deferred_renderer renderer;
  genie::update_session(renderer, *gs_);
  EXPECT_FLOAT_EQ(v->weight(), 1.0f);
  genie::object* owner = nullptr;
  layer_->for_each_component<genie::cull_volume_component>(
      "CullVolumeComponent"_key, [&](genie::object& o, genie::cull_volume_component&) { owner = &o; });
  attach<genie::script_component>(*owner, "ScriptComponent")->add_slot("scripts/switch.py");
  scene_->reindex_objects();
  // The script's asset decodes on a worker; whatever frame it first runs in
  // is the frame the volume goes.
  for (int i = 0; i < 400 && v->enabled(); ++i) {
    genie::update_session(renderer, *gs_);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(v->enabled());
  EXPECT_FLOAT_EQ(v->weight(), 0.0f);
}
