// MIT License © 2026 Binary Dice Games
// Tests for genie::animation_manager (spec/14_animation/DESIGN.md's
// "`animation_manager`" section). Uses debug_step() for every deterministic
// behavioral assertion (fixed dt, no real sleeping), mirroring
// test_physics_manager.cpp's PhysicsManagerTest fixture shape. Atlas loading is
// asynchronous (asset_manager's background worker), so each test waits for the
// referenced atlas to finish loading before calling debug_step() -- mirrors
// test_atlas_asset.cpp's MeshAtlasResolutionTest fixture.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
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
    {"name": "enemy_attack_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 1,
     "points": [{"name": "fist", "pivot": [1.0, 0.5]}]},
    {"name": "enemy_attack_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "enemy_attack", "frame": 2,
     "points": [{"name": "fist", "pivot": [1.5, 0.25]}, {"name": "head", "pivot": [0.5, 0.0]}]}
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
    std::ofstream out(full, std::ios::binary | std::ios::trunc);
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

  std::shared_ptr<genie::animated_sprite_component> add_anim(genie::object& obj, const std::string& animation,
      float frame_rate = 1.0f, bool loop = true, int32_t iterations = 1, bool playing = true) {
    auto comp = dynamic::instantiate<genie::animated_sprite_component>("genie"_key, "AnimatedSpriteComponent"_key);
    comp->set_image("textures/demo.atlas#enemy", *assets);
    (*comp)["animation"_key] = animation;
    (*comp)["frame_rate"_key] = frame_rate;
    (*comp)["loop"_key] = loop;
    (*comp)["iterations"_key] = iterations;
    (*comp)["playing"_key] = playing;
    obj.set_component("AnimatedSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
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
  add_anim(*obj, "attack"); // Triggers the atlas load (animated_sprite_component::set_image()).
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
  // sprite_component's "only an actual different image invalidates the
  // cache" convention) -- playback should keep advancing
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

  obj->set_component("AnimatedSpriteComponent"_key, dynamic_ptr{});
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(anim_mgr->current_frame_image_name(id), "");
}

// Drives current_frame_image_name() purely through dynamic::call() -- the
// same generic path RMI and MCP use -- rather than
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

/// @brief Adds a SpriteComponent showing @p image to @p obj.
std::shared_ptr<genie::sprite_component> add_mesh(genie::object& obj, const std::string& image = "") {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image(image);
  obj.set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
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
  auto clone = std::dynamic_pointer_cast<genie::sprite_component>(std::shared_ptr<dynamic>{mesh->clone_ptr()});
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

TEST_F(AnimationManagerTest, RemovingTheAnimatedSpriteFallsBackToTheMeshImage) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Enemy");
  auto mesh = add_mesh(*obj, "textures/demo.atlas#still");
  add_anim(*obj, "attack");
  lyr->add_object("Enemy"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_TRUE(mesh->frame_image().has_value());
  obj->set_component("AnimatedSpriteComponent"_key, dynamic_ptr{});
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

// ── Tilemap playback (spec/45_animated_tilemap) ──────────────────────────────

namespace {

/// A map (or a subclass of one) whose one tile plays the two "enemy_attack"
/// frames at 1 frame/s.
template <typename Map = genie::tilemap_component>
std::shared_ptr<Map> add_map(
    genie::object& obj, genie::asset_manager& assets, bdg::bison::key_t klass = "TilemapComponent"_key) {
  auto atlas = std::dynamic_pointer_cast<genie::atlas_asset>(assets.load("textures/demo.atlas", "AtlasAsset"_key));
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "textures/demo.atlas";
  def.grid.tile_size = {32, 32};
  genie::tile_def t;
  t.id = 1;
  t.image = "enemy_attack_01";
  t.animation = "enemy_attack";
  t.frame_rate = 1.0f;
  def.tiles = {t};
  def.next_tile_id = 2;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto map = dynamic::instantiate<Map>("genie"_key, klass);
  map->use_assets(ts, atlas);
  map->set_tiles({{0, 0}}, {1});
  obj.set_component(klass, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  return map;
}

std::shared_ptr<genie::tile_sprite_component> add_tile_sprite(genie::object& obj, genie::asset_manager& assets) {
  auto sprite = add_map<genie::tile_sprite_component>(obj, assets, "TileSpriteComponent"_key);
  sprite->add_page("walk");
  sprite->set_tiles({{0, 0}}, {1}, "walk");
  return sprite;
}

} // namespace

TEST_F(AnimationManagerTest, LoopingTilemapFollowsTheSessionClock) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Map");
  auto map = add_map(*obj, *assets);
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_FALSE(map->playback_time().has_value());
}

TEST_F(AnimationManagerTest, TilemapWithoutLoopPlaysOnceAndEndsOnce) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Map");
  auto map = add_map(*obj, *assets);
  (*map)["loop"_key] = false;
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<std::string> ends;
  record_calls_on(*obj, "on_animation_end"_key, ends);

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_DOUBLE_EQ(map->playback_time().value_or(-1.0), 0.0);
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_TRUE(ends.empty());
  anim_mgr->debug_step(*sc, 1.0f);
  anim_mgr->debug_step(*sc, 1.0f);
  ASSERT_EQ(ends.size(), 1u);
  EXPECT_EQ(ends[0], "");

  map->restart();
  anim_mgr->debug_step(*sc, 0.25f);
  EXPECT_DOUBLE_EQ(map->playback_time().value_or(-1.0), 0.25);

  map->add_page("again");
  map->set_tiles({{0, 0}}, {1}, "again");
  map->set_page("again");
  anim_mgr->debug_step(*sc, 3.0f);
  ASSERT_EQ(ends.size(), 2u);
  EXPECT_EQ(ends[1], "again");
}

TEST_F(AnimationManagerTest, PausingATilemapFreezesWhatWasDrawn) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Map");
  auto map = add_map(*obj, *assets);
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  anim_mgr->debug_step(*sc, 0.0f);
  map->set_drawn_time(12.5);
  (*map)["playing"_key] = false;
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_DOUBLE_EQ(map->playback_time().value_or(-1.0), 12.5);
  (*map)["playing"_key] = true;
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_DOUBLE_EQ(map->playback_time().value_or(-1.0), 13.5);
}

TEST_F(AnimationManagerTest, TimeOffsetShiftsALoopingMapOnly) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Map");
  auto map = add_map(*obj, *assets);
  (*map)["time_offset"_key] = 1.5f;
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  anim_mgr->debug_step(*sc, 0.5f);
  // Still on the shared clock, ahead of it.
  EXPECT_FALSE(map->playback_time().has_value());
  EXPECT_DOUBLE_EQ(map->tile_time(10.0), 11.5);
  // A page played once keeps its first frames.
  (*map)["loop"_key] = false;
  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_DOUBLE_EQ(map->tile_time(10.0), 0.0);
}

