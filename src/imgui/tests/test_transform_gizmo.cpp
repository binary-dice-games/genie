// MIT License © 2026 Binary Dice Games
//
// Transform gizmo tests (iteration 3, src/editor/DESIGN.md): drives
// render_viewport_forward() across several simulated ImGui frames with a
// real ImGuiIO mouse state (click/drag/release), the same technique
// test_genie_ui_renderer.cpp uses for a single frame -- exercising the
// gizmo's hit-testing, live drag math, and undo-commit end-to-end. Kept in
// its own file with its own small mock renderer (mirrors
// test_genie_ui_renderer_deferred.cpp's "decoupled test doubles" rationale)
// rather than extending test_genie_ui_renderer.cpp's suite.
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <imgui.h>

#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;

namespace {

// Mirrors test_genie_ui_renderer.cpp's tracking_server -- duplicated rather
// than shared, per this file's own header comment.
class tracking_server : public genie::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : genie::server(t, std::move(r)) {}

  std::mutex mtx;
  std::vector<genie::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    genie::server::on_session_created(s);
    std::lock_guard<std::mutex> lk(mtx);
    sessions.push_back(&static_cast<genie::context&>(s));
  }
};

// A minimal test seam: the gizmo overlay never touches begin_render_target()/
// flush_draw_list() (it draws via ImGui::GetWindowDrawList() directly), so
// this only needs to report offscreen-render-target support via a non-null
// fake handle -- unlike test_genie_ui_renderer.cpp's mock_scene_renderer, it
// doesn't need to capture the scene draw list at all.
class mock_scene_renderer : public wish::imgui_renderer {
 public:
  ImTextureID begin_render_target(int, int) override {
    return ImTextureID{0xBEEF};
  }
  void end_render_target() override {}
  void flush_draw_list(ImDrawList&, int, int) override {}
};

class GizmoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ctx_ = nullptr;
    srv_ = std::make_unique<tracking_server>(transport_, std::make_unique<wish::null_renderer>());
    srv_->start();
    client_ = std::make_unique<client>(transport_.connect());
    client_->connect();
    {
      std::lock_guard<std::mutex> lk(srv_->mtx);
      ASSERT_EQ(srv_->sessions.size(), 1u);
      ctx_ = srv_->sessions[0];
    }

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

    // A single object "A" at the world origin, PoseComponent only -- the
    // gizmo only ever reads object::world_transform()/find_component(), it
    // never needs a MeshComponent/MaterialComponent (those only matter to
    // the scene's own quad draw loop, unrelated to gizmo drawing/dragging).
    auto obj = genie::object::create("A");
    object_id_ = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("gizmo_scene.bin", ctx_->resource_dir);
    ASSERT_NE(ctx_->scene_manager->load("gizmo_scene.bin", "GizmoScene"_key), nullptr);

    vp_ = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp_)["width"_key] = int32_t{200};
    (*vp_)["height"_key] = int32_t{200};
    (*vp_)["camera_x"_key] = 0.0f;
    (*vp_)["camera_y"_key] = 0.0f;
    (*vp_)["camera_zoom"_key] = 1.0f;
    (*vp_)["scene"_key] = std::string{"GizmoScene"};
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_ctx_);
    imgui_ctx_ = nullptr;
    client_->disconnect();
    client_.reset();
    srv_->stop();
    srv_.reset();
  }

  // Runs one simulated ImGui frame with the given mouse state, then renders
  // the Viewport -- mirrors test_genie_ui_renderer.cpp's in_frame(), plus
  // the mouse plumbing this file's tests all need.
  void frame(ImVec2 mouse_pos, bool left_down = false, bool right_down = false) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = mouse_pos;
    io.MouseDown[ImGuiMouseButton_Left] = left_down;
    io.MouseDown[ImGuiMouseButton_Right] = right_down;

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

  void select_object() {
    ctx_->editor_manager->select(genie::object_ref{"GizmoScene"_key, object_id_});
  }

  memory_server_transport transport_;
  std::unique_ptr<tracking_server> srv_;
  std::unique_ptr<client> client_;
  genie::context* ctx_ = nullptr;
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

} // namespace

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
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_x"_key, 0.0f), 30.0f);
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_y"_key, 0.0f), 10.0f);

  frame(local_to_screen(kPivotX + 30.0f, kPivotY + 10.0f), /*left_down=*/false); // release
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_x"_key, 0.0f), 30.0f);
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_y"_key, 0.0f), 10.0f);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_x"_key, 0.0f), 0.0f);
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_y"_key, 0.0f), 0.0f);
}

