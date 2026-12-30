// MIT License © 2026 Binary Dice Games
/// @file test_directional_sprites.cpp
/// @brief Direction sets shown per view (spec/64_directional_sprites),
///        checked through mock_deferred_renderer.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/math/direction_set.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/imgui/viewport_common.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

using genie::facing;
using genie::view_heading;
using genie::view_pitch;

namespace {

constexpr float kPage = 128.0f;

/// "tree-*" and animation "hero_walk-*" with every direction, slot by slot
/// from the left; "car" 32x16 from the side and 16x32 from the front; "cart"
/// drawn to the right only, its pivot off the middle.
std::string manifest() {
  std::string images;
  const auto add = [&](const std::string& name, int x, int y, int w, int h, const std::string& more = "") {
    images += (images.empty() ? "" : ",") + ("{\"name\": \"" + name + "\", \"page\": 0, \"x\": " + std::to_string(x)) +
        ", \"y\": " + std::to_string(y) + ", \"w\": " + std::to_string(w) + ", \"h\": " + std::to_string(h) + more + "}";
  };
  for (int slot = 0; slot < genie::kDirectionSlots; ++slot) {
    const std::string direction{genie::kDirectionNames[static_cast<size_t>(slot)]};
    add("tree-" + direction, slot * 8, 0, 8, 8);
    for (int frame = 1; frame <= 2; ++frame)
      add("hero_walk-" + direction + "_0" + std::to_string(frame), slot * 8, frame * 8, 8, 8,
          ", \"anim\": \"hero_walk-" + direction + "\", \"frame\": " + std::to_string(frame));
  }
  add("car-right", 0, 32, 32, 16);
  add("car-down", 32, 32, 16, 32);
  add("cart-right", 0, 64, 16, 8, ", \"pivot\": [0.25, 0.5]");
  return "{\"page_size\": 128, \"channels\": {\"albedo\": 1}, \"directions\": [{\"image\": \"cart\", \"mirror\": true}], "
         "\"images\": [" + images + "]}";
}

class DirectionalSpriteTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    ctx_ = ImGui::CreateContext();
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
    host_ = std::make_unique<test::session_host>(std::make_unique<wish::null_renderer>());
    host_->start();
    gs_ = host_->ctx;