// ── Tile sprite playback ─────────────────────────────────────────────────────

TEST_F(AnimationManagerTest, TileSpritesPlayFromWhenTheyStarted) {
  auto [sc, lyr] = make_scene();
  auto first = genie::object::create("First");
  auto a = add_tile_sprite(*first, *assets);
  lyr->add_object("First"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(first)});
  wait_for_atlas_loaded();
  anim_mgr->debug_step(*sc, 0.75f);
  auto second = genie::object::create("Second");
  auto b = add_tile_sprite(*second, *assets);
  lyr->add_object("Second"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(second)});
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(a->playback_time().value_or(-1.0), 1.25);
  EXPECT_DOUBLE_EQ(b->playback_time().value_or(-1.0), 0.5);
  // Showing another page starts it at its first frame.
  a->set_page("walk");
  anim_mgr->debug_step(*sc, 0.25f);
  EXPECT_DOUBLE_EQ(a->playback_time().value_or(-1.0), 0.25);
  EXPECT_DOUBLE_EQ(b->playback_time().value_or(-1.0), 0.75);
}

TEST_F(AnimationManagerTest, TileSpritePlayPauseResumeStop) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  auto sprite = add_tile_sprite(*obj, *assets);
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  const auto time = [&] { return sprite->playback_time().value_or(-1.0); };

  sprite->play("walk");
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_EQ(sprite->page(), "walk");
  EXPECT_DOUBLE_EQ(time(), 0.5);
  EXPECT_TRUE(sprite->is_playing());

  sprite->pause();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(time(), 0.5);
  EXPECT_FALSE(sprite->is_playing());
  sprite->resume();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(time(), 1.0);

  // Playing the same page again restarts it.
  sprite->play("walk");
  anim_mgr->debug_step(*sc, 0.25f);
  EXPECT_DOUBLE_EQ(time(), 0.25);

  sprite->stop();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(time(), 0.0);
  EXPECT_FALSE(sprite->is_playing());
  sprite->resume();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(time(), 0.5);

  // An unknown page changes nothing.
  sprite->play("fly");
  EXPECT_EQ(sprite->page(), "walk");
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(time(), 1.0);
}

