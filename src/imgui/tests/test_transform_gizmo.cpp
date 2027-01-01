// MIT License © 2026 Binary Dice Games
//
// Transform gizmo tests (iteration 3, spec/09_editor/DESIGN.md): drives
// render_viewport() across several simulated ImGui frames with a
// real ImGuiIO mouse state (click/drag/release), the same technique
// test_genie_ui_renderer.cpp uses for a single frame -- exercising the
// gizmo's hit-testing, live drag math, and undo-commit end-to-end.
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES // M_PI on MSVC
#endif

#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/shape_commands.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/events/event.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/cull_volume_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_follower_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/sketch/sketch_geometry.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <imgui.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

// The gizmo overlay draws via ImGui::GetWindowDrawList() after the
// Viewport's composite, so any deferred-capable renderer will do.
using mock_scene_renderer = bdg::genie::test::mock_deferred_renderer;

class GizmoTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    imgui_ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(-1.0f, -1.0f); // starts well outside the viewport

    // A single object "A" at the world origin, with a 20x20 SpriteComponent --
    // click-to-select's find_object_at_point() requires one (it hit-tests
    // mesh cells, the gizmo itself never needed one since it only reads
    // object::world_transform()/find_component()). No image:
    // find_object_at_point() deliberately doesn't require one either (see
    // its own doc comment).
    auto obj = genie::object::create("A");
    object_id_ = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 20.0f;
    (*mesh)["height"_key] = 20.0f;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    // The scene grid matches the test tilemap's 20 px cells (spec/56_scene_grid).
    (*sc)["cell_size"_key] = 20.0f;
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("gizmo_scene.bin", ctx_->resource_dir);
    ASSERT_NE(ctx_->scene_manager->load("gizmo_scene.bin", "GizmoScene"_key), nullptr);

    vp_ = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp_)["width"_key] = int32_t{200};
    (*vp_)["height"_key] = int32_t{200};
    (*vp_)["camera_zoom"_key] = 1.0f;
    (*vp_)["scene"_key] = std::string{"GizmoScene"};
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_ctx_);
    imgui_ctx_ = nullptr;
    test::GenieSessionTest::TearDown();
  }

  // Runs one simulated ImGui frame with the given mouse state, then renders
  // the Viewport -- mirrors test_genie_ui_renderer.cpp's in_frame(), plus
  // the mouse plumbing this file's tests all need. @p ctrl drives io.KeyCtrl
  // for grid/angle/scale-snap tests (update_gizmo_drag() reads it directly
  // off ImGui::GetIO(), the same raw-ImGui-state pattern this file's mouse
  // plumbing already uses -- no wish-level event payload change needed).
  // Must go through io.AddKeyEvent(ImGuiMod_Ctrl, ...) (the same call
  // backends like imgui_impl_sdl3.cpp make), not a direct io.KeyCtrl
  // assignment: NewFrame() recomputes io.KeyCtrl from io.KeyMods each frame
  // (UpdateKeyboardInputs(), imgui.cpp), which silently clobbers a directly
  // assigned io.KeyCtrl back to false since KeyMods never saw the change.
  void frame(ImVec2 mouse_pos, bool left_down = false, bool right_down = false, bool ctrl = false) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = mouse_pos;
    io.MouseDown[ImGuiMouseButton_Left] = left_down;
    io.MouseDown[ImGuiMouseButton_Right] = right_down;
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);

    ImGui::NewFrame();
    ImGui::Begin(
        "TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer_, *vp_, *ctx_);
    item_min_ = ImGui::GetItemRectMin(); // same rect draw_and_handle_gizmo() itself just used
    ImGui::End();
    ImGui::EndFrame();
  }

  // Absolute screen position for a point expressed relative to the
  // viewport image's own top-left (i.e. the same space render_viewport_
  // forward()'s to_screen() lambda returns) -- valid only after at least
  // one frame() call has captured item_min_.
  ImVec2 local_to_screen(float x, float y) const {
    return ImVec2(item_min_.x + x, item_min_.y + y);
  }

  genie::pose_component* pose() const {
    auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, object_id_});
    return obj ? dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
  }

  genie::vec2 pose_position() const {
    return static_cast<genie::vec2>(genie::vec2_field_view((*pose())["position"_key]));
  }

  genie::vec2 pose_scale() const {
    return static_cast<genie::vec2>(genie::vec2_field_view((*pose())["scale"_key]));
  }

  genie::vec2 vp_camera_position() const {
    return genie::as_vector<genie::vec2>((*vp_)["camera_position"_key]);
  }

  void select_object() {
    ctx_->editor_manager->select(genie::object_ref{"GizmoScene"_key, object_id_});
  }

  // Adds another 20x20-meshed object directly to the already-loaded scene's
  // one layer -- click-to-select tests need more than one object (overlap/
  // depth tie-break, "a different object under the cursor"). Must be called
  // before the test's first frame() (i.e. before the layer's quad-tree is
  // ever built) so the new object is picked up by the first rebuild -- see
  // layer::rebuild_quad_tree()'s "!built_ -> full scan" path. @p depth is
  // how far back it draws: its pose "sort_order" is -depth (pose depth is
  // gone, spec/56_scene_grid 3.7).
  bison::key_t add_object_with_mesh(const std::string& name, float x, float y, float depth = 0.0f) {
    auto obj = genie::object::create(name);
    bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    (*pose)["sort_order"_key] = static_cast<int32_t>(-depth);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 20.0f;
    (*mesh)["height"_key] = 20.0f;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    auto sc = ctx_->scene_manager->find("GizmoScene"_key);
    genie::layer* lyr = nullptr;
    sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
      if (!lyr)
        lyr = &l;
    });
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return id;
  }

  // Writes (once per test) a 2x2, 32-bit uncompressed TGA directly at this
  // atlas's own "albedo" page path (atlas_page_relative_path(), so it's
  // exactly what resolve_atlas_page_texture() looks up -- no separate
  // packing step needed, this test IS the whole page) into the session's
  // sandbox: the left column (u in [0, 0.5)) is fully transparent, the
  // right column (u in [0.5, 1]) is fully opaque white, both rows alike.
  // TGA is hand-encodable as raw bytes (18-byte header + raw BGRA pixel
  // data) -- unlike PNG, it needs no compression library -- and stb_image
  // decodes it natively regardless of the ".png" filename this atlas
  // convention requires (format is sniffed from content, not the
  // extension). Also writes the matching .atlas manifest (one image,
  // "obj", spanning the whole 2x2 page) required for
  // sprite_component::resolved_atlas()/atlas_asset::find_image() to resolve
  // it at all.
  void ensure_half_transparent_texture() {
    auto dir = ctx_->resource_dir / "textures";
    std::filesystem::create_directories(dir);
    auto path = dir / "half_transparent.albedo.0.png";
    if (!std::filesystem::exists(path)) {
      std::ofstream file(path, std::ios::binary);
      const unsigned char header[18] = {
          0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
          2, 0, // width = 2
          2, 0, // height = 2
          32,   // bits per pixel
          8,    // 8 alpha bits, origin bottom-left, left-to-right
      };
      file.write(reinterpret_cast<const char*>(header), sizeof(header));
      const unsigned char pixels[16] = {
          0, 0, 0, 0,         // row 0, col 0 (left): transparent (BGRA)
          255, 255, 255, 255, // row 0, col 1 (right): opaque white (BGRA)
          0, 0, 0, 0,         // row 1, col 0 (left): transparent (BGRA)
          255, 255, 255, 255, // row 1, col 1 (right): opaque white (BGRA)
      };
      file.write(reinterpret_cast<const char*>(pixels), sizeof(pixels));
    }

    auto atlas_path = dir / "half_transparent.atlas";
    if (!std::filesystem::exists(atlas_path)) {
      std::ofstream atlas_file(atlas_path, std::ios::binary | std::ios::trunc);
      atlas_file << genie::test::baked_atlas(
          "{\"page_size\": 2, \"channels\": {\"albedo\": 1, \"normal\": 0, \"depth\": 0}, "
          "\"images\": [{\"name\": \"obj\", \"page\": 0, \"x\": 0, \"y\": 0, \"w\": 2, \"h\": 2}]}");
    }

    // atlas_asset::load_contents() runs for real on asset_manager's
    // background worker (unlike GPU texture resolution) -- wait for it so
    // every caller's first resolved_atlas() call already finds it loaded.
    ctx_->asset_manager->load("textures/half_transparent.atlas", "AtlasAsset"_key);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto found = ctx_->asset_manager->find("textures/half_transparent.atlas", "AtlasAsset"_key);
      if (found && found->get_as<bison::key_t>("state"_key, bison::key_t{0U}).id != "loading"_key.id)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  // Adds a tilemap object at (@p x, @p y) whose one tile, at cell (0, 0),
  // is ensure_half_transparent_texture()'s image drawn in a 20x20 cell
  // (spec/30_tilemaps step 9): its left half is transparent.
  bison::key_t add_tilemap_object(const std::string& name, float x, float y) {
    ensure_half_transparent_texture();
    auto dir = ctx_->resource_dir / "tilesets";
    std::filesystem::create_directories(dir);
    bdg::genie::test::write_baked_tileset(dir / "half.tileset",
        R"({"atlas": "textures/half_transparent.atlas", "grid": {"tile_size": [2, 2]},
               "tiles": [{"id": 1, "image": "obj"}], "next_tile_id": 2})");
    ctx_->asset_manager->load("tilesets/half.tileset", "TilesetAsset"_key);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto found = ctx_->asset_manager->find("tilesets/half.tileset", "TilesetAsset"_key);
      if (found && found->state() != "loading"_key)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto obj = genie::object::create(name);
    bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    (*pose)["sort_order"_key] = int32_t{5};
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    map->set_tileset("tilesets/half.tileset");
    (*map)["cell_size"_key] = std::vector<float>{20.0f, 20.0f};
    map->set_tiles({{0, 0}}, {1});
    obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    auto sc = ctx_->scene_manager->find("GizmoScene"_key);
    genie::layer* lyr = nullptr;
    sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
      if (!lyr)
        lyr = &l;
    });
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return id;
  }

  // Adds an object with Pose+Sprite components (a 20x20 single-cell mesh
  // showing ensure_half_transparent_texture()'s image) directly
  // to the already-loaded scene's one layer -- mirrors add_object_with_mesh()
  // but for alpha-aware picking tests, which need an object whose rendered
  // pixel varies by which half of its mesh was clicked. @p tint_a sets the
  // mesh's tint alpha (default fully opaque, i.e. no extra effect).
  bison::key_t add_textured_object_with_mesh(
      const std::string& name, float x, float y, float depth = 0.0f, float tint_a = 1.0f) {
    ensure_half_transparent_texture();

    ctx_->asset_manager->load("textures/half_transparent.atlas", "AtlasAsset"_key);

    auto obj = genie::object::create(name);
    bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    (*pose)["sort_order"_key] = static_cast<int32_t>(-depth);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 20.0f;
    (*mesh)["height"_key] = 20.0f;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    mesh->set_image("textures/half_transparent.atlas#obj");
    (*mesh)["color"_key] = std::vector<float>{1.0f, 1.0f, 1.0f, tint_a};

    auto sc = ctx_->scene_manager->find("GizmoScene"_key);
    genie::layer* lyr = nullptr;
    sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
      if (!lyr)
        lyr = &l;
    });
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return id;
  }

  // The scene's one layer ("L") -- parallax tests set its
  // "camera_distance"/"screen_space" (spec/25_camera_parallax/PLAN.md).
  genie::layer& scene_layer() {
    auto sc = ctx_->scene_manager->find("GizmoScene"_key);
    genie::layer* lyr = nullptr;
    sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
      if (!lyr)
        lyr = &l;
    });
    return *lyr;
  }

  ImGuiContext* imgui_ctx_ = nullptr;
  mock_scene_renderer renderer_;
  std::shared_ptr<wish::ui_element> vp_;
  bison::key_t object_id_;
  ImVec2 item_min_{};
};