    auto full = gs_->resource_dir / "textures/d.atlas";
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::binary | std::ios::trunc) << test::baked_atlas(manifest());
    atlas_ = gs_->asset_manager->load("textures/d.atlas", "AtlasAsset"_key);
    for (int i = 0; i < 400 && atlas_->state() == "loading"_key; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_EQ(atlas_->state(), "loaded"_key);
  }

  void TearDown() override {
    host_->stop();
    ImGui::DestroyContext(ctx_);
  }

  template <typename T>
  static std::shared_ptr<T> attach(genie::object& obj, const char* klass) {
    auto c = dynamic::instantiate<T>("genie"_key, bison::key_t{klass});
    obj.set_component(bison::key_t{klass}, dynamic_ptr{std::static_pointer_cast<dynamic>(c)});
    return c;
  }

  /// A scene of one image-sized sprite "Thing" at the origin showing
  /// @p image, and a camera on it.
  void build(const std::string& image) {
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto thing = genie::object::create("Thing");
    attach<genie::pose_component>(*thing, "PoseComponent");
    auto sprite = attach<genie::sprite_component>(*thing, "SpriteComponent");
    (*sprite)["pivot_source"_key] = "Image"_key;
    sprite->set_image("textures/d.atlas#" + image);
    lyr->add_object("Thing"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(thing)});
    auto camera = genie::object::create("Camera");
    attach<genie::pose_component>(*camera, "PoseComponent");
    (*attach<genie::camera_component>(*camera, "CameraComponent"))["orthographic_size"_key] = 100.0f;
    lyr->add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(camera)});
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("directional.bin", gs_->resource_dir);
    ASSERT_NE(gs_->scene_manager->load("directional.bin", "Directional"_key), nullptr);
    scene_ = std::dynamic_pointer_cast<genie::scene>(gs_->scene_manager->find("Directional"_key));
    ASSERT_NE(scene_, nullptr);
    scene_->for_each_component<genie::sprite_component>("SpriteComponent"_key,
        [&](genie::layer& l, genie::object& o, genie::sprite_component& s) {
          layer_ = &l;
          thing_ = &o;
          sprite_ = &s;
        });
    ASSERT_NE(sprite_, nullptr);
    genie::sync_image_pivots(*scene_, *gs_->asset_manager);
  }

  genie::pose_component& pose() { return *thing_->pose(); }

  /// The quads of a 200x200 Game view whose camera looks @p direction.
  std::vector<test::captured_quad> render(view_heading direction, view_pitch pitch = view_pitch::top) {
    scene_->for_each_component<genie::camera_component>(
        "CameraComponent"_key, [&](genie::layer&, genie::object&, genie::camera_component& c) {
          c["view_direction"_key] = bison::key_t{genie::view_heading_name(direction)};
          c["view_pitch"_key] = bison::key_t{genie::view_pitch_name(pitch)};
        });
    return render_viewport([](wish::ui_element& vp) { vp["game_view"_key] = true; });
  }

  template <typename Setup>
  std::vector<test::captured_quad> render_viewport(Setup&& setup) {
    auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp)["width"_key] = int32_t{200};
    (*vp)["height"_key] = int32_t{200};
    (*vp)["scene"_key] = std::string{"Directional"};
    setup(*vp);
    test::mock_deferred_renderer renderer;
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer, *vp, *gs_);
    item_min_ = ImGui::GetItemRectMin();
    ImGui::End();
    ImGui::EndFrame();
    return test::geometry_quads(renderer, 200.0f, 200.0f);
  }

  /// The slot of the "tree" or "hero_walk" image @p q shows.
  static int slot_of(const test::captured_quad& q) {
    return static_cast<int>(std::lround(std::min(q.uv1.x, q.uv3.x) * kPage / 8.0f));
  }

  ImGuiContext* ctx_ = nullptr;
  std::unique_ptr<test::session_host> host_;
  genie::context* gs_ = nullptr;
  genie::asset_ptr atlas_;
  std::shared_ptr<genie::scene> scene_;
  genie::layer* layer_ = nullptr;
  genie::object* thing_ = nullptr;
  genie::sprite_component* sprite_ = nullptr;
  ImVec2 item_min_{};
};

constexpr view_heading kQuarters[] = {
    view_heading::north, view_heading::east, view_heading::south, view_heading::west};

} // namespace

TEST_F(DirectionalSpriteTest, EveryViewShowsItsSideOfTheObject) {
  build("tree");
  for (const view_pitch pitch : {view_pitch::top, view_pitch::isometric, view_pitch::side})
    for (const view_heading direction : kQuarters)
      for (int f = 0; f < genie::kDirectionSlots; ++f) {
        pose().set_facing(static_cast<facing>(f));
        const auto quads = render(direction, pitch);
        ASSERT_EQ(quads.size(), 1u);
        EXPECT_EQ(slot_of(quads[0]),
            genie::direction_slot(static_cast<facing>(f), genie::view_turn(genie::heading_for(direction, pitch))))
            << genie::view_heading_name(direction) << " " << genie::view_pitch_name(pitch) << " facing " << f;
      }
}

TEST_F(DirectionalSpriteTest, AMemberIsTheSameInEveryView) {
  build("tree-right");
  pose().set_facing(facing::north);
  for (const view_heading direction : kQuarters) {
    const auto quads = render(direction);
    ASSERT_EQ(quads.size(), 1u);
    EXPECT_EQ(slot_of(quads[0]), 4);
  }
}

