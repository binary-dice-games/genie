// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <chrono>
#include <thread>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

// A "Demo" scene with one dynamic box (gravity pulls it along +y), driven
// through the same per-frame entry point the render loop uses.
class PlayModeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    host_.start();
    gs_ = host_.ctx;
    ASSERT_NE(gs_, nullptr);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto box = genie::object::create("Box");
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, 0.0f);
    box->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Dynamic"_key;
    box->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    lyr->add_object("box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    gs_->scene_manager->add("Demo"_key, sc);
    box_ = genie::object_ref{"Demo"_key, box->id()};
  }

  void TearDown() override {
    host_.stop();
  }

  // A few real frames, ~20 ms apart (the managers step by wall clock).
  void frames(int n) {
    for (int i = 0; i < n; ++i) {
      genie::update_session(renderer_, *gs_);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }

  float box_y() {
    auto* obj = genie::resolve_object(*gs_, box_);
    if (!obj)
      return -1e9f;
    auto* pose = obj->find_component("PoseComponent"_key);
    return static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key])).y;
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  wish::imgui_renderer renderer_;
  genie::object_ref box_{};
};

} // namespace

TEST_F(PlayModeTest, AGameWithoutTheEditorAlwaysSimulates) {
  frames(6);
  EXPECT_GT(std::abs(box_y()), 0.01f);
  EXPECT_EQ(gs_->editor_manager->current_play_state(*gs_), genie::editor_manager::play_state::playing);
}

// The render loop only draws while the session is dirty; a running simulation
// must keep it dirty so frames continue without input.
TEST_F(PlayModeTest, ASimulatingSessionStaysDirtySoFramesContinue) {
  gs_->editor_manager->play(*gs_);
  for (int i = 0; i < 5; ++i) {
    gs_->dirty.store(0);
    genie::update_session(renderer_, *gs_);
    // The render loop decrements right after update_session(): it must still
    // be positive afterwards for the next frame to be drawn.
    EXPECT_GE(gs_->dirty.load() - 1, 1) << "frame " << i;
  }
}

// Play, Pause, Step and Stop may come from an MCP client while the editor is
// idle: with no input to cause a frame, each must ask for one itself.
TEST_F(PlayModeTest, EveryStateChangeRequestsAFrame) {
  auto& em = *gs_->editor_manager;
  em.enter_edit_mode(*gs_);
  const auto requests_frame = [&](void (genie::editor_manager::*change)(genie::context&)) {
    gs_->dirty.store(0);
    (em.*change)(*gs_);
    return gs_->dirty.load() > 0;
  };
  EXPECT_TRUE(requests_frame(&genie::editor_manager::play));
  EXPECT_TRUE(requests_frame(&genie::editor_manager::pause));
  EXPECT_TRUE(requests_frame(&genie::editor_manager::step)) << "already paused";
  EXPECT_TRUE(requests_frame(&genie::editor_manager::play)) << "resume";
  EXPECT_TRUE(requests_frame(&genie::editor_manager::stop));
}

TEST_F(PlayModeTest, EditModeFreezesThePlayRunsAndStopRestores) {
  gs_->editor_manager->enter_edit_mode(*gs_);
  frames(6);
  EXPECT_FLOAT_EQ(box_y(), 0.0f) << "edit mode: physics does not step";

  gs_->editor_manager->play(*gs_);
  frames(8);
  const float played = box_y();
  EXPECT_GT(std::abs(played), 0.01f) << "playing: the box falls";

  gs_->editor_manager->pause(*gs_);
  frames(1); // the frame the pause lands on
  const float paused_at = box_y();
  frames(6);
  EXPECT_FLOAT_EQ(box_y(), paused_at) << "paused: frozen";

  gs_->editor_manager->stop(*gs_);
  EXPECT_FLOAT_EQ(box_y(), 0.0f) << "stop restores the edit-time scene";
  EXPECT_EQ(gs_->editor_manager->current_play_state(*gs_), genie::editor_manager::play_state::editing);
  frames(4);
  EXPECT_FLOAT_EQ(box_y(), 0.0f);
}