constexpr float kPivotX = 100.0f; // viewport is 200x200, camera at origin, zoom 1 -> pivot at (w/2, h/2)
constexpr float kPivotY = 100.0f;
constexpr float kArmLen = 60.0f; // must match genie_ui_renderer.cpp's kGizmoArmLength
constexpr float kRotateRadius = 46.0f; // must match kGizmoRotateRadius
constexpr float kRotationSnapDegrees = 15.0f; // must match kRotationSnapDegrees
constexpr float kScaleSnapStep = 0.1f; // must match kScaleSnapStep

} // namespace

// ── Bone tool ─────────────────────────────────────────────────────────────

class BoneToolTest : public GizmoTest {
 protected:
  // "tip" sits 60 units to the right of "A", so one bone spans them.
  void SetUp() override {
    GizmoTest::SetUp();
    auto tip = genie::object::create("tip");
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(60.0f, 0.0f);
    tip_pose_ = pose;
    tip->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto* root = genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, object_id_});
    root->add_child("tip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tip)});
    ctx_->scene_manager->find("GizmoScene"_key)->reindex_objects();
    select_object();
    ctx_->editor_manager->set_tool(genie::transform_tool::bone);
  }

  std::shared_ptr<genie::pose_component> tip_pose_;

  void drag(float x0, float y0, float x1, float y1) {
    frame(ImVec2(-1.0f, -1.0f));
    frame(local_to_screen(x0, y0), false);
    frame(local_to_screen(x0, y0), true);
    frame(local_to_screen(x1, y1), true);
    frame(local_to_screen(x1, y1), false);
  }
};

TEST_F(BoneToolTest, DraggingAJointRotatesItsParentAsOneUndoStep) {
  drag(kPivotX + 60.0f, kPivotY, kPivotX, kPivotY + 90.0f);
  EXPECT_NEAR(pose()->get_as<float>("rotation"_key, 0.0f), 1.5707963f, 1e-3f);
  // The child keeps its place on the parent, so the chain stays joined.
  EXPECT_FLOAT_EQ(static_cast<genie::vec2>(genie::vec2_field_view((*tip_pose_)["position"_key])).x, 60.0f);
  EXPECT_FLOAT_EQ(tip_pose_->get_as<float>("rotation"_key, 0.0f), 0.0f);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(pose()->get_as<float>("rotation"_key, 0.0f), 0.0f);
}

TEST_F(BoneToolTest, DraggingTheRootJointMovesTheRoot) {
  drag(kPivotX, kPivotY, kPivotX + 20.0f, kPivotY + 10.0f);
  EXPECT_FLOAT_EQ(pose_position().x, 20.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 10.0f);
}

// ── Rect tool (spec/44_game_ui/DESIGN.md section 11) ────────────────────────

class RectToolTest : public GizmoTest {
 protected:
  // Gives "A" a UiRectComponent whose last layout covered its 20x20 mesh.
  void SetUp() override {
    GizmoTest::SetUp();
    auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, object_id_});
    auto rc = dynamic::instantiate<genie::ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets({-10.0f, -10.0f}, {10.0f, 10.0f});
    rc->set_laid_out_rect(genie::rect{{-10.0f, -10.0f}, {10.0f, 10.0f}});
    rect_ = rc.get();
    obj->set_component("UiRectComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rc)});
    select_object();
    ctx_->editor_manager->set_tool(genie::transform_tool::rect);
  }

  void drag(float x0, float y0, float x1, float y1) {
    frame(ImVec2(-1.0f, -1.0f));
    frame(local_to_screen(x0, y0), false);
    frame(local_to_screen(x0, y0), true);
    frame(local_to_screen(x1, y1), true);
    frame(local_to_screen(x1, y1), false);
  }

  genie::ui_rect_component* rect_ = nullptr;
};

TEST_F(RectToolTest, DraggingTheRightEdgeWidensTheRectAsOneUndoStep) {
  drag(kPivotX + 10.0f, kPivotY, kPivotX + 30.0f, kPivotY + 5.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.x, 30.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.y, 10.0f) << "an edge keeps the other axis";
  EXPECT_FLOAT_EQ(rect_->spec().offset_min.x, -10.0f);
  EXPECT_FLOAT_EQ(pose_position().x, 0.0f) << "the pose is the layout's, not the tool's";
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.x, 10.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo()) << "both offsets were one step";
}

TEST_F(RectToolTest, DraggingTheBodyMovesBothCorners) {
  drag(kPivotX + 2.0f, kPivotY + 2.0f, kPivotX + 12.0f, kPivotY - 3.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_min.x, 0.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_min.y, -15.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.x, 20.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.y, 5.0f);
}

// A panel as tall as its content (a vertical layout, like the demo's title
// menu) under a canvas, placed by the real layout pass before every frame.
class ContentRectToolTest : public GizmoTest {
 protected:
  void SetUp() override {
    GizmoTest::SetUp();
    auto* canvas = genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, object_id_});
    auto cc = dynamic::instantiate<genie::ui_canvas_component>("genie"_key, "UiCanvasComponent"_key);
    (*cc)["scale_mode"_key] = "ConstantLayerUnits"_key;
    canvas->set_component("UiCanvasComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cc)});

    auto panel = make_element("panel", {-40.0f, -20.0f}, {40.0f, -20.0f}, panel_);
    (*panel_)["pivot"_key] = std::vector<float>{0.5f, 0.0f};
    panel_->set_size_mode(1, genie::ui_size_mode::content);
    panel->set_component("UiLayoutComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<genie::ui_layout_component>("genie"_key, "UiLayoutComponent"_key))});
    genie::ui_rect_component* item = nullptr;
    auto child = make_element("item", {-10.0f, -20.0f}, {10.0f, 20.0f}, item); // 40 tall
    panel->add_child("item"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    canvas->add_child("panel"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(panel)});
    scene()->reindex_objects();
    panel_object_ = panel.get();
    ctx_->editor_manager->select(
        genie::object_ref{"GizmoScene"_key, panel->get_as<bison::key_t>("id"_key, bison::key_t{})});
    ctx_->editor_manager->set_tool(genie::transform_tool::rect);
    layout();
  }

  static std::shared_ptr<genie::object> make_element(
      const std::string& name, genie::vec2 lo, genie::vec2 hi, genie::ui_rect_component*& rect_out) {
    auto obj = genie::object::create(name);
    obj->set_component("PoseComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(
            dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
    auto rc = dynamic::instantiate<genie::ui_rect_component>("genie"_key, "UiRectComponent"_key);
    rc->set_offsets(lo, hi);
    rect_out = rc.get();
    obj->set_component("UiRectComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rc)});
    return obj;
  }

  std::shared_ptr<genie::scene> scene() { return ctx_->scene_manager->find("GizmoScene"_key); }

  void layout() {
    genie::ui_viewport vp;
    vp.size_px = {200.0f, 200.0f};
    ui_->layout(*scene(), vp, {});
  }

  void drag(float x0, float y0, float x1, float y1) {
    frame(ImVec2(-1.0f, -1.0f));
    frame(local_to_screen(x0, y0), false);
    frame(local_to_screen(x0, y0), true);
    // Two steps, laid out in between as in the editor's main loop.
    frame(local_to_screen((x0 + x1) * 0.5f, (y0 + y1) * 0.5f), true);
    layout();
    frame(local_to_screen(x1, y1), true);
    layout();
    frame(local_to_screen(x1, y1), false);
    layout();
  }

  // The panel's shown edges, in world units (the view's center is (0, 0)).
  void expect_edges(float left, float top, float right, float bottom) {
    const genie::rect r = panel_->laid_out_rect();
    const genie::transform2d world = panel_object_->world_transform();
    const genie::vec2 lo = world.apply(r.min), hi = world.apply(r.max);
    EXPECT_NEAR(lo.x, left, 1e-3f);
    EXPECT_NEAR(lo.y, top, 1e-3f);
    EXPECT_NEAR(hi.x, right, 1e-3f);
    EXPECT_NEAR(hi.y, bottom, 1e-3f);
  }

  genie::ui_manager_ptr ui_ = genie::ui_manager::instantiate();
  genie::object* panel_object_ = nullptr;
  genie::ui_rect_component* panel_ = nullptr;
};

TEST_F(ContentRectToolTest, DraggingACornerKeepsTheOppositeCorner) {
  expect_edges(-40.0f, -20.0f, 40.0f, 20.0f);
  drag(kPivotX + 40.0f, kPivotY - 20.0f, kPivotX + 60.0f, kPivotY - 50.0f);
  expect_edges(-40.0f, -50.0f, 60.0f, 20.0f);
  EXPECT_EQ(panel_->size_mode(1), genie::ui_size_mode::fixed);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  layout();
  expect_edges(-40.0f, -20.0f, 40.0f, 20.0f);
  EXPECT_EQ(panel_->size_mode(1), genie::ui_size_mode::content);
  EXPECT_FLOAT_EQ(panel_->spec().offset_max.y, -20.0f) << "the stored offsets come back";
  EXPECT_FALSE(ctx_->editor_manager->can_undo()) << "size mode and offsets were one step";
}

TEST_F(ContentRectToolTest, DraggingTheBottomEdgeKeepsTheTop) {
  drag(kPivotX + 20.0f, kPivotY + 20.0f, kPivotX + 20.0f, kPivotY + 45.0f);
  expect_edges(-40.0f, -20.0f, 40.0f, 45.0f);
}

TEST_F(ContentRectToolTest, MovingOrResizingTheOtherAxisKeepsTheContentSize) {
  drag(kPivotX + 40.0f, kPivotY + 10.0f, kPivotX + 60.0f, kPivotY + 30.0f);
  expect_edges(-40.0f, -20.0f, 60.0f, 20.0f);
  drag(kPivotX + 5.0f, kPivotY + 5.0f, kPivotX + 5.0f, kPivotY + 25.0f);
  expect_edges(-40.0f, 0.0f, 60.0f, 40.0f);
  EXPECT_EQ(panel_->size_mode(1), genie::ui_size_mode::content);
}

TEST_F(RectToolTest, ClickingOutsideTheRectSelectsInstead) {
  drag(kPivotX + 60.0f, kPivotY + 60.0f, kPivotX + 70.0f, kPivotY + 60.0f);
  EXPECT_FLOAT_EQ(rect_->spec().offset_max.x, 10.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

// ── Move ──────────────────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickDragMoveFreeHandleMovesObjectFreelyAndCommitsOnRelease) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f)); // settle -- captures item_min_, no interaction yet.
  // A click-initiation needs one prior frame with the mouse already hovering
  // the target (button still up) before the button-down frame -- ImGui's
  // IsItemHovered() depends on g.HoveredWindow, computed from where the
  // mouse was as of the *previous* frame's window layout, so jumping the
  // mouse straight to the target in the same frame the button goes down
  // isn't equivalent to how a real (continuously-moving) mouse drives the
  // same click. Real input naturally satisfies this; every click below
  // does it explicitly for that reason.
  frame(local_to_screen(kPivotX, kPivotY), false); // hover the center handle
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true); // click it
  frame(local_to_screen(kPivotX + 30.0f, kPivotY + 10.0f), /*left_down=*/true); // drag
  EXPECT_FLOAT_EQ(pose_position().x, 30.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 10.0f);

  frame(local_to_screen(kPivotX + 30.0f, kPivotY + 10.0f), /*left_down=*/false); // release
  EXPECT_FLOAT_EQ(pose_position().x, 30.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 10.0f);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(pose_position().x, 0.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 0.0f);
}

TEST_F(GizmoTest, ClickDragMoveXHandleConstrainsMovementToTheXAxis) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false); // hover the X-arm tip
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true); // click it
  // Drag diagonally -- only the X component should apply.
  frame(local_to_screen(kPivotX + kArmLen + 40.0f, kPivotY + 40.0f), /*left_down=*/true);
  EXPECT_NEAR(pose_position().x, 40.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);

  frame(local_to_screen(kPivotX + kArmLen + 40.0f, kPivotY + 40.0f), /*left_down=*/false);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