TEST_F(AnimationManagerTest, TileSpriteSendsStartAndEnd) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  auto sprite = add_tile_sprite(*obj, *assets);
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<std::string> starts, ends;
  record_calls_on(*obj, "on_animation_start"_key, starts);
  record_calls_on(*obj, "on_animation_end"_key, ends);

  anim_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(starts, std::vector<std::string>{""});
  sprite->play("walk", /*loop=*/false);
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(starts, (std::vector<std::string>{"", "walk"}));
  EXPECT_TRUE(ends.empty());
  EXPECT_TRUE(sprite->is_playing());
  anim_mgr->debug_step(*sc, 1.0f);
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(ends, std::vector<std::string>{"walk"});
  EXPECT_FALSE(sprite->is_playing());

  // Pausing and resuming is not a new start; playing again is.
  sprite->play();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_TRUE(sprite->is_playing());
  sprite->pause();
  anim_mgr->debug_step(*sc, 0.5f);
  sprite->resume();
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_EQ(starts, (std::vector<std::string>{"", "walk", "walk"}));
}

TEST_F(AnimationManagerTest, TileSpriteSpeedScalesPlayback) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  auto sprite = add_tile_sprite(*obj, *assets);
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  (*sprite)["speed"_key] = 2.0f;
  anim_mgr->debug_step(*sc, 0.25f);
  EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 0.5);
  // A change keeps the current frame; negative speeds hold it.
  (*sprite)["speed"_key] = 0.5f;
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 0.75);
  (*sprite)["speed"_key] = -1.0f;
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 0.75);
}

TEST_F(AnimationManagerTest, TileSpritePlaysItsIterationsThenEnds) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  auto sprite = add_tile_sprite(*obj, *assets);
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<std::string> ends;
  record_calls_on(*obj, "on_animation_end"_key, ends);
  (*sprite)["iterations"_key] = int32_t{3};

  // The page takes 2 seconds; playing again counts from zero.
  for (size_t round = 1; round <= 2; ++round) {
    sprite->play("walk", /*loop=*/false);
    anim_mgr->debug_step(*sc, 2.5f);
    EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 0.5);
    anim_mgr->debug_step(*sc, 3.0f);
    EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 1.5);
    EXPECT_EQ(ends.size(), round - 1);
    EXPECT_TRUE(sprite->is_playing());
    anim_mgr->debug_step(*sc, 0.5f);
    anim_mgr->debug_step(*sc, 5.0f);
    EXPECT_EQ(ends.size(), round);
    EXPECT_FALSE(sprite->is_playing());
    // Holds the end of the last play-through.
    EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 2.0);
  }
}

// spec/64_directional_sprites/DESIGN.md section 6.
TEST_F(AnimationManagerTest, TurningATileSpriteKeepsItsPageRunning) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Car");
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(
                                              dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key))});
  auto sprite = add_tile_sprite(*obj, *assets);
  sprite->add_page("drive-down"); // has no animated tile: the set still takes 2 s
  sprite->add_page("drive-right");
  sprite->set_tiles({{0, 0}}, {1}, "drive-right");
  lyr->add_object("Car"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<std::string> starts, ends;
  record_calls_on(*obj, "on_animation_start"_key, starts);
  record_calls_on(*obj, "on_animation_end"_key, ends);

  sprite->play("drive", /*loop=*/false);
  EXPECT_EQ(sprite->page(), "drive");
  anim_mgr->debug_step(*sc, 0.5f);
  obj->pose()->set_facing(genie::facing::east);
  EXPECT_EQ(sprite->active_page(), "drive-right");
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_DOUBLE_EQ(sprite->playback_time().value_or(-1.0), 1.5);
  EXPECT_EQ(starts, std::vector<std::string>{"drive"});
  EXPECT_TRUE(ends.empty());
  obj->pose()->set_facing(genie::facing::south);
  anim_mgr->debug_step(*sc, 1.0f);
  anim_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(ends, std::vector<std::string>{"drive"});
}

TEST_F(AnimationManagerTest, TileSpriteWithoutAnimatedTilesSendsNoStart) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Prop");
  auto sprite = add_tile_sprite(*obj, *assets);
  sprite->set_tiles({{0, 0}}, {0});
  lyr->add_object("Prop"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<std::string> starts;
  record_calls_on(*obj, "on_animation_start"_key, starts);
  anim_mgr->debug_step(*sc, 0.5f);
  EXPECT_TRUE(starts.empty());
}

// ── Pivot point events (spec/27_sprite_sorting/DESIGN.md section 3.6) ────────