TEST_F(PlayModeTest, StepAdvancesExactlyOneFrameAndStaysPaused) {
  gs_->editor_manager->enter_edit_mode(*gs_);
  frames(2);
  gs_->editor_manager->step(*gs_); // from edit mode: starts playing, paused
  EXPECT_EQ(gs_->editor_manager->current_play_state(*gs_), genie::editor_manager::play_state::paused);
  frames(1);
  const float after_one = box_y();
  EXPECT_GT(std::abs(after_one), 0.0f) << "one frame of gravity";
  frames(5);
  EXPECT_FLOAT_EQ(box_y(), after_one) << "no further frames";
  gs_->editor_manager->stop(*gs_);
  EXPECT_FLOAT_EQ(box_y(), 0.0f);
}

TEST_F(PlayModeTest, EditsMadeWhilePlayingAreDroppedFromHistory) {
  gs_->editor_manager->enter_edit_mode(*gs_);
  gs_->editor_manager->play(*gs_);
  dynamic v;
  v["name"_key] = std::string{"Renamed"};
  gs_->editor_manager->execute(*gs_, std::make_unique<genie::set_field_command>(box_, "name"_key, v, std::nullopt));
  EXPECT_TRUE(gs_->editor_manager->can_undo());
  gs_->editor_manager->stop(*gs_);
  EXPECT_FALSE(gs_->editor_manager->can_undo());
  EXPECT_EQ(genie::resolve_object(*gs_, box_)->get_as<std::string>("name"_key, ""), "Box");
}