// ── Grid snap (Ctrl held) ────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickDragMoveFreeHandleWithCtrlHeldSnapsToGrid) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false); // hover the center handle
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true); // click it
  // Drag to world (37, 12) -- with Ctrl held, snaps to the nearest tile
  // centre or corner of the scene grid (20): the centre (30, 10).
  frame(local_to_screen(kPivotX + 37.0f, kPivotY + 12.0f), /*left_down=*/true, /*right_down=*/false, /*ctrl=*/true);
  EXPECT_NEAR(pose_position().x, 30.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 10.0f, 0.01f);

  frame(local_to_screen(kPivotX + 37.0f, kPivotY + 12.0f), /*left_down=*/false, /*right_down=*/false, /*ctrl=*/true);
  EXPECT_NEAR(pose_position().x, 30.0f, 0.01f);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(GizmoTest, SnapToGridPlacesTheFloorPivotOnTheGrid) {
  (*pose())["sort_offset"_key] = std::vector<float>{0.0f, 10.0f};
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  ctx_->editor_manager->set_snap_to_grid(true);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  // The pivot, at (0, 10), is dragged to (37, 22): the corner (40, 20).
  frame(local_to_screen(kPivotX + 37.0f, kPivotY + 12.0f), /*left_down=*/true);
  EXPECT_NEAR(pose_position().x, 40.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 10.0f, 0.01f);
  frame(local_to_screen(kPivotX + 37.0f, kPivotY + 12.0f), /*left_down=*/false);
}

TEST_F(GizmoTest, SnapToGridAlongOneArmLeavesTheOtherAxis) {
  pose()->set_position(3.0f, 4.0f);
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  ctx_->editor_manager->set_snap_to_grid(true);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 3.0f + kArmLen, kPivotY + 4.0f), false);
  frame(local_to_screen(kPivotX + 3.0f + kArmLen, kPivotY + 4.0f), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 3.0f + kArmLen + 23.0f, kPivotY + 4.0f), /*left_down=*/true);
  EXPECT_NEAR(pose_position().x, 30.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 4.0f, 0.01f);
  frame(local_to_screen(kPivotX + 3.0f + kArmLen + 23.0f, kPivotY + 4.0f), /*left_down=*/false);
}

TEST_F(GizmoTest, SnapToGridDoesNotMoveAClickedObject) {
  pose()->set_position(3.0f, 4.0f);
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  ctx_->editor_manager->set_snap_to_grid(true);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 3.0f, kPivotY + 4.0f), false);
  frame(local_to_screen(kPivotX + 3.0f, kPivotY + 4.0f), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 3.0f, kPivotY + 4.0f), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 3.0f, kPivotY + 4.0f), /*left_down=*/false);
  EXPECT_FLOAT_EQ(pose_position().x, 3.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 4.0f);
}

// ── Rotate ────────────────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickDragRotateHandleRotatesAroundThePivot) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::rotate);

  frame(ImVec2(-1.0f, -1.0f));
  // Grab the ring at angle 0 (directly right of the pivot).
  frame(local_to_screen(kPivotX + kRotateRadius, kPivotY), false);
  frame(local_to_screen(kPivotX + kRotateRadius, kPivotY), /*left_down=*/true);
  // Drag to angle +90 degrees (straight down, screen Y-down convention).
  frame(local_to_screen(kPivotX, kPivotY + kRotateRadius), /*left_down=*/true);
  EXPECT_NEAR(pose()->get_as<float>("rotation"_key, 0.0f), static_cast<float>(M_PI_2), 0.01f);

  frame(local_to_screen(kPivotX, kPivotY + kRotateRadius), /*left_down=*/false);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_NEAR(pose()->get_as<float>("rotation"_key, 0.0f), 0.0f, 0.01f);
}

TEST_F(GizmoTest, ClickDragRotateHandleWithCtrlHeldSnapsToFixedAngleIncrement) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::rotate);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kRotateRadius, kPivotY), false);
  frame(local_to_screen(kPivotX + kRotateRadius, kPivotY), /*left_down=*/true);
  // Drag to an unsnapped 40-degree angle -- expected result is 40 rounded to
  // the nearest kRotationSnapDegrees (15) increment, i.e. 45 degrees.
  float raw_degrees = 40.0f;
  float raw_angle = raw_degrees * static_cast<float>(M_PI) / 180.0f;
  float drag_x = kPivotX + kRotateRadius * std::cos(raw_angle);
  float drag_y = kPivotY + kRotateRadius * std::sin(raw_angle);
  frame(local_to_screen(drag_x, drag_y), /*left_down=*/true, /*right_down=*/false, /*ctrl=*/true);
  float expected_degrees = std::round(raw_degrees / kRotationSnapDegrees) * kRotationSnapDegrees;
  float expected = expected_degrees * static_cast<float>(M_PI) / 180.0f;
  EXPECT_NEAR(pose()->get_as<float>("rotation"_key, 0.0f), expected, 0.01f);
}

// ── Scale ─────────────────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickDragScaleXHandleScalesOnlyTheXAxis) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::scale);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false);
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true); // start_axis_dist == kArmLen (60)
  frame(local_to_screen(kPivotX + kArmLen * 2.0f, kPivotY), /*left_down=*/true); // twice as far -> ratio 2.0
  EXPECT_NEAR(pose_scale().x, 2.0f, 0.01f);
  EXPECT_NEAR(pose_scale().y, 1.0f, 0.01f);

  frame(local_to_screen(kPivotX + kArmLen * 2.0f, kPivotY), /*left_down=*/false);
  ASSERT_TRUE(ctx_->editor_manager->can_undo());
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_NEAR(pose_scale().x, 1.0f, 0.01f);
}

TEST_F(GizmoTest, ClickDragScaleXHandleWithCtrlHeldSnapsToStepIncrement) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::scale);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false);
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true); // start_axis_dist == kArmLen (60)
  // ratio 2.03 (unsnapped) -- nearest kScaleSnapStep (0.1) increment is 2.0.
  float raw_ratio = 2.03f;
  frame(local_to_screen(kPivotX + kArmLen * raw_ratio, kPivotY), /*left_down=*/true, /*right_down=*/false,
      /*ctrl=*/true);
  float expected = std::round(raw_ratio / kScaleSnapStep) * kScaleSnapStep;
  EXPECT_NEAR(pose_scale().x, expected, 0.01f);
  EXPECT_NEAR(pose_scale().y, 1.0f, 0.01f);
}

TEST_F(GizmoTest, ClickDragScaleFreeHandleScalesUniformly) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::scale);

  frame(ImVec2(-1.0f, -1.0f));
  // 5px off-center (within the handle's hit radius) so start_radial_dist is
  // a small but well-defined, nonzero basis for the ratio below.
  frame(local_to_screen(kPivotX + 5.0f, kPivotY), false);
  frame(local_to_screen(kPivotX + 5.0f, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 15.0f, kPivotY), /*left_down=*/true); // 3x as far from the pivot
  EXPECT_NEAR(pose_scale().x, 3.0f, 0.05f);
  EXPECT_NEAR(pose_scale().y, 3.0f, 0.05f);
}

// ── No-op / miss guards ───────────────────────────────────────────────────────

TEST_F(GizmoTest, ReleasingWithoutMovingDoesNotRecordAnUndoEntry) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/false); // release at the same spot
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(GizmoTest, ClickFarFromAnyHandleWithATransformToolActiveDoesNothing) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(5.0f, 5.0f), false); // nowhere near the gizmo
  frame(local_to_screen(5.0f, 5.0f), /*left_down=*/true);
  frame(local_to_screen(60.0f, 60.0f), /*left_down=*/true); // "drag" -- should be inert
  frame(local_to_screen(60.0f, 60.0f), /*left_down=*/false);
  EXPECT_FLOAT_EQ(pose_position().x, 0.0f);
  EXPECT_FLOAT_EQ(pose_position().y, 0.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  // A miss must not fall through to camera panning either -- that's
  // exclusively the "Pan" tool's behavior (transform_tool::none).
  EXPECT_EQ(vp_camera_position(), (genie::vec2{0.0f, 0.0f}));
}

TEST_F(GizmoTest, NoSelectionMeansNoGizmoAndNoInteraction) {
  ctx_->editor_manager->set_tool(genie::transform_tool::move); // tool active, nothing selected

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY), /*left_down=*/false);
  EXPECT_FLOAT_EQ(pose_position().x, 0.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

// ── Camera pan/zoom ("Pan" tool, transform_tool::none) ───────────────────────

TEST_F(GizmoTest, ClickDragWithNoToolPansTheCamera) {
  // transform_tool::none is the default -- no set_tool() call needed.
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(50.0f, 50.0f), false);
  frame(local_to_screen(50.0f, 50.0f), /*left_down=*/true);
  frame(local_to_screen(70.0f, 80.0f), /*left_down=*/true); // delta (20, 30)
  frame(local_to_screen(70.0f, 80.0f), /*left_down=*/false);

  genie::vec2 camera_position = vp_camera_position();
  EXPECT_NEAR(camera_position.x, -20.0f, 0.01f);
  EXPECT_NEAR(camera_position.y, -30.0f, 0.01f);
  // Camera panning is never undo-tracked (matches selection).
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(GizmoTest, RightDragWithNoToolZoomsTheCamera) {
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(100.0f, 100.0f), false, false);
  frame(local_to_screen(100.0f, 100.0f), false, /*right_down=*/true);
  // Drag up (negative Y delta) -- zooms in (matches genie_ui_renderer.cpp's
  // kCameraZoomDragSpeed sign convention).
  frame(local_to_screen(100.0f, 50.0f), false, /*right_down=*/true);
  frame(local_to_screen(100.0f, 50.0f), false, /*right_down=*/false);

  EXPECT_GT(vp_->get_as<float>("camera_zoom"_key, 1.0f), 1.0f);
}

TEST_F(GizmoTest, ClickDragWithATransformToolActiveDoesNotPanTheCamera) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  // Click somewhere that hits neither a handle nor -- since a tool is
  // active -- should ever be treated as a camera-pan start.
  frame(local_to_screen(190.0f, 10.0f), false);
  frame(local_to_screen(190.0f, 10.0f), /*left_down=*/true);
  frame(local_to_screen(10.0f, 190.0f), /*left_down=*/true);
  frame(local_to_screen(10.0f, 190.0f), /*left_down=*/false);

  EXPECT_EQ(vp_camera_position(), (genie::vec2{0.0f, 0.0f}));
}

// ── Click-to-select ──────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickOnObjectSelectsIt) {
  // "A" sits at the world origin under kPivotX/kPivotY -- no prior selection,
  // no tool active ("Pan").
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id);
  EXPECT_EQ(sel->scene_name.id, "GizmoScene"_key.id);

  frame(local_to_screen(kPivotX, kPivotY), false); // release
}

