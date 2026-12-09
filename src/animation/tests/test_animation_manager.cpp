// MIT License © 2026 Binary Dice Games
// Tests for genie::animation_manager (spec/14_animation/DESIGN.md's
// "`animation_manager`" section). Uses debug_step() for every deterministic
// behavioral assertion (fixed dt, no real sleeping), mirroring
// test_physics_manager.cpp's PhysicsManagerTest fixture shape. Atlas loading is
// asynchronous (asset_manager's background worker), so each test waits for the
// referenced atlas to finish loading before calling debug_step() -- mirrors
// test_atlas_asset.cpp's MaterialAtlasResolutionTest fixture.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

// Two-frame "attack" animation, frames 1s apart at frame_rate=1 -- kept slow
// (relative to the dt steps below) so each debug_step() call's effect is
// unambiguous.
constexpr const char* kAnimatedManifest = R"({
  "page_size": 4096,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "enemy_attack_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 1},
    {"name": "enemy_attack_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 2}
  ]
})";

struct AnimationManagerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::animation_manager_ptr anim_mgr;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    events = genie::event_manager::instantiate();
    anim_mgr = genie::animation_manager::instantiate(events, assets);

    auto full = resource_dir / "textures/demo.atlas";
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::trunc);
    out << bdg::genie::test::baked_atlas(kAnimatedManifest);
  }

  void wait_for_atlas_loaded() {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto found = assets->find("textures/demo.atlas", "AtlasAsset"_key);
      if (found && found->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id == "loaded"_key.id)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    FAIL() << "textures/demo.atlas never finished loading";
  }

  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }

  std::shared_ptr<genie::animated_mesh_component> add_anim(genie::object& obj, const std::string& animation,
      float frame_rate = 1.0f, bool loop = true, int32_t iterations = 1, bool playing = true) {
    auto comp = dynamic::instantiate<genie::animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key);
    comp->set_image("textures/demo.atlas#enemy", *assets);
    (*comp)["animation"_key] = animation;
    (*comp)["frame_rate"_key] = frame_rate;
    (*comp)["loop"_key] = loop;
    (*comp)["iterations"_key] = iterations;
    (*comp)["playing"_key] = playing;
    obj.set_component("AnimatedMeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return comp;
  }

  static void record_calls_on(genie::object& obj, bdg::bison::key_t method_name, std::vector<std::string>& out) {
    obj.addMethod(method_name, method{[&out](dynamic&, const dynamic& p) -> dynamic {
      out.push_back(p.as<std::string>("animation"_key));
      return dynamic{};
    }});
  }
};

} // namespace

TEST_F(AnimationManagerTest, FirstStepShowsFrameZero) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack"); // Triggers the atlas load (animated_mesh_component::set_image()).
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(obj->get_as<bdg::bison::key_t>("id"_key)), "enemy_attack_01");
  EXPECT_EQ(anim_mgr->debug_current_frame_index(obj->get_as<bdg::bison::key_t>("id"_key)), 0);
}

TEST_F(AnimationManagerTest, AdvancesAndLoopsAtFrameRate) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/true);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_01");

  anim_mgr->debug_step(*sc, 1.0f); // exactly one frame period -> advances to frame 1.
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_02");

  anim_mgr->debug_step(*sc, 1.0f); // wraps back to frame 0 (loop == true).
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_01");
}

TEST_F(AnimationManagerTest, NonLoopingAnimationFinishesAfterIterationsAndHoldsLastFrame) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/false, /*iterations=*/2);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  anim_mgr->debug_step(*sc, 0.0f);
  // Two frames * two iterations = four frame advances before finishing.
  for (int i = 0; i < 4; ++i) {
    EXPECT_FALSE(anim_mgr->debug_is_finished(id));
    anim_mgr->debug_step(*sc, 1.0f);
  }
  EXPECT_TRUE(anim_mgr->debug_is_finished(id));
  EXPECT_EQ(anim_mgr->debug_iterations_completed(id), 2);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_02"); // Holds the last frame.

  // Further steps must not advance past the finished animation.
  anim_mgr->debug_step(*sc, 5.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_02");
}

