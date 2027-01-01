// MIT License © 2026 Binary Dice Games
//
// CurveEditor render/drag tests (milestone (g), spec/19_particles/DESIGN.md):
// drives render_curve_editor() across several simulated ImGui frames with a
// real ImGuiIO mouse state (click/drag/release), the exact technique
// test_transform_gizmo.cpp uses for the transform gizmo -- curve_drag_state
// is internal-linkage (anonymous namespace, genie_ui_renderer.cpp) exactly
// like gizmo_drag_state is, so it's exercised the same indirect way: through
// the externally-linked render function, not by naming the type directly.
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/math/field_array_view.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <cmath>
#include <vector>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

// Same minimal test seam test_transform_gizmo.cpp uses -- render_curve_editor()
// never touches begin_render_target()/flush_draw_list() either (it draws via
// ImGui::GetWindowDrawList() directly), so only a concrete imgui_renderer is
// needed, not a capturing one.
class mock_scene_renderer : public wish::imgui_renderer {
 public:
  ImTextureID begin_render_target(int, int) override {
    return ImTextureID{0xBEEF};
  }
  void end_render_target() override {}
  void flush_draw_list(ImDrawList&, int, int) override {}
};

class CurveEditorTest : public test::GenieSessionTest {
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
    io.MousePos = ImVec2(-1.0f, -1.0f);

    // One object with a ParticleEmitterComponent, "frame_curve" pre-seeded
    // with 2 keyframes: (time=0, frame=0) and (time=2, frame=3) -- a single
    // value channel (frame_curve's ParticleCurve attribute has
    // value_components=1), simplest case to hit-test.
    auto obj = genie::object::create("Emitter");
    object_id_ = obj->get_as<bison::key_t>("id"_key, bison::key_t{});
    auto emitter =
        dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    genie::vec2_array_view frame_curve_view((*emitter)["frame_curve"_key]);
    frame_curve_view.push_back(genie::vec2{0.0f, 0.0f});
    frame_curve_view.push_back(genie::vec2{2.0f, 3.0f});
    obj->set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter)});

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("curve_editor_scene.bin", ctx_->resource_dir);
    scene_ = ctx_->scene_manager->load("curve_editor_scene.bin", "CurveEditorScene"_key);
    ASSERT_NE(scene_, nullptr);

    ctx_->editor_manager->select(genie::object_ref{"CurveEditorScene"_key, object_id_});

    // Mirrors what Inspector::build_field_widget() stamps for a
    // ParticleCurve-tagged field (src/editor/inspector_window.cpp) --
    // constructed directly here rather than through the whole Inspector, to
    // keep this a targeted render/drag test.
    widget_ = dynamic::instantiate<wish::ui_element>("wish"_key, "CurveEditor"_key);
    (*widget_)["keyframes"_key] = std::vector<float>{0.0f, 0.0f, 2.0f, 3.0f};
    (*widget_)["value_components"_key] = int32_t{1};
    (*widget_)["stride"_key] = int32_t{2};
    (*widget_)["interpolation"_key] = "Step"_key;
    (*widget_)["domain_max"_key] = 5.0f;
    (*widget_)["value_min"_key] = 0.0f;
    (*widget_)["value_max"_key] = 16.0f;
    (*widget_)["target_component_class"_key] = "ParticleEmitterComponent"_key;
    (*widget_)["target_field"_key] = "frame_curve"_key;
    (*widget_)["width"_key] = 240.0f;
    (*widget_)["height"_key] = 120.0f;
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_ctx_);
    imgui_ctx_ = nullptr;
    test::GenieSessionTest::TearDown();
  }

  // Same frame-driving shape as test_transform_gizmo.cpp's frame(): a hover
  // frame must precede a click frame (see that file's comment on why
  // IsItemHovered() needs one prior settled frame).
  void frame(ImVec2 mouse_pos, bool left_down = false) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = mouse_pos;
    io.MouseDown[ImGuiMouseButton_Left] = left_down;

    ImGui::NewFrame();
    ImGui::Begin(
        "TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_curve_editor(renderer_, *widget_, *ctx_);
    item_min_ = ImGui::GetItemRectMin();
    ImGui::End();
    ImGui::EndFrame();
  }

  // (0,0,16) plot bounds: node 0 (time=0, value=0) sits at the plot's
  // bottom-left corner -- render_curve_editor()'s value_to_y() maps
  // value_min to the plot's bottom edge. Nudged 2px inward on each axis so
  // the click point is strictly inside the Dummy item's rect (not exactly
  // on its boundary, which IsItemHovered() can treat ambiguously) while
  // staying well within the node's own hit radius (6px).
  ImVec2 node0_screen() const {
    return ImVec2(item_min_.x + 2.0f, item_min_.y + 120.0f - 2.0f);
  }

  float node0_frame_value() const {
    auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"CurveEditorScene"_key, object_id_});
    auto* emitter = obj ? dynamic_cast<genie::particle_emitter_component*>(obj->find_component("ParticleEmitterComponent"_key)) : nullptr;
    if (!emitter)
      return -1.0f;
    genie::vec2_array_view view((*emitter)["frame_curve"_key]);
    return view.empty() ? -1.0f : view[0].y;
  }

  ImGuiContext* imgui_ctx_ = nullptr;
  mock_scene_renderer renderer_;
  bison::key_t object_id_;
  genie::scene_ptr scene_;
  wish::ui_element_ptr widget_;
  ImVec2 item_min_{};
};

} // namespace