// ── Component icons ─────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickingALightsIconSelectsItsObjectAndTheFilterHidesIt) {
  // A mesh-less light off to the side: nothing solid is drawn there, so only
  // its icon can be clicked.
  auto obj = genie::object::create("Lamp");
  bison::key_t lamp_id = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(60.0f, 0.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  auto sc = ctx_->scene_manager->find("GizmoScene"_key);
  genie::layer* lyr = nullptr;
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    if (!lyr)
      lyr = &l;
  });
  lyr->add_object("Lamp"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  ctx_->editor_manager->enter_edit_mode(*ctx_); // icons only draw outside play mode
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 60.0f, kPivotY), false);
  frame(local_to_screen(kPivotX + 60.0f, kPivotY), /*left_down=*/true);
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, lamp_id.id);
  frame(local_to_screen(kPivotX + 60.0f, kPivotY), false);

  // With its category hidden the icon is gone: the click selects nothing.
  ctx_->editor_manager->clear_selection();
  ctx_->editor_manager->set_gizmo_category_visible("Lights", false);
  frame(local_to_screen(kPivotX + 60.0f, kPivotY), true);
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());
}

TEST_F(GizmoTest, ClickOnEmptySpaceDoesNotChangeSelection) {
  select_object(); // "A" is already selected.

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(5.0f, 5.0f), false); // far corner -- outside A's 20x20 mesh
  frame(local_to_screen(5.0f, 5.0f), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id);
}

TEST_F(GizmoTest, ClickPicksTopmostBySortOrderAmongOverlappingObjects) {
  // Both new objects overlap "A" (world origin); "C" draws in front.
  add_object_with_mesh("B", 0.0f, 0.0f, /*depth=*/5.0f);
  bison::key_t c_id = add_object_with_mesh("C", 0.0f, 0.0f, /*depth=*/-5.0f);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, c_id.id);
}

TEST_F(GizmoTest, ClickPicksFrontmostByYSortOnASortedLayer) {
  // spec/27_sprite_sorting: on a YSort layer the lowest sort point is in
  // front, though "C" was added last.
  bison::key_t b_id = add_object_with_mesh("B", 0.0f, 8.0f);
  add_object_with_mesh("C", 0.0f, -8.0f);
  auto sc = ctx_->scene_manager->find("GizmoScene"_key);
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) { l["sort_mode"_key] = "YSort"_key; });

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, b_id.id);
}

TEST_F(GizmoTest, ClickPublishesTheSameEventChannelHierarchyWindowSubscribesTo) {
  bool fired = false;
  auto sub =
      ctx_->event_manager->subscribe("on_editor_select_object"_key, [&](const genie::event&) { fired = true; });

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);

  // Enqueue-only, per editor_manager::select()'s own contract -- not
  // delivered until an explicit dispatch(), same as a Hierarchy row click.
  EXPECT_FALSE(fired);
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  EXPECT_TRUE(fired);

  ctx_->event_manager->unsubscribe(sub);
}

TEST_F(GizmoTest, ClickingTheAlreadySelectedObjectDoesNotPublishARedundantEvent) {
  int fire_count = 0;
  auto sub = ctx_->event_manager->subscribe(
      "on_editor_select_object"_key, [&](const genie::event&) { ++fire_count; });

  select_object(); // "A" selected -- fires once.
  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  ASSERT_EQ(fire_count, 1);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true); // click "A" again -- already selected
  frame(local_to_screen(kPivotX, kPivotY), false);

  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  EXPECT_EQ(fire_count, 1); // unchanged -- the redundant select() call was skipped.

  ctx_->event_manager->unsubscribe(sub);
}

TEST_F(GizmoTest, ClickMissingGizmoHandleStillSelectsADifferentObject) {
  bison::key_t b_id = add_object_with_mesh("B", 85.0f, -85.0f); // far from A's gizmo handles
  select_object(); // "A" selected
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(185.0f, 15.0f), false); // B's mesh, nowhere near A's gizmo
  frame(local_to_screen(185.0f, 15.0f), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, b_id.id);
}

TEST_F(GizmoTest, ClickMissingGizmoAndAllObjectsLeavesSelectionUnchanged) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(5.0f, 195.0f), false); // far from both A's gizmo and its mesh
  frame(local_to_screen(5.0f, 195.0f), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id);
}

TEST_F(GizmoTest, ClickToSelectStillArmsCameraPanForASubsequentDrag) {
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true); // click selects "A"
  frame(local_to_screen(kPivotX + 20.0f, kPivotY + 15.0f), /*left_down=*/true); // drag
  frame(local_to_screen(kPivotX + 20.0f, kPivotY + 15.0f), /*left_down=*/false);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id);
  genie::vec2 camera_position = vp_camera_position();
  EXPECT_NEAR(camera_position.x, -20.0f, 0.01f);
  EXPECT_NEAR(camera_position.y, -15.0f, 0.01f);
}

// ── Alpha-aware click-to-select ─────────────────────────────────────────────

TEST_F(GizmoTest, ClickOnTransparentPixelSkipsThroughToObjectBehindIt) {
  // "T" sits on top of the default object "A" (both at the world origin) but
  // is closer to the camera (smaller depth). Clicking T's transparent left
  // texel must not select T -- it should fall through to A, the same as if T
  // weren't there at all.
  add_textured_object_with_mesh("T", 0.0f, 0.0f, /*depth=*/-5.0f);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX - 9.0f, kPivotY), false); // T's transparent texel
  frame(local_to_screen(kPivotX - 9.0f, kPivotY), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id); // "A", not "T"
}

TEST_F(GizmoTest, ClickOnOpaquePixelOfTexturedObjectSelectsIt) {
  // Same setup as above, but clicking T's opaque right texel: T is both
  // closer and solid there, so it wins over "A".
  bison::key_t t_id = add_textured_object_with_mesh("T", 0.0f, 0.0f, /*depth=*/-5.0f);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 9.0f, kPivotY), false); // T's opaque texel
  frame(local_to_screen(kPivotX + 9.0f, kPivotY), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, t_id.id);
}

TEST_F(GizmoTest, ClickOnTransparentPixelWithNothingSolidBehindLeavesSelectionUnchanged) {
  // "T" is placed away from "A" this time, so its transparent texel has
  // nothing behind it -- the click must be treated as a miss, exactly like
  // clicking empty space (ClickOnEmptySpaceDoesNotChangeSelection).
  add_textured_object_with_mesh("T", 50.0f, 50.0f, /*depth=*/-5.0f);
  select_object(); // "A" selected beforehand

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 41.0f, kPivotY + 50.0f), false); // T's transparent texel
  frame(local_to_screen(kPivotX + 41.0f, kPivotY + 50.0f), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id); // unchanged
}

TEST_F(GizmoTest, MeshTintAlphaMultipliesIntoTheAlphaTest) {
  // T's texel is opaque in the texture itself, but the mesh's tint
  // alpha is 0 -- final_alpha = texture_alpha * tint_alpha must be treated
  // as transparent, same as ClickOnTransparentPixelWithNothingSolidBehindIt.
  add_textured_object_with_mesh("T", 50.0f, 50.0f, /*depth=*/-5.0f, /*tint_a=*/0.0f);
  select_object();

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 59.0f, kPivotY + 50.0f), false); // T's opaque-in-texture texel
  frame(local_to_screen(kPivotX + 59.0f, kPivotY + 50.0f), /*left_down=*/true);

  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id); // unchanged -- tint made it transparent
}

// ── Camera parallax (spec/25_camera_parallax/PLAN.md steps 5 and 7) ─────────
//
// The scene's one layer is put at camera distance 2 (drawn at half scale
// around the camera centre): mouse motion converts into that layer's units,
// so a pixel is two layer units.

TEST_F(GizmoTest, MoveOnFarLayerConvertsMouseDeltaToLayerUnits) {
  scene_layer()["camera_distance"_key] = 2.0f;
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY + 10.0f), /*left_down=*/true);
  EXPECT_NEAR(pose_position().x, 60.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 20.0f, 0.01f);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY + 10.0f), /*left_down=*/false);
}

TEST_F(GizmoTest, SnapOnFarLayerSnapsToLayerGrid) {
  scene_layer()["camera_distance"_key] = 2.0f;
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  // 18 px = 36 layer units -> snaps to the layer grid's 40, not to 20 (which
  // snapping 18 reference-plane units would give).
  frame(local_to_screen(kPivotX + 18.0f, kPivotY), /*left_down=*/true, false, /*ctrl=*/true);
  EXPECT_NEAR(pose_position().x, 40.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
  frame(local_to_screen(kPivotX + 18.0f, kPivotY), /*left_down=*/false, false, /*ctrl=*/true);
}

TEST_F(GizmoTest, HandleSizeConstantInPixelsOnFarLayer) {
  scene_layer()["camera_distance"_key] = 2.0f;
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  // The X-arm tip is still kArmLen pixels from the pivot.
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false);
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + kArmLen + 20.0f, kPivotY + 20.0f), /*left_down=*/true);
  EXPECT_NEAR(pose_position().x, 40.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
  frame(local_to_screen(kPivotX + kArmLen + 20.0f, kPivotY + 20.0f), /*left_down=*/false);
}

TEST_F(GizmoTest, ClickSelectsObjectOnFarLayerWhereItAppears) {
  scene_layer()["camera_distance"_key] = 2.0f;
  // At layer x=100: drawn at 100 + 100 * 0.5 = 150 px, not at 200.
  bison::key_t far_id = add_object_with_mesh("Far", 100.0f, 0.0f);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(150.0f, 100.0f), false);
  frame(local_to_screen(150.0f, 100.0f), /*left_down=*/true);
  frame(local_to_screen(150.0f, 100.0f), /*left_down=*/false);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  EXPECT_EQ(selection->object_id.id, far_id.id);
}

TEST_F(GizmoTest, ClickSelectsObjectOnScreenSpaceLayer) {
  scene_layer()["screen_space"_key] = true;
  // The camera is far away, but a screen-space layer ignores it: object A
  // (layer origin) stays at the viewport centre.
  genie::vec2_field_view camera_position_view((*vp_)["camera_position"_key]);
  camera_position_view = genie::vec2{300.0f, -200.0f};

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/false);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  EXPECT_EQ(selection->object_id.id, object_id_.id);
}

TEST_F(GizmoTest, PanKeepsActiveLayerUnderCursor) {
  // The only layer is the active one: dragging 20 px moves its content 20 px,
  // i.e. the camera by 40 reference units.
  scene_layer()["camera_distance"_key] = 2.0f;
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(50.0f, 50.0f), false);
  frame(local_to_screen(50.0f, 50.0f), /*left_down=*/true);
  frame(local_to_screen(70.0f, 60.0f), /*left_down=*/true);
  frame(local_to_screen(70.0f, 60.0f), /*left_down=*/false);

  genie::vec2 camera_position = vp_camera_position();
  EXPECT_NEAR(camera_position.x, -40.0f, 0.01f);
  EXPECT_NEAR(camera_position.y, -20.0f, 0.01f);
}

TEST_F(GizmoTest, WheelZoomKeepsActiveLayerPointUnderCursor) {
  scene_layer()["camera_distance"_key] = 2.0f;
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(150.0f, 100.0f), false);
  // 50 px right of the centre on a half-scale layer: layer point x = 100.
  ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
  frame(local_to_screen(150.0f, 100.0f), false);

  const float zoom = vp_->get_as<float>("camera_zoom"_key, 1.0f);
  ASSERT_GT(zoom, 1.0f);
  genie::vec2 camera_position = vp_camera_position();
  // Layer point 100 is still drawn 50 px right of the centre.
  EXPECT_NEAR((100.0f - camera_position.x) * zoom * 0.5f, 50.0f, 0.01f);
}

// ── Tilemap picking (spec/30_tilemaps step 9) ────────────────────────────────

TEST_F(GizmoTest, ClickOnTileSelectsTilemap) {
  // The tile covers world [60, 80] x [60, 80]; its right half is opaque.
  bison::key_t map_id = add_tilemap_object("M", 60.0f, 60.0f);
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 75.0f, kPivotY + 70.0f), false);
  frame(local_to_screen(kPivotX + 75.0f, kPivotY + 70.0f), /*left_down=*/true);
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, map_id.id);
}