TEST_F(AnimationManagerTest, FiresStartAndEndMethodsAndEvents) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/false, /*iterations=*/1);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  std::vector<std::string> start_calls, end_calls;
  record_calls_on(*obj, "on_animation_start"_key, start_calls);
  record_calls_on(*obj, "on_animation_end"_key, end_calls);

  std::vector<genie::event> start_events, end_events;
  events->subscribe("animation_start"_key, [&](const genie::event& e) { start_events.push_back(e); });
  events->subscribe("animation_end"_key, [&](const genie::event& e) { end_events.push_back(e); });

  anim_mgr->debug_step(*sc, 0.0f); // Starts the animation.
  ASSERT_EQ(start_calls.size(), 1u);
  EXPECT_EQ(start_calls[0], "attack");
  EXPECT_TRUE(end_calls.empty());
  ASSERT_EQ(start_events.size(), 1u);
  EXPECT_EQ(start_events[0].source_id.id, obj->get_as<bdg::bison::key_t>("id"_key).id);

  // frame_rate=1 -> a 1s period per frame; this animation has 2 frames, so
  // one full iteration (2 frame advances) needs 2s of elapsed time.
  anim_mgr->debug_step(*sc, 2.0f); // One iteration (two frames) finishes.
  ASSERT_EQ(end_calls.size(), 1u);
  EXPECT_EQ(end_calls[0], "attack");
  EXPECT_EQ(start_calls.size(), 1u); // Not re-fired.
  ASSERT_EQ(end_events.size(), 1u);
}

TEST_F(AnimationManagerTest, ChangingAnimationRestartsAndRefiresStart) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto comp = add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/true);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  std::vector<std::string> start_calls;
  record_calls_on(*obj, "on_animation_start"_key, start_calls);

  anim_mgr->debug_step(*sc, 0.0f);
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_02");
  ASSERT_EQ(start_calls.size(), 1u);

  // Re-writing the *same* animation name is not a change (mirrors
  // material_asset's "only set_image()/an actual different value
  // invalidates the cache" convention) -- playback should keep advancing
  // from where it was, not reset.
  (*comp)["animation"_key] = std::string{"attack"};
  anim_mgr->debug_step(*sc, 0.0f);
  // Field write to the *same* string is not a change, so playback should
  // simply continue advancing from where it was (still frame 1), not reset.
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_02");

  (*comp)["animation"_key] = std::string{""};
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "");

  (*comp)["animation"_key] = std::string{"attack"};
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_01"); // Restarted from frame 0.
  EXPECT_EQ(start_calls.size(), 2u); // Re-fired on restart.
}

TEST_F(AnimationManagerTest, PlayingFalsePausesAdvancement) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/true, /*iterations=*/1, /*playing=*/false);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_01");
  anim_mgr->debug_step(*sc, 10.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "enemy_attack_01");
  EXPECT_EQ(anim_mgr->debug_current_frame_index(id), 0);
}

TEST_F(AnimationManagerTest, EvictsTrackedStateWhenComponentRemoved) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_NE(anim_mgr->current_frame_image_name(id), "");

  obj->set_component("AnimatedMeshComponent"_key, dynamic_ptr{});
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "");
}

// Drives current_frame_image_name() purely through dynamic::call() -- the
// same generic path a future C ABI (step 12) will use -- rather than
// animation_manager's own typed C++ API (spec/18_architecture_migration/PLAN.md
// step 7).
TEST_F(AnimationManagerTest, CurrentFrameImageNameReachableViaGenericBisonDispatch) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);

  anim_mgr->debug_step(*sc, 0.0f);

  dynamic params;
  params["object_id"_key] = id;
  dynamic result = static_cast<dynamic&>(*anim_mgr).call("current_frame_image_name"_key, params);
  EXPECT_EQ(result.get_as<std::string>("value"_key, ""), "enemy_attack_01");
}

// ── Per-scene tick() isolation (real wall-clock, no debug_step) ──────────────
//
// update_session() (src/imgui/genie_ui_renderer.cpp) ticks every loaded scene
// once per frame via scene_manager::for_each_scene() -- a session with more
// than one loaded scene now reaches tick() for a scene that previously never
// got ticked at all (a scene with zero Viewports was never simulated). That
// only works correctly if tick()'s wall-clock cursor is tracked per scene,
// not as a single field shared across every scene this manager ever ticks:
// a shared cursor would make the *second* scene ticked in a frame measure
// only the near-zero time since the *first* scene's tick moments earlier,
// permanently starving every scene but the most-recently-ticked one.
TEST_F(AnimationManagerTest, TwoScenesTickIndependentlyNotSharingOneWallClockCursor) {
  auto [scene_a, layer_a] = make_scene();
  (*scene_a)["name"_key] = std::string{"SceneA"};
  auto obj_a = genie::object::create("EnemyA");
  add_anim(*obj_a, "attack", /*frame_rate=*/20.0f); // 50ms per frame.
  layer_a->add_object("EnemyA"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj_a)});
  bdg::bison::key_t id_a = obj_a->get_as<bdg::bison::key_t>("id"_key);

  auto [scene_b, layer_b] = make_scene();
  (*scene_b)["name"_key] = std::string{"SceneB"};
  auto obj_b = genie::object::create("EnemyB");
  add_anim(*obj_b, "attack", /*frame_rate=*/20.0f);
  layer_b->add_object("EnemyB"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj_b)});
  bdg::bison::key_t id_b = obj_b->get_as<bdg::bison::key_t>("id"_key);

  wait_for_atlas_loaded();

  anim_mgr->tick(*scene_a); // A's first tick: always dt=0, frame stays 0.
  std::this_thread::sleep_for(std::chrono::milliseconds(70));

  // B's first tick, ~70ms after A's -- must also measure dt=0 (its own
  // first tick), not ~70ms inherited from a shared cursor A already
  // advanced.
  anim_mgr->tick(*scene_b);
  EXPECT_EQ(anim_mgr->debug_current_frame_index(id_b), 0);

  // A's second tick, immediately after B's (no sleep) -- must measure the
  // real ~70ms elapsed since A's *own* prior tick, not the near-zero time
  // since B's tick moments ago. A shared cursor would leave A stuck at
  // frame 0 here too.
  anim_mgr->tick(*scene_a);
  EXPECT_GE(anim_mgr->debug_current_frame_index(id_a), 1);
}