// spec/43_persistence section 8: Play starts from a fresh global tree and
// Stop discards what play mode put there.
TEST_F(PlayModeTest, PlayAndStopResetTheGlobalTree) {
  auto add_global = [&](const char* name) {
    genie::layer* globals = nullptr;
    gs_->scene_manager->global_scene()->for_each_layer_ordered(
        [&](bison::key_t, genie::layer& l) { globals = &l; });
    auto obj = genie::object::create(name);
    globals->add_object(
        bison::key_t{name},
        dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    gs_->scene_manager->global_scene()->reindex_objects();
  };
  auto global_count = [&] {
    int n = 0;
    gs_->scene_manager->global_scene()->for_each_layer_ordered(
        [&](bison::key_t, genie::layer& l) {
          l.for_each_descendant([&](genie::object&) { ++n; });
        });
    return n;
  };
  gs_->editor_manager->mark_ui_attached();
  gs_->editor_manager->enter_edit_mode(*gs_);
  frames(1);
  add_global("LeftFromEditing");
  gs_->editor_manager->play(*gs_);
  frames(2);
  EXPECT_EQ(global_count(), 0) << "Play re-seeds the global tree";
  add_global("Inventory");
  frames(1);
  EXPECT_EQ(global_count(), 1) << "it survives while playing";
  gs_->editor_manager->stop(*gs_);
  frames(2);
  EXPECT_EQ(global_count(), 0) << "Stop discards it";
}

// genie.time.scale (spec/44_game_ui section 9.5): 0 freezes the simulation
// while frames keep running; 1 resumes it; Stop resets it.
TEST_F(PlayModeTest, TimeScaleZeroFreezesTheSimulation) {
  frames(2);
  gs_->game_time->set_scale(0.0f);
  frames(1); // the frame the scale lands on
  const float frozen_at = box_y();
  frames(6);
  EXPECT_FLOAT_EQ(box_y(), frozen_at) << "scale 0: physics does not advance";
  gs_->game_time->set_scale(1.0f);
  frames(6);
  EXPECT_GT(std::abs(box_y() - frozen_at), 0.01f) << "scale 1: the box falls again";

  gs_->editor_manager->play(*gs_);
  gs_->game_time->set_scale(0.0f);
  gs_->editor_manager->stop(*gs_);
  frames(1);
  EXPECT_FLOAT_EQ(gs_->game_time->scale(), 1.0f) << "Stop resets the scale";
}

// -- Paths (spec/74_shapes section 3.4) --------------------------------------

TEST_F(PlayModeTest, AFollowerMovesOnlyInPlayAndStopPutsItBack) {
  auto& em = *gs_->editor_manager;
  em.enter_edit_mode(*gs_);
  auto* box = genie::resolve_object(*gs_, box_);
  box->remove_component("RigidbodyComponent"_key);
  auto path = dynamic::create_instance("genie"_key, "PathFollowerComponent"_key);
  (*path)["points"_key] = std::vector<float>{0, 0, 0, 500};
  box->set_component("PathFollowerComponent"_key, path);
  frames(3);
  EXPECT_FLOAT_EQ(box_y(), 0.0f);
  for (int round = 0; round < 2; ++round) {
    em.play(*gs_);
    frames(5);
    EXPECT_GT(box_y(), 1.0f);
    EXPECT_LT(box_y(), 400.0f);
    em.stop(*gs_);
    EXPECT_FLOAT_EQ(box_y(), 0.0f);
    frames(2);
    EXPECT_FLOAT_EQ(box_y(), 0.0f);
    const auto* stopped = genie::resolve_object(*gs_, box_)->find_component("PathFollowerComponent"_key);
    EXPECT_FLOAT_EQ(stopped->get_as<float>("distance"_key, -1.0f), 0.0f);
  }
}

// -- Particles (spec/73_particle_shapes sections 5 and 6) --------------------

TEST_F(PlayModeTest, ASelectedEffectRunsInEditModeAndChangesNothing) {
  auto& em = *gs_->editor_manager;
  em.enter_edit_mode(*gs_);
  auto* box = genie::resolve_object(*gs_, box_);
  auto comp = dynamic::create_instance("genie"_key, "ParticleEmitterComponent"_key);
  (*comp)["spawn_rate"_key] = 0.0f;
  (*comp)["burst_count"_key] = std::vector<float>{9.0f, 9.0f};
  (*comp)["loop"_key] = false;
  (*comp)["destroy_when_done"_key] = true;
  (*comp)["life"_key] = std::vector<float>{0.3f, 0.3f};
  box->set_component("ParticleEmitterComponent"_key, comp);
  const auto live = [&] { return gs_->particle_manager->debug_live_particle_count(box_.object_id); };
  const size_t edits = em.undo_depth();
  ImGuiContext* imgui = ImGui::CreateContext();
  ImGui::GetIO().DeltaTime = 0.02f;
  const auto run = [&](int n) {
    for (int i = 0; i < n; ++i)
      genie::update_session(renderer_, *gs_);
  };
  run(2);
  EXPECT_EQ(live(), 0u); // not selected
  em.select(box_);
  gs_->dirty.store(0);
  run(2);
  EXPECT_EQ(live(), 9u);
  EXPECT_GE(gs_->dirty.load(), 2); // goes on by itself
  em.set_particle_preview_paused(true);
  run(60);
  EXPECT_EQ(live(), 9u);
  em.set_particle_preview_paused(false);
  run(20); // over, not yet again
  EXPECT_EQ(live(), 0u);
  run(50);
  EXPECT_EQ(live(), 9u);
  EXPECT_TRUE(comp->get_as<bool>("playing"_key, false));
  EXPECT_EQ(em.undo_depth(), edits);
  EXPECT_NE(genie::resolve_object(*gs_, box_), nullptr);
  em.set_particle_preview(false);
  run(1);
  EXPECT_EQ(live(), 0u);
  em.set_particle_preview(true);
  run(2);
  EXPECT_EQ(live(), 9u);
  em.clear_selection();
  run(1);
  EXPECT_EQ(live(), 0u);
  em.select(box_);
  ImGui::DestroyContext(imgui);

  // Played, it ends, and its object leaves. Paused, nothing is previewed.
  em.play(*gs_);
  for (int i = 0; i < 100 && genie::resolve_object(*gs_, box_); ++i)
    frames(1);
  EXPECT_EQ(genie::resolve_object(*gs_, box_), nullptr);
  em.stop(*gs_);
  EXPECT_NE(genie::resolve_object(*gs_, box_), nullptr); // the scene is as it was
}