TEST_F(GizmoTest, ClickOnTransparentTileTexelFallsThrough) {
  add_tilemap_object("M", 60.0f, 60.0f);
  select_object();  // "A" selected beforehand
  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + 64.0f, kPivotY + 70.0f), false);
  frame(local_to_screen(kPivotX + 64.0f, kPivotY + 70.0f), /*left_down=*/true);
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, object_id_.id);  // unchanged
}

// ── Multi-selection (spec/09_editor/DESIGN.md) ───────────────────────────────

namespace {

genie::pose_component* pose_of(genie::context& ctx, bison::key_t id) {
  auto* obj = genie::resolve_object(ctx, genie::object_ref{"GizmoScene"_key, id});
  return obj ? dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
}

genie::vec2 position_of(genie::context& ctx, bison::key_t id) {
  return static_cast<genie::vec2>(genie::vec2_field_view((*pose_of(ctx, id))["position"_key]));
}

} // namespace

// "A" sits at the origin (viewport center, 100,100) and "B" 40 units right.
TEST_F(GizmoTest, MovingAMultiSelectionMovesEveryObjectAsOneUndoStep) {
  const auto b = add_object_with_mesh("B", 40.0f, 0.0f);
  ctx_->scene_manager->find("GizmoScene"_key)->reindex_objects();
  ctx_->editor_manager->set_selection({{"GizmoScene"_key, object_id_}, {"GizmoScene"_key, b}});
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  frame(ImVec2(-1.0f, -1.0f));
  const size_t depth = ctx_->editor_manager->undo_depth();

  // The default pivot is the selection center, (20, 0).
  frame(local_to_screen(120.0f, 100.0f), false);
  frame(local_to_screen(120.0f, 100.0f), true);
  frame(local_to_screen(130.0f, 115.0f), true);
  frame(local_to_screen(130.0f, 115.0f), false);

  EXPECT_NEAR(position_of(*ctx_, object_id_).x, 10.0f, 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, object_id_).y, 15.0f, 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, b).x, 50.0f, 1e-3f);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_NEAR(position_of(*ctx_, b).x, 40.0f, 1e-3f);
}

TEST_F(GizmoTest, PivotModeDecidesWhetherAGroupRotationMovesObjects) {
  const auto b = add_object_with_mesh("B", 40.0f, 0.0f);
  ctx_->scene_manager->find("GizmoScene"_key)->reindex_objects();
  ctx_->editor_manager->set_tool(genie::transform_tool::rotate);
  const genie::object_ref a_ref{"GizmoScene"_key, object_id_}, b_ref{"GizmoScene"_key, b};
  auto quarter_turn = [&](float cx) {
    // Grab the ring to the right of the gizmo, drag to below it.
    frame(local_to_screen(cx + 40.0f, 100.0f), false);
    frame(local_to_screen(cx + 40.0f, 100.0f), true);
    frame(local_to_screen(cx, 140.0f), true);
    frame(local_to_screen(cx, 140.0f), false);
  };

  // Individual pivots: both turn, neither moves. The gizmo is on B (primary).
  ctx_->editor_manager->set_pivot_mode(genie::pivot_mode::individual);
  ctx_->editor_manager->set_selection({a_ref, b_ref});
  frame(ImVec2(-1.0f, -1.0f));
  quarter_turn(140.0f);
  EXPECT_NEAR(pose_of(*ctx_, object_id_)->get_as<float>("rotation"_key, 0.0f), float(M_PI_2), 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, object_id_).x, 0.0f, 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, b).x, 40.0f, 1e-3f);
  ctx_->editor_manager->undo(*ctx_);

  // Selection center (20, 0): both orbit it.
  ctx_->editor_manager->set_pivot_mode(genie::pivot_mode::center);
  frame(ImVec2(-1.0f, -1.0f));
  quarter_turn(120.0f);
  EXPECT_NEAR(position_of(*ctx_, object_id_).x, 20.0f, 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, object_id_).y, -20.0f, 1e-3f);
  EXPECT_NEAR(position_of(*ctx_, b).y, 20.0f, 1e-3f);
}

TEST_F(GizmoTest, CtrlClickAddsAndRemovesObjectsAndAPlainClickKeepsTheGroup) {
  const auto b = add_object_with_mesh("B", 40.0f, 0.0f);
  ctx_->scene_manager->find("GizmoScene"_key)->reindex_objects();
  select_object();
  frame(ImVec2(-1.0f, -1.0f));
  auto click = [&](float x, bool ctrl) {
    frame(local_to_screen(x, 100.0f), false, false, ctrl);
    frame(local_to_screen(x, 100.0f), true, false, ctrl);
    frame(local_to_screen(x, 100.0f), false, false, ctrl);
  };
  click(140.0f, true);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
  EXPECT_EQ(ctx_->editor_manager->current_selection()->object_id.id, b.id);
  click(100.0f, false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
  click(140.0f, true);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 1u);
}

// -- Turned Scene view (spec/53_view_directions/DESIGN.md) -------------------

TEST_F(GizmoTest, TurnedViewPicksAndMovesInWorldAxes) {
  // Looking east, world +x is up on screen and world +y is to the right.
  ctx_->editor_manager->set_view_direction(genie::view_heading::east);
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  const bison::key_t other = add_object_with_mesh("B", 40.0f, 0.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo()); // not undo tracked
  frame(ImVec2(-1.0f, -1.0f));

  // "B" at world (40, 0) is 40 px above the centre.
  frame(local_to_screen(100.0f, 60.0f));
  frame(local_to_screen(100.0f, 60.0f), true);
  frame(local_to_screen(100.0f, 60.0f), false);
  ASSERT_TRUE(ctx_->editor_manager->current_selection());
  EXPECT_EQ(ctx_->editor_manager->current_selection()->object_id.id, other.id);

  // Drag its centre handle 10 px up: world +x.
  frame(local_to_screen(100.0f, 60.0f));
  frame(local_to_screen(100.0f, 60.0f), true);
  frame(local_to_screen(100.0f, 50.0f), true);
  frame(local_to_screen(100.0f, 50.0f), false);
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, other});
  ASSERT_NE(obj, nullptr);
  const genie::vec2 at = obj->world_transform().apply({0.0f, 0.0f});
  EXPECT_NEAR(at.x, 50.0f, 0.5f);
  EXPECT_NEAR(at.y, 0.0f, 0.5f);
}

// ── Gizmos and overlays per view direction ──────────────────────────────────

class ViewGizmoTest : public GizmoTest {
 protected:
  // The Scene windows' first views (editor_manager.cpp).
  static constexpr int32_t kTop = 0, kSideNorth = 1, kSideEast = 2, kIsometric = 3;
  static constexpr ImU32 kRed = IM_COL32(220, 60, 60, 255);
  static constexpr ImU32 kGreen = IM_COL32(70, 200, 90, 255);
  static constexpr ImU32 kBlue = IM_COL32(70, 130, 250, 255);

  // Shows @p view with the camera on the origin's ground point.
  void show(int32_t view, genie::transform_tool tool = genie::transform_tool::move) {
    (*vp_)["view"_key] = view;
    select_object();
    ctx_->editor_manager->set_tool(tool);
    frame(ImVec2(-1.0f, -1.0f));
  }