namespace {

/// One `on_sprite_points` call: image, cell (tilemaps) and world points.
struct points_call {
  std::string image;
  std::vector<int32_t> cell;
  std::map<std::string, std::vector<float>> points;
};

void record_points_on(genie::object& obj, std::vector<points_call>& out) {
  obj.addMethod("on_sprite_points"_key, method{[&out](dynamic&, const dynamic& p) -> dynamic {
    points_call call;
    call.image = p.get_as<std::string>("image"_key, "");
    call.cell = p.get_as<std::vector<int32_t>>("cell"_key, {});
    if (const auto* pts = p.findField<dynamic_ptr>("points"_key); pts && *pts)
      (*pts)->forEach([&](bdg::bison::key_t k, const field& f) {
        if (f.is<std::vector<float>>()) // skips the class field
          call.points[lookup_registered_key_name(k.id).value_or("?")] = f.as<std::vector<float>>();
      });
    out.push_back(std::move(call));
    return dynamic{};
  }});
}

void set_pose(genie::object& obj, float x, float y) {
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj.set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
}

} // namespace

TEST_F(AnimationManagerTest, EachNewFrameSendsItsPivotsInWorldCoordinates) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  set_pose(*obj, 100.0f, 200.0f);
  auto mesh = add_mesh(*obj);
  (*mesh)["width"_key] = 64.0f;
  (*mesh)["height"_key] = 32.0f;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f}; // feet at the origin
  add_anim(*obj, "attack");
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<points_call> calls;
  record_points_on(*obj, calls);
  std::vector<genie::event> events_seen;
  events->subscribe("sprite_points"_key, [&](const genie::event& e) { events_seen.push_back(e); });

  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_EQ(calls.size(), 1u);
  EXPECT_EQ(calls[0].image, "enemy_attack_01");
  // (1.0, 0.5) of the image on a 64x32 quad pivoted at (0.5, 1): (+32, -16).
  EXPECT_EQ(calls[0].points["fist"], (std::vector<float>{132.0f, 184.0f}));
  ASSERT_EQ(events_seen.size(), 1u);
  EXPECT_EQ(events_seen[0].source_id, obj->id());

  anim_mgr->debug_step(*sc, 0.5f); // same frame: nothing new
  EXPECT_EQ(calls.size(), 1u);

  anim_mgr->debug_step(*sc, 0.5f);
  ASSERT_EQ(calls.size(), 2u);
  EXPECT_EQ(calls[1].image, "enemy_attack_02");
  EXPECT_EQ(calls[1].points["fist"], (std::vector<float>{164.0f, 176.0f})); // outside the image
  EXPECT_EQ(calls[1].points["head"], (std::vector<float>{100.0f, 168.0f}));

  anim_mgr->debug_step(*sc, 1.0f); // loops back to frame 1
  ASSERT_EQ(calls.size(), 3u);
  EXPECT_EQ(calls[2].image, "enemy_attack_01");
}

TEST_F(AnimationManagerTest, ImagePivotSourceUsesTheFramesGroundPivot) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Hero");
  auto mesh = add_mesh(*obj);
  (*mesh)["width"_key] = 32.0f;
  (*mesh)["height"_key] = 32.0f;
  (*mesh)["pivot_source"_key] = "Image"_key; // the frame's pivot: its centre here
  add_anim(*obj, "attack");
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<points_call> calls;
  record_points_on(*obj, calls);
  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_EQ(calls.size(), 1u);
  EXPECT_EQ(calls[0].points["fist"], (std::vector<float>{16.0f, 0.0f}));
}

TEST_F(AnimationManagerTest, AnimatedTilesSendTheirPivotsPerCell) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Map");
  set_pose(*obj, 32.0f, 64.0f); // on the scene grid (spec/56_scene_grid)
  auto map = add_map(*obj, *assets);
  map->set_tiles({{1, 0}, {0, 2}}, {1, 1});
  (*map)["loop"_key] = false; // the map's own clock: deterministic frames
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();
  std::vector<points_call> calls;
  record_points_on(*obj, calls);

  anim_mgr->debug_step(*sc, 0.0f);
  ASSERT_EQ(calls.size(), 3u); // cells (0, 0), (1, 0) and (0, 2)
  std::map<std::vector<int32_t>, std::vector<float>> fist_at;
  for (const auto& c : calls) {
    EXPECT_EQ(c.image, "enemy_attack_01");
    fist_at[c.cell] = c.points.at("fist");
  }
  // 32 px tiles in 32-unit cells: (1.0, 0.5) of cell (1, 0) is (64, 16).
  EXPECT_EQ(fist_at[(std::vector<int32_t>{1, 0})], (std::vector<float>{96.0f, 80.0f}));
  EXPECT_EQ(fist_at[(std::vector<int32_t>{0, 2})], (std::vector<float>{64.0f, 144.0f}));

  anim_mgr->debug_step(*sc, 0.5f); // same frame
  EXPECT_EQ(calls.size(), 3u);
  anim_mgr->debug_step(*sc, 0.5f);
  ASSERT_EQ(calls.size(), 6u);
  EXPECT_EQ(calls[3].image, "enemy_attack_02");
  EXPECT_EQ(calls[3].points.size(), 2u);
}