TEST_F(CurveEditorTest, ClickDragKeyframeNodeUpdatesValueLiveAndCommitsOnRelease) {
  frame(ImVec2(-1.0f, -1.0f)); // settle -- captures item_min_.
  frame(node0_screen(), false);              // hover node 0 (frame 1)
  frame(node0_screen(), false);              // hover node 0 (frame 2 -- let layout settle)
  frame(node0_screen(), /*left_down=*/true); // click it

  // Drag up by 40px (higher value): value_to_y()'s inverse maps this to a
  // higher frame_index than the starting 0.
  ImVec2 dragged{node0_screen().x, node0_screen().y - 40.0f};
  frame(dragged, /*left_down=*/true);

  // Live feedback: the widget's own "keyframes" field already reflects the
  // drag, before any commit -- expected value from the same formula
  // render_curve_editor() itself uses (value_min=0, value_max=16, height=120),
  // applied to the actual pixel distance from the plot's bottom edge
  // (item_min_.y + 120) to `dragged`, not just the 40px drag delta --
  // node0_screen() itself starts 2px above that edge (see its own comment).
  float expected = ((item_min_.y + 120.0f - dragged.y) / 120.0f) * 16.0f;
  auto live_keyframes = widget_->get_as<std::vector<float>>("keyframes"_key, {});
  ASSERT_EQ(live_keyframes.size(), 4u);
  EXPECT_NEAR(live_keyframes[1], expected, 0.05f);

  // No commit yet -- releasing is what commits.
  EXPECT_FALSE(ctx_->editor_manager->can_undo());

  frame(dragged, /*left_down=*/false); // release
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
  EXPECT_NEAR(node0_frame_value(), expected, 0.05f);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(node0_frame_value(), 0.0f);
}

TEST_F(CurveEditorTest, ClickReleaseWithNoMovementDoesNotCreateAnUndoEntry) {
  frame(ImVec2(-1.0f, -1.0f));
  frame(node0_screen(), false);
  frame(node0_screen(), /*left_down=*/true);
  frame(node0_screen(), /*left_down=*/false); // release at the same position

  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FLOAT_EQ(node0_frame_value(), 0.0f);
}

TEST_F(CurveEditorTest, ClickOutsideAnyNodeDoesNotStartADrag) {
  frame(ImVec2(-1.0f, -1.0f));
  ImVec2 empty_area(item_min_.x + 200.0f, item_min_.y + 10.0f);
  frame(empty_area, false);
  frame(empty_area, /*left_down=*/true);
  frame(ImVec2(empty_area.x + 20.0f, empty_area.y + 20.0f), /*left_down=*/true);
  frame(ImVec2(empty_area.x + 20.0f, empty_area.y + 20.0f), /*left_down=*/false);

  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FLOAT_EQ(node0_frame_value(), 0.0f);
}

TEST_F(CurveEditorTest, DoubleClickAddsAKeyAndAltClickRemovesIt) {
  frame(ImVec2(-1.0f, -1.0f));
  const auto keys = [&] { return widget_->get_as<std::vector<float>>("keyframes"_key, {}); };
  const ImVec2 at(item_min_.x + 144.0f, item_min_.y + 30.0f); // 3 s, 12
  for (const bool down : {false, false, true, false, true, false})
    frame(at, down);
  ASSERT_EQ(keys().size(), 6u);
  EXPECT_NEAR(keys()[4], 3.0f, 0.01f);
  EXPECT_NEAR(keys()[5], 12.0f, 0.01f);
  ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, true);
  for (const bool down : {false, true, false})
    frame(at, down);
  ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, false);
  EXPECT_EQ(keys().size(), 4u);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FALSE(ctx_->editor_manager->can_undo());

  // An empty curve of four channels starts as no change.
  (*widget_)["keyframes"_key] = std::vector<float>{};
  (*widget_)["value_components"_key] = int32_t{4};
  (*widget_)["stride"_key] = int32_t{5};
  (*widget_)["target_field"_key] = "tint_curve"_key;
  ImGui::GetIO().DeltaTime = 1.0f; // not a third click
  frame(at);
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  for (const bool down : {true, false, true, false})
    frame(at, down);
  ASSERT_EQ(keys().size(), 5u);
  EXPECT_EQ(keys()[4], 1.0f);
}