  // What is drawn in exactly @p color, relative to the viewport image.
  std::optional<genie::rect> drawn(ImU32 color) {
    std::optional<genie::rect> out;
    ImGui::NewFrame();
    ImGui::Begin(
        "TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer_, *vp_, *ctx_);
    item_min_ = ImGui::GetItemRectMin();
    for (const ImDrawVert& v : ImGui::GetWindowDrawList()->VtxBuffer) {
      if (v.col != color)
        continue;
      const genie::vec2 p{v.pos.x - item_min_.x, v.pos.y - item_min_.y};
      if (!out)
        out = genie::rect{p, p};
      out->min = {std::min(out->min.x, p.x), std::min(out->min.y, p.y)};
      out->max = {std::max(out->max.x, p.x), std::max(out->max.y, p.y)};
    }
    ImGui::End();
    ImGui::EndFrame();
    return out;
  }

  static void expect_box(const std::optional<genie::rect>& got, float x0, float y0, float x1, float y1,
      float tolerance = 2.0f) {
    ASSERT_TRUE(got);
    EXPECT_NEAR(got->min.x, x0, tolerance);
    EXPECT_NEAR(got->min.y, y0, tolerance);
    EXPECT_NEAR(got->max.x, x1, tolerance);
    EXPECT_NEAR(got->max.y, y1, tolerance);
  }

  void drag(float x0, float y0, float x1, float y1, bool ctrl = false) {
    frame(local_to_screen(x0, y0));
    frame(local_to_screen(x0, y0), true);
    frame(local_to_screen(x1, y1), true, false, ctrl);
    frame(local_to_screen(x1, y1), false, false, ctrl);
  }

  genie::object& object_a() { return *genie::resolve_object(*ctx_, genie::object_ref{"GizmoScene"_key, object_id_}); }
  float rotation() const { return pose()->get_as<float>("rotation"_key, 0.0f); }
};

TEST_F(ViewGizmoTest, MoveArmsPointAlongTheWorldAxesOfEachView) {
  // The tips are discs of radius 6 (kGizmoTipSize), the arms 60 px.
  show(kTop);
  expect_box(drawn(kRed), 100, 94, 166, 106);
  expect_box(drawn(kGreen), 94, 100, 106, 166);
  expect_box(drawn(kBlue), 94, 34, 106, 100);
  // From the side: the axis across the screen and height, never the depth.
  show(kSideNorth);
  expect_box(drawn(kRed), 100, 94, 166, 106);
  EXPECT_FALSE(drawn(kGreen));
  expect_box(drawn(kBlue), 94, 34, 106, 100);
  show(kSideEast);
  EXPECT_FALSE(drawn(kRed));
  expect_box(drawn(kGreen), 100, 94, 166, 106);
  expect_box(drawn(kBlue), 94, 34, 106, 100);
  // Isometric: x runs down-right, y down-left, height straight up.
  show(kIsometric);
  expect_box(drawn(kRed), 100, 100, 148.4f, 127.2f);
  expect_box(drawn(kGreen), 51.6f, 100, 100, 127.2f);
  expect_box(drawn(kBlue), 94, 34, 106, 100);
}

TEST_F(ViewGizmoTest, TheHeightArmReachesPastAnArmItWouldCover) {
  // Looking south, world +y is up on screen too.
  ctx_->editor_manager->set_view_direction(genie::view_heading::south, kTop);
  show(kTop);
  expect_box(drawn(kGreen), 94, 34, 106, 100);
  expect_box(drawn(kBlue), 94, 4, 106, 100);
  drag(kPivotX, kPivotY - 90.0f, kPivotX, kPivotY - 100.0f);
  EXPECT_NEAR(pose()->z(), 10.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
}

TEST_F(ViewGizmoTest, ALayerWithoutHeightsHasNoHeightArm) {
  scene_layer()["screen_space"_key] = true;
  show(kTop);
  EXPECT_TRUE(drawn(kRed));
  EXPECT_FALSE(drawn(kBlue));
}

TEST_F(ViewGizmoTest, DraggingTheHeightArmMovesOnlyZInEveryView) {
  for (const int32_t view : {kTop, kSideNorth, kSideEast, kIsometric}) {
    SCOPED_TRACE(view);
    show(view);
    // Sideways motion is ignored.
    drag(kPivotX, kPivotY - kArmLen, kPivotX + 15.0f, kPivotY - kArmLen - 25.0f);
    EXPECT_NEAR(pose()->z(), 25.0f, 0.01f);
    EXPECT_NEAR(pose_position().x, 0.0f, 0.01f);
    EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
    ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
    EXPECT_NEAR(pose()->z(), 0.0f, 0.01f);
    EXPECT_FALSE(ctx_->editor_manager->can_undo());
  }
}

TEST_F(ViewGizmoTest, CtrlSnapsHeightToHalfLevels) {
  show(kIsometric);
  drag(kPivotX, kPivotY - kArmLen, kPivotX, kPivotY - kArmLen - 33.0f, /*ctrl=*/true);
  EXPECT_NEAR(pose()->z(), 30.0f, 0.01f); // half levels of 20
}

TEST_F(ViewGizmoTest, HorizontalArmOfASideViewKeepsHeightAndDepth) {
  pose()->set_z(7.0f);
  show(kSideNorth);
  drag(kPivotX + kArmLen, kPivotY - 7.0f, kPivotX + kArmLen + 33.0f, kPivotY + 20.0f, /*ctrl=*/true);
  EXPECT_NEAR(pose_position().x, 30.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
  EXPECT_NEAR(pose()->z(), 7.0f, 0.01f);
}

TEST_F(ViewGizmoTest, RotatingARaisedObjectFollowsTheMouseAroundItsPivot) {
  pose()->set_z(40.0f); // drawn 40 px higher
  for (const int32_t view : {kTop, kSideNorth, kSideEast, kIsometric}) {
    SCOPED_TRACE(view);
    show(view, genie::transform_tool::rotate);
    // An upright sprite faces the viewer: a quarter turn on screen is one.
    drag(kPivotX + kRotateRadius, kPivotY - 40.0f, kPivotX, kPivotY - 40.0f + kRotateRadius);
    EXPECT_NEAR(rotation(), static_cast<float>(M_PI) / 2.0f, 0.01f);
    ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  }
}

TEST_F(ViewGizmoTest, AFlatSpriteRotatesOnTheGround) {
  object_a().find_component("SpriteComponent"_key)->operator[]("ground_orientation"_key) = "Flat"_key;
  show(kIsometric, genie::transform_tool::rotate);
  // The ring is foreshortened 2:1.
  expect_box(drawn(IM_COL32(90, 170, 240, 255)), 54, 77, 146, 123, 2.5f);
  // Its rightmost point is world (1, -1), its lowest (1, 1).
  drag(kPivotX + kRotateRadius, kPivotY, kPivotX, kPivotY + kRotateRadius * 0.5f);
  EXPECT_NEAR(rotation(), static_cast<float>(M_PI) / 2.0f, 0.02f);
}

TEST_F(ViewGizmoTest, ScalingARaisedObjectIsRelativeToItsPivot) {
  pose()->set_z(40.0f);
  show(kIsometric, genie::transform_tool::scale);
  drag(kPivotX, kPivotY - 40.0f + kArmLen, kPivotX, kPivotY - 40.0f + 2.0f * kArmLen);
  EXPECT_NEAR(pose_scale().x, 1.0f, 0.01f);
  EXPECT_NEAR(pose_scale().y, 2.0f, 0.01f);
}

TEST_F(ViewGizmoTest, TheGizmoSitsOnTheOriginOfASpriteDrawnAboveItsFloorPoint) {
  // The origin is 30 above the ground point the sprite stands on.
  (*pose())["sort_offset"_key] = std::vector<float>{0.0f, 30.0f};
  show(kSideNorth);
  expect_box(drawn(kRed), 100, 64, 166, 76);
  show(kIsometric);
  // Ground point (0, 30) is at (78.8, 110.6).
  expect_box(drawn(kBlue), 72.8f, 14.6f, 84.8f, 80.6f);
}

TEST_F(ViewGizmoTest, WireframeOutlinesAreWhereSpritesAreDrawn) {
  constexpr ImU32 kWire = IM_COL32(255, 235, 60, 255);
  pose()->set_z(40.0f);
  for (int32_t view = 0; view < 4; ++view) {
    SCOPED_TRACE(view);
    ctx_->editor_manager->set_debug_view(genie::viewport_debug_view::wireframe, view);
    show(view, genie::transform_tool::none);
    // The 20x20 sprite stands facing the viewer, 40 up.
    expect_box(drawn(kWire), 90, 50, 110, 70);
  }
}

TEST_F(ViewGizmoTest, APointLightHangsAboveItsFloorPointInEveryView) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["floor_pivot"_key] = std::vector<float>{0.0f, 40.0f};
  (*light)["range"_key] = 30.0f;
  (*light)["color"_key] = std::vector<float>{1.0f, 0.0f, 1.0f};
  object_a().set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  object_a().remove_component("SpriteComponent"_key);
  ctx_->editor_manager->enter_edit_mode(*ctx_); // icons only draw outside play mode
  // The stem, its floor ring (8x4) and the icon, in the light's color. The
  // floor point (0, 40) is where each view shows it, the light 40 above it.
  constexpr ImU32 kTint = IM_COL32(255, 0, 255, 255);
  const genie::vec2 floors[4] = {{100, 140}, {100, 100}, {140, 100}, {71.7f, 114.1f}};
  for (int32_t view = 0; view < 4; ++view) {
    SCOPED_TRACE(view);
    show(view);
    const genie::vec2 f = floors[view];
    const auto got = drawn(kTint);
    ASSERT_TRUE(got);
    EXPECT_NEAR((got->min.x + got->max.x) * 0.5f, f.x, 1.0f);
    EXPECT_NEAR(got->max.y, f.y + 4.0f, 2.0f);
    // The move gizmo sits on the light.
    const auto up = drawn(kBlue);
    ASSERT_TRUE(up);
    EXPECT_NEAR((up->min.x + up->max.x) * 0.5f, f.x, 1.0f);
    EXPECT_NEAR(up->max.y, f.y - 40.0f, 2.0f);
  }
}

TEST_F(ViewGizmoTest, DraggingARaisedLightsAngleFollowsTheMouse) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  (*light)["floor_pivot"_key] = std::vector<float>{0.0f, 40.0f};
  (*light)["range"_key] = 60.0f;
  (*light)["outer_angle"_key] = 90.0f;
  object_a().set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
  ctx_->editor_manager->enter_edit_mode(*ctx_); // no light gizmo while playing
  pose()->set_z(40.0f); // the floor point is drawn at (100, 100)
  show(kTop, genie::transform_tool::none);
  drag(kPivotX + 42.4f, kPivotY - 42.4f, kPivotX + 60.0f, kPivotY);
  EXPECT_NEAR(light->get_as<float>("outer_angle"_key, 0.0f), 180.0f, 1.0f);
}

// ── Cull volumes (spec/67_cull_volumes DESIGN section 5) ─────────────────────

TEST_F(ViewGizmoTest, DraggingACullVolumesFaceIsOneUndoStepAndSnaps) {
  auto volume = dynamic::instantiate<genie::cull_volume_component>("genie"_key, "CullVolumeComponent"_key);
  (*volume)["size"_key] = std::vector<float>{80.0f, 40.0f, 60.0f};
  object_a().set_component("CullVolumeComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(volume)});
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  show(kTop, genie::transform_tool::none);
  // The box as drawn: 80 wide, its floor 40 deep, 60 up. The
  // handles of the x faces reach over the sides.
  expect_box(drawn(IM_COL32(255, 110, 110, 255)), 53, 20, 147, 120, 3.0f);

  const auto near_vec = [](const genie::vec3& got, genie::vec3 want) {
    EXPECT_NEAR(got.x, want.x, 0.01f);
    EXPECT_NEAR(got.y, want.y, 0.01f);
    EXPECT_NEAR(got.z, want.z, 0.01f);
  };
  // The +x face's handle, half way up.
  drag(140.0f, 70.0f, 157.0f, 70.0f);
  near_vec(volume->size(), {97.0f, 40.0f, 60.0f});
  near_vec(volume->offset(), {8.5f, 0.0f, 0.0f});
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  near_vec(volume->size(), {80.0f, 40.0f, 60.0f});
  near_vec(volume->offset(), {});
  EXPECT_FALSE(ctx_->editor_manager->can_undo());

  // Heights snap to quarters of the 20 px cell.
  ctx_->editor_manager->set_snap_to_grid(true);
  drag(100.0f, 40.0f, 100.0f, 33.0f);
  near_vec(volume->size(), {80.0f, 40.0f, 65.0f});
  near_vec(volume->offset(), {});
  // A click does not snap.
  drag(140.0f, 67.5f, 140.0f, 67.5f);
  near_vec(volume->size(), {80.0f, 40.0f, 65.0f});

  // Hidden with its category, and while playing.
  ctx_->editor_manager->set_gizmo_category_visible("Cull Volumes", false);
  show(kTop, genie::transform_tool::none);
  EXPECT_FALSE(drawn(IM_COL32(255, 110, 110, 255)));
}

TEST_F(GizmoTest, TheCullVolumePreviewHidesFromDrawingAndClicks) {
  auto holder = genie::object::create("Volume");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  holder->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto volume = dynamic::instantiate<genie::cull_volume_component>("genie"_key, "CullVolumeComponent"_key);
  holder->set_component("CullVolumeComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(volume)});
  ctx_->scene_manager->find("GizmoScene"_key)->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    l.add_object("Volume"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(holder)});
  });
  ctx_->editor_manager->set_gizmo_category_visible("Cull Volumes", false); // no icon in the way
  const auto click = [&] {
    ctx_->editor_manager->clear_selection();
    frame(local_to_screen(kPivotX, kPivotY), false);
    frame(local_to_screen(kPivotX, kPivotY), true);
    frame(local_to_screen(kPivotX, kPivotY), false);
    return ctx_->editor_manager->current_selection().has_value();
  };
  frame(ImVec2(-1.0f, -1.0f));
  EXPECT_FALSE(ctx_->editor_manager->cull_preview());
  EXPECT_TRUE(click());
  ctx_->editor_manager->set_cull_preview(true);
  EXPECT_FALSE(click());
  (*volume)["enabled"_key] = false; // at once: the preview has no fades
  EXPECT_TRUE(click());
}

TEST_F(ViewGizmoTest, TheNearRadiusOfAViewerLiesOnTheGround) {
  auto viewer = dynamic::instantiate<genie::vision_component>("genie"_key, "VisionComponent"_key);
  (*viewer)["range"_key] = 20.0f;
  (*viewer)["near_radius"_key] = 40.0f;
  object_a().set_component("VisionComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(viewer)});
  constexpr ImU32 kRange = IM_COL32(120, 200, 255, 255);
  show(kTop, genie::transform_tool::none);
  expect_box(drawn(kRange), 60, 60, 140, 140);
  show(kIsometric, genie::transform_tool::none);
  expect_box(drawn(kRange), 60, 80, 140, 120);
}

// ── Shapes (spec/74_shapes/DESIGN.md section 5.1) ────────────────────────────

class ShapeGizmoViewTest : public ViewGizmoTest {
 protected:
  static constexpr ImU32 kTriggerColor = IM_COL32(0x3C, 0xE6, 0xE6, 255);
  static constexpr ImU32 kBodyColor = IM_COL32(0x50, 0xE6, 0x6E, 255);

  genie::trigger_component& add_trigger(const genie::shape_params& shape) {
    auto trigger = dynamic::instantiate<genie::trigger_component>("genie"_key, "TriggerComponent"_key);
    object_a().set_component("TriggerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(trigger)});
    genie::write_shape(*trigger, shape);
    ctx_->editor_manager->enter_edit_mode(*ctx_);
    return *trigger;
  }
  static const genie::shape_params& shape_of(const genie::shaped_component& c) { return c.shape().params(); }
  void alt(bool down) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, down); }

  static void expect_shape(const genie::shaped_component& c, genie::vec2 offset, float width, float height) {
    EXPECT_NEAR(shape_of(c).offset.x, offset.x, 0.05f);
    EXPECT_NEAR(shape_of(c).offset.y, offset.y, 0.05f);
    EXPECT_NEAR(shape_of(c).width, width, 0.05f);
    EXPECT_NEAR(shape_of(c).height, height, 0.05f);
  }
};