TEST_F(AnimationManagerTest, SteppingAnotherSceneKeepsThisScenesTracks) {
  auto [sc_a, lyr_a] = make_scene();
  auto a = genie::object::create("A");
  add_anim(*a, "attack");
  lyr_a->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
  auto [sc_b, lyr_b] = make_scene();
  auto b = genie::object::create("B");
  add_anim(*b, "attack");
  lyr_b->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});
  wait_for_atlas_loaded();

  const auto id_a = a->get_as<bdg::bison::key_t>("id"_key);
  anim_mgr->debug_step(*sc_a, 0.0f);
  ASSERT_EQ(anim_mgr->current_frame_image_name(id_a), "enemy_attack_01");
  anim_mgr->debug_step(*sc_b, 0.0f); // e.g. the editor's offscreen thumbnail scene
  EXPECT_EQ(anim_mgr->current_frame_image_name(id_a), "enemy_attack_01");

  // A removed object is still evicted from its own scene's tracks.
  const auto id_b = b->get_as<bdg::bison::key_t>("id"_key);
  ASSERT_EQ(anim_mgr->current_frame_image_name(id_b), "enemy_attack_01");
  lyr_b->remove_subtree(*b);
  (*lyr_b->findField<dynamic_ptr>("objects"_key))->erase("B"_key);
  anim_mgr->debug_step(*sc_b, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id_b), "");
}

// ── The mesh shows the frames (spec/42_sprite_surface/DESIGN.md 3.3) ──────

namespace {

/// @brief Adds a MeshComponent showing @p image to @p obj.
std::shared_ptr<genie::mesh_component> add_mesh(genie::object& obj, const std::string& image = "") {
  auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
  mesh->set_image(image);
  obj.set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  return mesh;
}

} // namespace

TEST_F(AnimationManagerTest, PlaybackShowsEachFrameOnTheMeshAsARuntimeOverride) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto mesh = add_mesh(*obj, "textures/demo.atlas#still");
  add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(mesh->current_image(), "textures/demo.atlas#enemy_attack_01");
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(mesh->current_image(), "textures/demo.atlas#enemy_attack_02");

  // Only the runtime override changed: the saved field (what undo, prefab
  // overrides and scene saving see) and a clone keep the mesh's own image.
  EXPECT_EQ(mesh->image(), "textures/demo.atlas#still");
  EXPECT_EQ(mesh->get_as<std::string>("image"_key), "textures/demo.atlas#still");
  auto clone = std::dynamic_pointer_cast<genie::mesh_component>(std::shared_ptr<dynamic>{mesh->clone_ptr()});
  ASSERT_NE(clone, nullptr);
  EXPECT_FALSE(clone->frame_image().has_value());
}

TEST_F(AnimationManagerTest, ClearingTheAnimationFallsBackToTheMeshImage) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto mesh = add_mesh(*obj, "textures/demo.atlas#still");
  auto anim = add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_TRUE(mesh->frame_image().has_value());
  (*anim)["animation"_key] = std::string{};
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(mesh->current_image(), "textures/demo.atlas#still");
}

TEST_F(AnimationManagerTest, RemovingTheAnimatedMeshFallsBackToTheMeshImage) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto mesh = add_mesh(*obj, "textures/demo.atlas#still");
  add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_TRUE(mesh->frame_image().has_value());
  obj->set_component("AnimatedMeshComponent"_key, dynamic_ptr{});
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_FALSE(mesh->frame_image().has_value());
}

TEST_F(AnimationManagerTest, FinishedAnimationKeepsItsLastFrameOnTheMesh) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto mesh = add_mesh(*obj);
  add_anim(*obj, "attack", /*frame_rate=*/1.0f, /*loop=*/false);
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  anim_mgr->debug_step(*sc, 5.0f);
  EXPECT_TRUE(anim_mgr->debug_is_finished(obj->id()));
  EXPECT_EQ(mesh->current_image(), "textures/demo.atlas#enemy_attack_02");
}