// face() turns by sixteenths only for art that shows them.
TEST_F(DirectionalSpriteTest, FaceTurnsAsFinelyAsTheArt) {
  build("tree"); // sixteen directions
  pose().face(1.0f, 0.3f);
  EXPECT_EQ(pose().facing(), facing::east_south_east);
  EXPECT_EQ(slot_of(render(view_heading::north).at(0)), 3);
  EXPECT_EQ(slot_of(render(view_heading::south).at(0)), 11);
  EXPECT_EQ(slot_of(render(view_heading::north, view_pitch::isometric).at(0)), 1);

  build("car"); // two
  EXPECT_EQ(genie::directions_shown(*thing_), 8);
  pose().face(1.0f, 0.3f);
  EXPECT_EQ(pose().facing(), facing::east);

  build("tree-down"); // none, but a child with sixteen turns with it
  EXPECT_EQ(genie::directions_shown(*thing_), 0);
  auto child = genie::object::create("Child");
  attach<genie::pose_component>(*child, "PoseComponent");
  attach<genie::sprite_component>(*child, "SpriteComponent")->set_image("textures/d.atlas#tree");
  thing_->add_child("Child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  genie::sync_image_pivots(*scene_, *gs_->asset_manager);
  EXPECT_EQ(genie::directions_shown(*thing_), 16);
  pose().face(1.0f, 0.3f);
  EXPECT_EQ(pose().facing(), facing::east_south_east);
}

TEST_F(DirectionalSpriteTest, FlatAndScreenSpaceSpritesIgnoreTheView) {
  build("tree");
  pose().set_facing(facing::east);
  const auto stand = [&](bison::key_t how) {
    (*sprite_)["ground_orientation"_key] = how;
    sprite_->note_field_write("ground_orientation"_key);
  };
  stand("Flat"_key);
  EXPECT_EQ(slot_of(render(view_heading::south).at(0)), 4);
  stand("Upright"_key);
  EXPECT_EQ(slot_of(render(view_heading::south).at(0)), 12);
  (*layer_)["screen_space"_key] = true;
  EXPECT_EQ(slot_of(render(view_heading::south).at(0)), 4);
}

TEST_F(DirectionalSpriteTest, AMirroredObjectTurnsTheRightWay) {
  build("tree");
  pose().set_facing(facing::east);
  pose().set_scale(-1.0f, 1.0f); // drawn mirrored: it looks west
  EXPECT_EQ(slot_of(render(view_heading::north).at(0)), 4);
  // Looking east, west is towards the viewer: down.
  EXPECT_EQ(slot_of(render(view_heading::east).at(0)), 0);
}

TEST_F(DirectionalSpriteTest, SceneViewsOfDifferentHeadingsAreBothRightInOneFrame) {
  build("tree"); // facing south
  // The Scene windows' first views: from the top, from the west looking east.
  const auto top = render_viewport([](wish::ui_element& vp) { vp["view"_key] = int32_t{0}; });
  const auto east = render_viewport([](wish::ui_element& vp) { vp["view"_key] = int32_t{2}; });
  const auto isometric = render_viewport([](wish::ui_element& vp) { vp["view"_key] = int32_t{3}; });
  EXPECT_EQ(slot_of(top.at(0)), 0);
  EXPECT_EQ(slot_of(east.at(0)), 4);
  EXPECT_EQ(slot_of(isometric.at(0)), 14);
}

TEST_F(DirectionalSpriteTest, AMirroredSlotFlipsTheImageItsNormalsAndItsPivot) {
  build("cart"); // 16x8, its pivot 4 px from the left, drawn to the right
  pose().set_facing(facing::east);
  auto q = render(view_heading::north).at(0);
  EXPECT_LT(q.uv1.x, q.uv3.x);
  EXPECT_FLOAT_EQ(q.v0.normal_x, 1.0f);
  EXPECT_NEAR(q.p1.x, 100.0f - 4.0f, 0.01f);
  EXPECT_NEAR(q.p2.x, 100.0f + 12.0f, 0.01f);

  q = render(view_heading::south).at(0);
  EXPECT_GT(q.uv1.x, q.uv3.x);
  EXPECT_FLOAT_EQ(q.v0.normal_x, -1.0f);
  EXPECT_NEAR(q.p1.x, 100.0f - 12.0f, 0.01f); // corner order kept
  EXPECT_NEAR(q.p2.x, 100.0f + 4.0f, 0.01f);
}

TEST_F(DirectionalSpriteTest, ViewsOfDifferentSizesAreDrawnPickedAndCulledAtTheirOwn) {
  build("car"); // facing south: 16x32 from the north view, 32x16 from the east
  auto q = render(view_heading::north).at(0);
  EXPECT_NEAR(q.p3.x - q.p1.x, 16.0f, 0.01f);
  EXPECT_NEAR(q.p3.y - q.p1.y, 32.0f, 0.01f);
  q = render(view_heading::east).at(0);
  EXPECT_NEAR(q.p3.x - q.p1.x, 32.0f, 0.01f);
  EXPECT_NEAR(q.p3.y - q.p1.y, 16.0f, 0.01f);
  // The component keeps the simulation's.
  EXPECT_FLOAT_EQ(sprite_->width(), 16.0f);

  // Culling covers every view without re-indexing.
  EXPECT_EQ(layer_->query({{13.0f, -1.0f}, {14.0f, 1.0f}}).size(), 1u);
  EXPECT_EQ(layer_->query({{-1.0f, 13.0f}, {1.0f, 14.0f}}).size(), 1u);
  EXPECT_TRUE(layer_->query({{17.0f, -1.0f}, {18.0f, 1.0f}}).empty());

  const genie::object_ref ref{"Directional"_key, thing_->id()};
  const auto click = [&](view_heading direction, float x, float y) {
    gs_->editor_manager->set_view_direction(direction);
    gs_->editor_manager->set_tool(genie::transform_tool::none);
    gs_->editor_manager->clear_selection();
    ImGuiIO& io = ImGui::GetIO();
    for (const bool down : {false, true, false}) {
      io.MousePos = ImVec2(item_min_.x + x, item_min_.y + y);
      io.MouseDown[ImGuiMouseButton_Left] = down;
      render_viewport([](wish::ui_element& vp) { vp["camera_zoom"_key] = 1.0f; });
    }
    const auto selected = gs_->editor_manager->current_selection();
    return selected && selected->object_id == ref.object_id;
  };
  EXPECT_FALSE(click(view_heading::north, 113.0f, 100.0f));
  EXPECT_TRUE(click(view_heading::north, 100.0f, 113.0f));
  EXPECT_TRUE(click(view_heading::east, 113.0f, 100.0f));
  EXPECT_FALSE(click(view_heading::east, 100.0f, 113.0f));
}

// spec/66 REN-9: a pick looks around the pointer, and far enough below it for
// a tall upright card whose feet are there.
TEST_F(DirectionalSpriteTest, PickingLooksOnlyNearThePointer) {
  build("tree");
  const auto add = [&](const std::string& name, float x, float y, float w, float h) {
    auto obj = genie::object::create(name);
    attach<genie::pose_component>(*obj, "PoseComponent")->set_position(x, y);
    auto sprite = attach<genie::sprite_component>(*obj, "SpriteComponent");
    (*sprite)["size_mode"_key] = bison::key_t{"Manual"};
    (*sprite)["width"_key] = w;
    (*sprite)["height"_key] = h;
    (*sprite)["pivot"_key] = std::vector<float>{0.5f, 1.0f};
    genie::object* raw = obj.get();
    layer_->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return raw;
  };
  genie::object* tall = add("Tall", 0.0f, 40.0f, 16.0f, 64.0f);
  for (int i = 0; i < 400; ++i)
    add("Far" + std::to_string(i), static_cast<float>(i % 20 - 10) * 90.0f + 45.0f,
        static_cast<float>(i / 20 - 10) * 90.0f + 45.0f, 8.0f, 8.0f);

  genie::view_2d view{{0.0f, 0.0f}, 1.0f, {2000.0f, 2000.0f}, {0.0f, 0.0f}};
  view.pitch = view_pitch::isometric;
  // Near the top of the card: 60 units above its feet on screen.
  const genie::vec2 feet = view.to_screen({0.0f, 40.0f});
  size_t visited = 0;
  EXPECT_EQ(genie::viewport::find_object_at_point(
                *gs_, *scene_, view, {feet.x, feet.y - 60.0f}, {}, nullptr, &visited),
      tall);
  EXPECT_LT(visited, 20u);

  // An object refused is not tested at all.
  visited = 0;
  EXPECT_EQ(genie::viewport::find_object_at_point(
                *gs_, *scene_, view, {feet.x, feet.y - 60.0f}, [](genie::object&) { return false; }, nullptr, &visited),
      nullptr);
  EXPECT_EQ(visited, 0u);
}

TEST_F(DirectionalSpriteTest, TurningKeepsTheAnimationRunning) {
  build("tree");
  auto anim = attach<genie::animated_sprite_component>(*thing_, "AnimatedSpriteComponent");
  anim->set_image("textures/d.atlas#hero", *gs_->asset_manager);
  (*anim)["animation"_key] = std::string{"walk"};
  (*anim)["frame_rate"_key] = 1.0f;
  (*anim)["playing"_key] = true;
  gs_->animation_manager->debug_step(*scene_, 0.0f);
  gs_->animation_manager->debug_step(*scene_, 1.0f);
  const auto shown = [&] { return genie::shown_image(*thing_, *sprite_, gs_->asset_manager.get()).entry->name; };
  EXPECT_EQ(shown(), "hero_walk-down_02");
  EXPECT_EQ(slot_of(render(view_heading::east).at(0)), 4);

  int events = 0;
  gs_->event_manager->subscribe("animation_start"_key, [&](const auto&...) { ++events; });
  pose().set_facing(facing::west);
  gs_->animation_manager->debug_step(*scene_, 0.0f);
  EXPECT_EQ(shown(), "hero_walk-left_02"); // the same frame, from the other side
  EXPECT_EQ(gs_->animation_manager->debug_current_frame_index(thing_->id()), 1);
  gs_->event_manager->dispatch({"animation_start"_key});
  EXPECT_EQ(events, 0);
}

TEST_F(DirectionalSpriteTest, ShadowCardsShowTheSideTheViewSees) {
  build("car");
  const auto bounds = genie::shown_bounds(*sprite_);
  ASSERT_TRUE(bounds);
  EXPECT_FLOAT_EQ(bounds->min.x, -16.0f);
  EXPECT_FLOAT_EQ(bounds->max.y, 16.0f);
  genie::view_2d east;
  east.heading = view_heading::east;
  const auto shown = genie::shown_image(*thing_, *sprite_, gs_->asset_manager.get(), &east);
  ASSERT_TRUE(shown);
  EXPECT_EQ(shown.entry->name, "car-right");
  const genie::rect card = shown.place(sprite_->local_cell_rect(0));
  EXPECT_FLOAT_EQ(card.min.x, -16.0f);
  EXPECT_FLOAT_EQ(card.max.x, 16.0f);
  EXPECT_FLOAT_EQ(card.min.y, -8.0f);
  EXPECT_FLOAT_EQ(card.max.y, 8.0f);
}

TEST_F(DirectionalSpriteTest, TheSelectionShowsItsFacingOnTheGround) {
  constexpr ImU32 kArrow = IM_COL32(255, 210, 60, 255);
  gs_->simulation = static_cast<int32_t>(genie::context::simulation_state::stopped); // editing
  // The arrow's bounds around the object in a Scene view looking @p heading.
  const auto arrow = [&](view_heading heading) {
    gs_->editor_manager->set_view_direction(heading);
    gs_->editor_manager->select({"Directional"_key, thing_->id()});
    genie::rect out{{1e9f, 1e9f}, {-1e9f, -1e9f}};
    auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp)["width"_key] = int32_t{200};
    (*vp)["height"_key] = int32_t{200};
    (*vp)["scene"_key] = std::string{"Directional"};
    test::mock_deferred_renderer renderer;
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer, *vp, *gs_);
    const ImVec2 origin = ImGui::GetItemRectMin();
    for (const ImDrawVert& v : ImGui::GetWindowDrawList()->VtxBuffer)
      if (v.col == kArrow) {
        const genie::vec2 p{v.pos.x - origin.x - 100.0f, v.pos.y - origin.y - 100.0f};
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
      }
    ImGui::End();
    ImGui::EndFrame();
    return out;
  };
  build("tree");
  pose().set_facing(facing::east);
  genie::rect a = arrow(view_heading::north);
  EXPECT_NEAR(a.max.x, 36.0f, 2.0f);
  EXPECT_NEAR(a.min.x, 0.0f, 2.0f);
  a = arrow(view_heading::east); // away from the viewer: up
  EXPECT_NEAR(a.min.y, -36.0f, 2.0f);

  build("tree-down");
  a = arrow(view_heading::north);
  EXPECT_LT(a.max.x, a.min.x) << "one image has no direction to show";
}