/// A component as a project extension writes it: fields by one call, no
/// editor code.
class test_zone_component : public genie::shaped_component {
 public:
  explicit test_zone_component(dynamic&& base) : shaped_component(std::move(base)) {}
};

const genie::shape_params kTriggerBox{.kind = genie::shape_kind::box, .width = 120.0f, .height = 80.0f};

TEST_F(ShapeGizmoViewTest, AnExtensionsComponentHasTheGizmoByRegistrationAlone) {
  auto proto = dynamic_ptr{"TestZoneComponent"_rkey, {}};
  genie::register_shape_fields(*proto,
      {.kinds = {genie::shape_kind::circle}, .default_shape = "Circle", .radius = 40.0f, .color = 0x123456});
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<test_zone_component>("genie"_key, "TestZoneComponent"_key));
  object_a().set_component("TestZoneComponent"_key, dynamic::create_instance("genie"_key, "TestZoneComponent"_key));
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  show(kTop, genie::transform_tool::none);
  expect_box(drawn(IM_COL32(0x12, 0x34, 0x56, 255)), 54, 54, 146, 146, 8.0f);
  drag(140.0f, 100.0f, 155.0f, 100.0f);
  const auto& zone = *static_cast<test_zone_component*>(object_a().find_component("TestZoneComponent"_key));
  EXPECT_NEAR(shape_of(zone).radius, 55.0f, 0.1f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(shape_of(zone).radius, 40.0f);
}