TEST_F(GizmoTest, ClickDragMoveXHandleConstrainsMovementToTheXAxis) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::move);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false); // hover the X-arm tip
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true); // click it
  // Drag diagonally -- only the X component should apply.
  frame(local_to_screen(kPivotX + kArmLen + 40.0f, kPivotY + 40.0f), /*left_down=*/true);
  EXPECT_NEAR(pose()->get_as<float>("position_x"_key, 0.0f), 40.0f, 0.01f);
  EXPECT_NEAR(pose()->get_as<float>("position_y"_key, 0.0f), 0.0f, 0.01f);

  frame(local_to_screen(kPivotX + kArmLen + 40.0f, kPivotY + 40.0f), /*left_down=*/false);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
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

// ── Scale ─────────────────────────────────────────────────────────────────────

TEST_F(GizmoTest, ClickDragScaleXHandleScalesOnlyTheXAxis) {
  select_object();
  ctx_->editor_manager->set_tool(genie::transform_tool::scale);

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), false);
  frame(local_to_screen(kPivotX + kArmLen, kPivotY), /*left_down=*/true); // start_axis_dist == kArmLen (60)
  frame(local_to_screen(kPivotX + kArmLen * 2.0f, kPivotY), /*left_down=*/true); // twice as far -> ratio 2.0
  EXPECT_NEAR(pose()->get_as<float>("scale_x"_key, 1.0f), 2.0f, 0.01f);
  EXPECT_NEAR(pose()->get_as<float>("scale_y"_key, 1.0f), 1.0f, 0.01f);

  frame(local_to_screen(kPivotX + kArmLen * 2.0f, kPivotY), /*left_down=*/false);
  ASSERT_TRUE(ctx_->editor_manager->can_undo());
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_NEAR(pose()->get_as<float>("scale_x"_key, 1.0f), 1.0f, 0.01f);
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
  EXPECT_NEAR(pose()->get_as<float>("scale_x"_key, 1.0f), 3.0f, 0.05f);
  EXPECT_NEAR(pose()->get_as<float>("scale_y"_key, 1.0f), 3.0f, 0.05f);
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
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_x"_key, 0.0f), 0.0f);
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_y"_key, 0.0f), 0.0f);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  // A miss must not fall through to camera panning either -- that's
  // exclusively the "Pan" tool's behavior (transform_tool::none).
  EXPECT_FLOAT_EQ(vp_->get_as<float>("camera_x"_key, 0.0f), 0.0f);
}

TEST_F(GizmoTest, NoSelectionMeansNoGizmoAndNoInteraction) {
  ctx_->editor_manager->set_tool(genie::transform_tool::move); // tool active, nothing selected

  frame(ImVec2(-1.0f, -1.0f));
  frame(local_to_screen(kPivotX, kPivotY), false);
  frame(local_to_screen(kPivotX, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY), /*left_down=*/true);
  frame(local_to_screen(kPivotX + 30.0f, kPivotY), /*left_down=*/false);
  EXPECT_FLOAT_EQ(pose()->get_as<float>("position_x"_key, 0.0f), 0.0f);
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

  EXPECT_NEAR(vp_->get_as<float>("camera_x"_key, 0.0f), -20.0f, 0.01f);
  EXPECT_NEAR(vp_->get_as<float>("camera_y"_key, 0.0f), -30.0f, 0.01f);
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

  EXPECT_FLOAT_EQ(vp_->get_as<float>("camera_x"_key, 0.0f), 0.0f);
  EXPECT_FLOAT_EQ(vp_->get_as<float>("camera_y"_key, 0.0f), 0.0f);
}