TEST_F(ShapeGizmoViewTest, DraggingASideIsOneUndoStep) {
  auto& trigger = add_trigger(kTriggerBox);
  show(kTop, genie::transform_tool::none);
  expect_box(drawn(kTriggerColor), 34, 54, 166, 146, 3.0f);
  drag(160.0f, 100.0f, 180.0f, 90.0f);
  expect_shape(trigger, {10.0f, 0.0f}, 140.0f, 80.0f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  expect_shape(trigger, {}, 120.0f, 80.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  // A click changes nothing, also where it would snap.
  ctx_->editor_manager->set_snap_to_grid(true);
  drag(162.0f, 101.0f, 162.0f, 101.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  // Half cells of 20, in the scene's plane: the side goes to x = 70.
  drag(160.0f, 100.0f, 173.0f, 100.0f);
  expect_shape(trigger, {5.0f, 0.0f}, 130.0f, 80.0f);
}

TEST_F(ShapeGizmoViewTest, AltKeepsTheCentreAndEscapeTheShape) {
  auto& trigger = add_trigger(kTriggerBox);
  show(kTop, genie::transform_tool::none);
  alt(true);
  drag(160.0f, 140.0f, 170.0f, 145.0f);
  alt(false);
  expect_shape(trigger, {}, 140.0f, 90.0f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));

  frame(local_to_screen(160.0f, 100.0f));
  frame(local_to_screen(160.0f, 100.0f), true);
  frame(local_to_screen(190.0f, 100.0f), true);
  expect_shape(trigger, {15.0f, 0.0f}, 150.0f, 80.0f);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
  frame(local_to_screen(190.0f, 100.0f), true);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
  frame(local_to_screen(195.0f, 100.0f), true);
  frame(local_to_screen(195.0f, 100.0f));
  expect_shape(trigger, {}, 120.0f, 80.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(ShapeGizmoViewTest, AHandleFollowsThePointerOnATurnedMirroredObject) {
  auto& trigger = add_trigger({.kind = genie::shape_kind::box, .width = 60.0f, .height = 20.0f});
  pose()->set_rotation(static_cast<float>(M_PI) * 0.5f);
  pose()->set_scale(-2.0f, 1.0f);
  for (const int32_t view : {kTop, kIsometric}) {
    SCOPED_TRACE(view);
    genie::write_shape(trigger, {.kind = genie::shape_kind::box, .width = 60.0f, .height = 20.0f});
    show(view, genie::transform_tool::none);
    // The +x side is at (0, -60) on the ground.
    const float x = view == kTop ? 100.0f : 100.0f + 60.0f * 0.7071f;
    const float y = view == kTop ? 40.0f : 100.0f - 30.0f * 0.7071f;
    const float dx = view == kTop ? 0.0f : 14.142f, dy = view == kTop ? -20.0f : -7.071f; // 20 units of ground
    drag(x, y, x + dx, y + dy);
    EXPECT_NEAR(shape_of(trigger).width, 70.0f, 0.5f);
    EXPECT_NEAR(shape_of(trigger).offset.x, 5.0f, 0.3f);
    EXPECT_NEAR(shape_of(trigger).height, 20.0f, 0.01f);
  }
}

TEST_F(ShapeGizmoViewTest, AShapeStandsInAVerticalScene) {
  (*ctx_->scene_manager->find("GizmoScene"_key))["physics_plane"_key] = "Vertical"_key;
  auto& trigger = add_trigger(kTriggerBox);
  show(kSideNorth, genie::transform_tool::none);
  expect_box(drawn(kTriggerColor), 34, 54, 166, 146, 3.0f);
  drag(100.0f, 60.0f, 100.0f, 50.0f);
  expect_shape(trigger, {0.0f, -5.0f}, 120.0f, 90.0f);
}

TEST_F(ShapeGizmoViewTest, PointsAreAddedAndRemoved) {
  auto& trigger = add_trigger({.kind = genie::shape_kind::polygon,
      .points = {{-60.0f, -40.0f}, {60.0f, -40.0f}, {60.0f, 40.0f}, {-60.0f, 40.0f}}});
  show(kTop, genie::transform_tool::none);
  drag(100.0f, 60.0f, 100.0f, 80.0f); // the middle of the upper side
  ASSERT_EQ(shape_of(trigger).points.size(), 5u);
  EXPECT_NEAR(shape_of(trigger).points[1].y, -20.0f, 0.05f);
  EXPECT_EQ(ctx_->editor_manager->undo_description(), "Add shape point");
  alt(true);
  drag(160.0f, 140.0f, 160.0f, 140.0f);
  alt(false);
  ASSERT_EQ(shape_of(trigger).points.size(), 4u);
  EXPECT_NEAR(shape_of(trigger).points[3].x, -60.0f, 0.05f);
  // Crossed, it is drawn red.
  EXPECT_FALSE(drawn(IM_COL32(255, 60, 60, 255)));
  genie::write_shape(trigger, {.kind = genie::shape_kind::polygon,
                                  .points = {{-60.0f, -40.0f}, {60.0f, 40.0f}, {60.0f, -40.0f}, {-60.0f, 40.0f}}});
  EXPECT_TRUE(drawn(IM_COL32(255, 60, 60, 255)));
}

TEST_F(ShapeGizmoViewTest, APathStartsAtItsObjectAndStaysWhereItIsAnchored) {
  constexpr ImU32 kPath = IM_COL32(0xFF, 0x78, 0xB4, 255);
  auto path = dynamic::instantiate<genie::path_follower_component>("genie"_key, "PathFollowerComponent"_key);
  object_a().set_component("PathFollowerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(path)});
  genie::write_shape(*path, {.kind = genie::shape_kind::line, .points = {{0.0f, 0.0f}, {60.0f, 0.0f}}});
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  show(kTop, genie::transform_tool::none);
  drag(160.0f, 100.0f, 170.0f, 130.0f);
  ASSERT_EQ(shape_of(*path).points.size(), 2u);
  EXPECT_NEAR(shape_of(*path).points[1].x, 70.0f, 0.05f);
  EXPECT_NEAR(shape_of(*path).points[1].y, 30.0f, 0.05f);
  EXPECT_EQ(shape_of(*path).points[0].x, 0.0f);
  drag(100.0f, 100.0f, 80.0f, 80.0f); // no handle at the object
  EXPECT_EQ(shape_of(*path).points[0].x, 0.0f);
  drag(80.0f, 80.0f, 100.0f, 100.0f); // it panned the view

  // Moved by hand it takes the path along, started it does not.
  ASSERT_TRUE(drawn(kPath));
  pose()->set_position(-60.0f, 0.0f);
  const float before = drawn(kPath)->max.x;
  EXPECT_NEAR(before, 110.0f, 10.0f);
  path->ensure_anchor();
  pose()->set_position(0.0f, 0.0f);
  EXPECT_NEAR(drawn(kPath)->max.x, before, 0.1f);
}

TEST_F(ShapeGizmoViewTest, OneOfSeveralShapesHasTheHandles) {
  auto& trigger = add_trigger(kTriggerBox);
  auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  object_a().set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(body)});
  genie::write_shape(*body, {.kind = genie::shape_kind::box, .width = 60.0f, .height = 60.0f});
  ctx_->editor_manager->set_active_shape("TriggerComponent"_key);
  show(kTop, genie::transform_tool::none);
  drag(130.0f, 100.0f, 130.0f, 100.0f); // the body's outline, not in a handle's place
  EXPECT_EQ(ctx_->editor_manager->active_shape(), "RigidbodyComponent"_key);
  drag(130.0f, 100.0f, 140.0f, 100.0f);
  EXPECT_NEAR(shape_of(*body).width, 70.0f, 0.05f);
  expect_shape(trigger, {}, 120.0f, 80.0f);

  // Hidden with its category: the other one is left.
  ctx_->editor_manager->set_gizmo_category_visible("Colliders", false);
  EXPECT_FALSE(drawn(kBodyColor));
  drag(160.0f, 100.0f, 170.0f, 100.0f);
  EXPECT_NEAR(shape_of(trigger).width, 130.0f, 0.05f);
  // A body shaped by its sprite has nothing to drag.
  ctx_->editor_manager->set_gizmo_category_visible("Colliders", true);
  (*body)["shape"_key] = "Sprite"_key;
  EXPECT_FALSE(drawn(kBodyColor));
}

TEST_F(ShapeGizmoViewTest, TheMoveGizmoWinsOverAHandleBelowIt) {
  // The +x side lies on the tip of the move gizmo's x arm.
  auto& trigger = add_trigger({.kind = genie::shape_kind::box, .width = 2.0f * kArmLen, .height = 80.0f});
  show(kTop, genie::transform_tool::move);
  drag(kPivotX + kArmLen, kPivotY, kPivotX + kArmLen + 20.0f, kPivotY);
  EXPECT_NEAR(pose_position().x, 20.0f, 0.05f);
  expect_shape(trigger, {}, 2.0f * kArmLen, 80.0f);
}

TEST_F(ShapeGizmoViewTest, NoneWhilePlayingOrOnALockedLayer) {
  add_trigger(kTriggerBox);
  show(kTop, genie::transform_tool::none);
  EXPECT_TRUE(drawn(kTriggerColor));
  ctx_->scene_manager->find("GizmoScene"_key)->for_each_layer_ordered([](bison::key_t, genie::layer& lyr) {
    lyr["locked"_key] = true;
  });
  EXPECT_FALSE(drawn(kTriggerColor));
}

// -- Particle gizmos (spec/73_particle_shapes section 3) ---------------------

class ParticleGizmoViewTest : public ShapeGizmoViewTest {
 protected:
  static constexpr ImU32 kAttractorColor = IM_COL32(0xC8, 0x82, 0xFF, 255);

  /// Adds the component; an 84 pixel arrow ends at (184, 100) in the top view.
  genie::component& add(bison::key_t klass) {
    object_a().set_component(klass, dynamic::create_instance("genie"_key, klass));
    ctx_->editor_manager->enter_edit_mode(*ctx_);
    show(kTop, genie::transform_tool::none);
    return *object_a().find_component(klass);
  }
  void snap(bool on) { ctx_->editor_manager->set_snap_to_grid(on); }
  static genie::vec2 pair_of(const genie::component& c, bison::key_t name) {
    const auto v = c.get_as<std::vector<float>>(name, {0.0f, 0.0f});
    return {v.at(0), v.at(1)};
  }
};

TEST_F(ParticleGizmoViewTest, TheSpreadOfAnEmitterIsOneUndoStep) {
  auto& emitter = add("ParticleEmitterComponent"_key);
  const auto spread = [&] { return emitter.get_as<float>("initial_direction_spread_degrees"_key, -1.0f); };
  drag(184.0f, 100.0f, 100.0f, 140.0f);
  EXPECT_NEAR(spread(), 180.0f, 1.0f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(spread(), 0.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  drag(184.0f, 100.0f, 184.0f, 100.0f); // a click
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  snap(true);
  drag(184.0f, 100.0f, 178.0f, 132.0f); // about 2 x 22.6 degrees
  EXPECT_EQ(spread(), 45.0f);
}

TEST_F(ParticleGizmoViewTest, TheArrowOfWindSetsItsDirection) {
  auto& wind = add("ParticleForceFieldComponent"_key);
  drag(184.0f, 100.0f, 100.0f, 150.0f);
  EXPECT_NEAR(pair_of(wind, "direction"_key).x, 0.0f, 0.01f);
  EXPECT_NEAR(pair_of(wind, "direction"_key).y, 1.0f, 0.01f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(pair_of(wind, "direction"_key).x, 1.0f);
  // In the object's space a drag still goes where the pointer is.
  wind["direction_space"_key] = "Local"_key;
  pose()->set_rotation(static_cast<float>(M_PI) * 0.5f);
  snap(true);
  drag(100.0f, 184.0f, 161.0f, 103.0f);
  EXPECT_NEAR(pair_of(wind, "direction"_key).x, 0.0f, 1e-3f);
  EXPECT_NEAR(pair_of(wind, "direction"_key).y, -1.0f, 1e-3f);
}

TEST_F(ParticleGizmoViewTest, TheReachOfAnAttractorIsDraggedAndDrawn) {
  auto& attractor = add("ParticleAttractorComponent"_key);
  attractor["falloff_radius"_key] = 50.0f;
  show(kTop, genie::transform_tool::none);
  expect_box(drawn((kAttractorColor & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 150)), 50, 50, 150, 150, 3.0f);
  drag(150.0f, 100.0f, 170.0f, 90.0f);
  EXPECT_NEAR(attractor.get_as<float>("falloff_radius"_key, 0.0f), 70.0f, 0.1f);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(attractor.get_as<float>("falloff_radius"_key, 0.0f), 50.0f);
  // Escape puts it back.
  frame(local_to_screen(150.0f, 100.0f));
  frame(local_to_screen(150.0f, 100.0f), true);
  frame(local_to_screen(190.0f, 100.0f), true);
  EXPECT_NEAR(attractor.get_as<float>("falloff_radius"_key, 0.0f), 90.0f, 0.1f);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
  frame(local_to_screen(190.0f, 100.0f), true);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
  frame(local_to_screen(190.0f, 100.0f));
  EXPECT_EQ(attractor.get_as<float>("falloff_radius"_key, 0.0f), 50.0f);
}

TEST_F(ViewGizmoTest, NavigationCellsShowEdgeOnFromTheSide) {
  auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  object_a().set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(body)});
  auto sc = ctx_->scene_manager->find("GizmoScene"_key);
  ctx_->nav_manager->bake(*sc, genie::nav_bake_params_from_scene(*sc));
  ctx_->editor_manager->set_show_nav_overlay(true);
  for (const int32_t view : {kSideNorth, kSideEast}) {
    SCOPED_TRACE(view);
    show(view, genie::transform_tool::none);
    const auto got = drawn(IM_COL32(60, 200, 90, 70));
    ASSERT_TRUE(got);
    EXPECT_GT(got->max.x - got->min.x, 40.0f);
    EXPECT_NEAR(got->min.y, 100.0f, 4.0f); // a 3 px line
    EXPECT_GT(got->max.y - got->min.y, 2.5f); // not the fringe of a quad without area
    EXPECT_NEAR(got->max.y, 100.0f, 4.0f);
  }
}

TEST_F(ViewGizmoTest, PanningInSketchModeFromTheSideMovesTheCameraAcrossAndInHeight) {
  show(kSideNorth, genie::transform_tool::none);
  ctx_->editor_manager->set_sketch_mode(true);
  auto middle = [&](ImVec2 at, bool down) {
    ImGui::GetIO().MouseDown[ImGuiMouseButton_Middle] = down;
    frame(at);
  };
  middle(local_to_screen(100.0f, 100.0f), false);
  middle(local_to_screen(100.0f, 100.0f), true);
  middle(local_to_screen(80.0f, 130.0f), true);
  middle(local_to_screen(80.0f, 130.0f), false);
  EXPECT_NEAR(vp_camera_position().x, 20.0f, 0.01f);
  EXPECT_NEAR(vp_camera_position().y, 0.0f, 0.01f);
  EXPECT_NEAR(vp_->get_as<float>("camera_height"_key, 0.0f), 30.0f, 0.01f);
}

// Sketch mode in the Scene views (spec/32_sketch_layer DESIGN 3.1a, 6).
class ViewSketchTest : public ViewGizmoTest {
 protected:
  void SetUp() override {
    ViewGizmoTest::SetUp();
    em().enter_edit_mode(*ctx_);
    em().set_active_scene("GizmoScene"_key);
    em().set_sketch_mode(true);
    em().sketch().style().stroke_color = {1.0f, 0.0f, 1.0f, 1.0f};
    em().sketch().style().roughness = 0;
    sketch_ = genie::create_sketch_layer(*scene(), "Plan");
    (*sketch_)["opacity"_key] = 1.0f;
  }
  genie::editor_manager& em() { return *ctx_->editor_manager; }
  genie::scene_ptr scene() { return ctx_->scene_manager->find("GizmoScene"_key); }

  // Drags out a rectangle in @p view between two viewport points.
  void draw_rectangle(int32_t view, float x0, float y0, float x1, float y1) {
    show(view, genie::transform_tool::none);
    em().set_sketch_mode(true);
    em().sketch().set_tool(genie::sketch_tool_kind::rectangle);
    for (int i = 0; i < 30; ++i) // longer than a double click
      frame(ImVec2(-1.0f, -1.0f));
    drag(x0, y0, x1, y1);
  }

  static constexpr ImU32 kInk = IM_COL32(255, 0, 255, 255);
  genie::sketch_layer* sketch_ = nullptr;
};

TEST_F(ViewSketchTest, EveryViewDrawsTheRectangleDraggedInIt) {
  for (const int32_t view : {kTop, kSideNorth, kSideEast}) {
    SCOPED_TRACE(view);
    sketch_ = genie::create_sketch_layer(*scene(), "S" + std::to_string(view));
    (*sketch_)["opacity"_key] = 1.0f;
    sketch_->set_plane(genie::sketch_plane_for(em(), *scene(),
        genie::sketch_view_for(em().scene_view_pitch(view), em().view_direction(view))));
    (*scene())["active_sketch"_key] = sketch_->get_as<std::string>("name"_key, "");
    draw_rectangle(view, 60.0f, 50.0f, 140.0f, 90.0f);
    ASSERT_EQ(sketch_->element_count(), 1u);
    frame(ImVec2(-1.0f, -1.0f));
    expect_box(drawn(kInk), 60, 50, 140, 90, 3.0f); // half the stroke and its fringe
    (*sketch_)["visible"_key] = false;
  }
}

TEST_F(ViewSketchTest, AnEmptySketchTurnsToTheViewItIsFirstDrawnIn) {
  em().set_tile_slice(genie::tile_axis::row, 3);
  draw_rectangle(kSideNorth, 60.0f, 50.0f, 140.0f, 90.0f);
  EXPECT_EQ(sketch_->plane().view, genie::sketch_view::north);
  EXPECT_FLOAT_EQ(sketch_->plane().depth, 70.0f); // cells of 20
  ASSERT_EQ(sketch_->element_count(), 1u);
  const genie::rect box = genie::shape_bounds(sketch_->elements()[0]->to_shape());
  EXPECT_NEAR(box.min.x, -40.0f, 1.0f); // world x
  EXPECT_NEAR(box.max.y, -10.0f, 1.0f); // 10 units above the ground
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_FALSE(sketch_->plane().standing());
}

TEST_F(ViewSketchTest, ASketchSeenEdgeOnIsNeitherShownNorDrawnOn) {
  draw_rectangle(kTop, 60.0f, 50.0f, 140.0f, 90.0f);
  ASSERT_EQ(sketch_->element_count(), 1u);
  draw_rectangle(kSideNorth, 60.0f, 50.0f, 140.0f, 90.0f);
  EXPECT_EQ(sketch_->element_count(), 1u);
  EXPECT_FALSE(sketch_->plane().standing());
  EXPECT_FALSE(drawn(kInk));
  // The view says why, within its 200 x 200 image.
  constexpr ImU32 kHintBackground = IM_COL32(20, 20, 20, 200);
  const auto hint = drawn(kHintBackground);
  ASSERT_TRUE(hint);
  EXPECT_GE(hint->min.x, 0.0f);
  EXPECT_LE(hint->max.x, 200.0f);
  EXPECT_LE(hint->max.y, 200.0f);
  // The isometric view looks at the ground too: twice as wide as high, plus
  // the stroke's mitred tips at the diamond's corners.
  show(kIsometric, genie::transform_tool::none);
  EXPECT_FALSE(drawn(kHintBackground));
  const auto got = drawn(kInk);
  ASSERT_TRUE(got);
  EXPECT_NEAR(got->max.x - got->min.x, 120.0f * 0.7071f + 8.9f, 1.0f);
  EXPECT_NEAR(got->max.y - got->min.y, 60.0f * 0.7071f + 4.5f, 1.0f);
}

TEST_F(ViewSketchTest, SelectingAndMovingWorksOnAStandingSketch) {
  sketch_->set_plane({genie::sketch_view::east, 0.0f});
  draw_rectangle(kSideEast, 60.0f, 50.0f, 140.0f, 90.0f);
  em().sketch().set_tool(genie::sketch_tool_kind::select);
  const genie::vec2 before = genie::shape_center(sketch_->elements()[0]->to_shape());
  drag(100.0f, 50.0f, 120.0f, 20.0f);
  const genie::vec2 moved = genie::shape_center(sketch_->elements()[0]->to_shape()) - before;
  EXPECT_NEAR(moved.x, 20.0f, 0.5f);
  EXPECT_NEAR(moved.y, -30.0f, 0.5f);
}

TEST_F(BoneToolTest, DraggingTheRootJointFromTheSideMovesItAcrossAndInHeight) {
  (*vp_)["view"_key] = int32_t{1};
  drag(kPivotX, kPivotY, kPivotX + 20.0f, kPivotY - 10.0f);
  EXPECT_NEAR(pose_position().x, 20.0f, 0.01f);
  EXPECT_NEAR(pose_position().y, 0.0f, 0.01f);
  EXPECT_NEAR(pose()->z(), 10.0f, 0.01f);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_NEAR(pose()->z(), 0.0f, 0.01f);
}

TEST_F(BoneToolTest, RotatingABoneKeepsTheRootsHeightOnUndo) {
  pose()->set_z(15.0f);
  drag(kPivotX + 60.0f, kPivotY - 15.0f, kPivotX, kPivotY + 60.0f);
  EXPECT_NEAR(pose()->get_as<float>("rotation"_key, 0.0f), 1.5707963f, 1e-3f);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_NEAR(pose()->z(), 15.0f, 0.01f);
}
