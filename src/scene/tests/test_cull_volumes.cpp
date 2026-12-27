// MIT License © 2026 Binary Dice Games
// CullVolumeComponent, CullTargetComponent and how volumes combine
// (spec/67_cull_volumes/DESIGN.md section 3).
#include <gtest/gtest.h>

#include "src/scene/cull_volume_component.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::face_ref;
using genie::tile_coord;
using genie::tile_face;
using genie::vec3;

namespace {

constexpr float kCell = 32.0f;

template <class Comp>
dynamic_ptr as_dynamic(const std::shared_ptr<Comp>& c) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(c)};
}

class CullVolumeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    (*scene_)["cell_size"_key] = kCell;
    layer_ = add_layer("L");
  }

  std::shared_ptr<genie::layer> add_layer(const char* name) {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer(bdg::bison::key_t{name}, as_dynamic(lyr));
    return lyr;
  }

  static std::shared_ptr<genie::object> make(vec3 at) {
    auto obj = genie::object::create("O");
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(at.x, at.y, at.z);
    obj->set_component("PoseComponent"_key, as_dynamic(pose));
    return obj;
  }

  std::shared_ptr<genie::object> add(vec3 at, genie::layer* lyr = nullptr) {
    auto obj = make(at);
    (lyr ? lyr : layer_.get())->add_object(bdg::bison::key_t{"O" + std::to_string(count_++)}, as_dynamic(obj));
    return obj;
  }

  template <class Comp>
  static std::shared_ptr<Comp> put(genie::object& obj, const char* klass) {
    auto c = dynamic::instantiate<Comp>("genie"_key, bdg::bison::key_t{klass});
    obj.set_component(bdg::bison::key_t{klass}, as_dynamic(c));
    return c;
  }

  /// A volume standing on @p at.
  std::shared_ptr<genie::cull_volume_component> volume(
      vec3 at, vec3 size, const char* mode = "Exclude", genie::layer* lyr = nullptr) {
    auto v = put<genie::cull_volume_component>(*add(at, lyr), "CullVolumeComponent");
    (*v)["size"_key] = std::vector<float>{size.x, size.y, size.z};
    (*v)["mode"_key] = bdg::bison::key_t{mode};
    return v;
  }

  std::shared_ptr<genie::tilemap_component> add_map(vec3 at, float cell = kCell, bool on_grid = true) {
    auto obj = on_grid ? add(at) : make(at);
    if (!on_grid)
      loose_.push_back(obj);
    auto map = put<genie::tilemap_component>(*obj, "TilemapComponent");
    (*map)["cell_size"_key] = std::vector<float>{cell, cell};
    map->bind_owner(*obj);
    return map;
  }

  /// The world point DESIGN 3.2 tests a face by.
  static vec3 face_point(const genie::tilemap_component& map, tile_coord c, face_ref at) {
    const genie::vec2 p = map.world_transform().apply(map.grid(nullptr).cell_centre(c));
    const float level = static_cast<float>(at.level) + (genie::is_floor_like(at.face) ? 0.0f : 0.5f);
    return {p.x, p.y, genie::placed_height(*map.owner()) + level * map.level_unit()};
  }

  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
  std::vector<std::shared_ptr<genie::object>> loose_;
  int count_ = 0;
};

/// A set of plain boxes.
genie::cull_volume box(vec3 min, vec3 max, bool include = false, float weight = 1.0f) {
  return {{min, max}, include, weight, nullptr};
}

} // namespace

// ── Components ──

TEST_F(CullVolumeTest, FieldsHaveTheirDefaultsAndUnknownValuesFallBack) {
  auto v = put<genie::cull_volume_component>(*add({}), "CullVolumeComponent");
  EXPECT_TRUE(v->enabled());
  EXPECT_FALSE(v->includes());
  EXPECT_FALSE(v->layer_only());
  EXPECT_EQ(v->size(), (vec3{128.0f, 128.0f, 96.0f}));
  EXPECT_EQ(v->offset(), vec3{});
  EXPECT_FLOAT_EQ(v->fade_time(), 0.25f);

  (*v)["mode"_key] = "Include"_key;
  (*v)["scope"_key] = "Layer"_key;
  EXPECT_TRUE(v->includes());
  EXPECT_TRUE(v->layer_only());
  (*v)["mode"_key] = "Sideways"_key;
  (*v)["scope"_key] = "Universe"_key;
  (*v)["fade_time"_key] = -3.0f;
  EXPECT_FALSE(v->includes());
  EXPECT_FALSE(v->layer_only());
  EXPECT_FLOAT_EQ(v->fade_time(), 0.0f);

  auto t = put<genie::cull_target_component>(*add({}), "CullTargetComponent");
  EXPECT_FALSE(t->ignores());
  (*t)["response"_key] = "Ignore"_key;
  EXPECT_TRUE(t->ignores());
  (*t)["response"_key] = "Whatever"_key;
  EXPECT_FALSE(t->ignores());
}

TEST_F(CullVolumeTest, BoxStandsOnItsObjectAndIgnoresRotationAndScale) {
  auto parent = add({100.0f, 0.0f, 32.0f});
  auto child = make({10.0f, 20.0f, 4.0f});
  parent->add_child("C"_key, as_dynamic(child));
  auto v = put<genie::cull_volume_component>(*child, "CullVolumeComponent");
  (*v)["size"_key] = std::vector<float>{40.0f, 20.0f, 8.0f};
  (*v)["offset"_key] = std::vector<float>{1.0f, 2.0f, 3.0f};
  EXPECT_EQ(v->box().min, (vec3{91.0f, 12.0f, 39.0f}));
  EXPECT_EQ(v->box().max, (vec3{131.0f, 32.0f, 47.0f}));
  child->pose()->set_rotation(0.7f);
  child->pose()->set_scale(5.0f, 5.0f);
  EXPECT_EQ(v->box().min, (vec3{91.0f, 12.0f, 39.0f}));
  EXPECT_EQ(v->box().max, (vec3{131.0f, 32.0f, 47.0f}));
}

TEST_F(CullVolumeTest, BoundsAreHalfOpenWithSlackAndAnEmptyBoxHoldsNothing) {
  auto v = volume({0.0f, 0.0f, 0.0f}, {20.0f, 20.0f, 32.0f});
  EXPECT_TRUE(v->box().contains({0.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(v->box().contains({-10.0f, -10.0f, -0.005f}));
  EXPECT_FALSE(v->box().contains({10.0f, 0.0f, 0.0f}));
  EXPECT_FALSE(v->box().contains({0.0f, 0.0f, 32.0f}));
  EXPECT_FALSE(v->box().contains({0.0f, 0.0f, 31.995f})); // a floor on the bound
  EXPECT_TRUE(v->box().contains({0.0f, 0.0f, 31.9f}));
  for (const std::vector<float>& size : {std::vector<float>{0.0f, 20.0f, 32.0f}, {20.0f, -5.0f, 32.0f},
           {20.0f, 20.0f, 0.0f}}) {
    (*v)["size"_key] = size;
    EXPECT_FALSE(v->box().contains({0.0f, 0.0f, 0.0f}));
  }
}

TEST_F(CullVolumeTest, MethodsWorkThroughBison) {
  auto v = volume({0.0f, 0.0f, 0.0f}, {20.0f, 20.0f, 32.0f});
  dynamic& dyn = *v;
  dynamic at;
  at["x"_key] = 5.0f;
  at["y"_key] = 5.0f;
  at["z"_key] = 5.0f;
  EXPECT_TRUE(dyn.call("contains"_key, at)["value"_key].as<bool>());
  at["z"_key] = 50.0f;
  EXPECT_FALSE(dyn.call("contains"_key, at)["value"_key].as<bool>());

  EXPECT_FLOAT_EQ(dyn.call("weight"_key, dynamic{})["value"_key].as<float>(), 1.0f);
  dynamic off;
  off["enabled"_key] = false;
  off["fade_time"_key] = 2.0f;
  dyn.call("set_enabled"_key, off);
  EXPECT_FALSE(v->enabled());
  EXPECT_FLOAT_EQ(v->fade().once_time, 2.0f);
  EXPECT_FLOAT_EQ(dyn.call("weight"_key, dynamic{})["value"_key].as<float>(), 0.0f); // not seen by the fader yet
  dynamic on;
  on["enabled"_key] = true;
  dyn.call("set_enabled"_key, on);
  EXPECT_TRUE(v->enabled());
  EXPECT_LT(v->fade().once_time, 0.0f);
}

TEST_F(CullVolumeTest, CloneDoesNotShareTheWeight) {
  auto v = volume({}, {20.0f, 20.0f, 32.0f});
  v->fade().seen = true;
  v->fade().weight = 0.4f;
  dynamic_ptr copy = v->clone_ptr();
  auto& c = dynamic_cast<genie::cull_volume_component&>(*copy);
  EXPECT_FALSE(c.fade().seen);
  EXPECT_FLOAT_EQ(c.fade().weight, 0.0f);
  (*v)["enabled"_key] = false;
  EXPECT_TRUE(c.enabled());
}

TEST_F(CullVolumeTest, SaveAndLoadKeepsTheFields) {
  auto v = volume({1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, "Include");
  (*v)["enabled"_key] = false;
  (*v)["scope"_key] = "Layer"_key;
  const auto dir = std::filesystem::temp_directory_path() / "genie_cull_volumes";
  std::filesystem::create_directories(dir);
  scene_->save("s.bin", dir);
  auto loaded = genie::scene::load("s.bin", dir);
  std::filesystem::remove_all(dir);
  int found = 0;
  loaded->for_each_component<genie::cull_volume_component>(
      "CullVolumeComponent"_key, [&](genie::layer&, genie::object&, genie::cull_volume_component& c) {
        ++found;
        EXPECT_FALSE(c.enabled());
        EXPECT_TRUE(c.includes());
        EXPECT_TRUE(c.layer_only());
        EXPECT_EQ(c.size(), (vec3{4.0f, 5.0f, 6.0f}));
      });
  EXPECT_EQ(found, 1);
}

// ── Gathering ──

TEST_F(CullVolumeTest, GathersOnlyVolumesInEffect) {
  EXPECT_TRUE(genie::gather_cull_volumes(*scene_).empty());
  auto v = volume({}, {20.0f, 20.0f, 32.0f});
  EXPECT_EQ(genie::gather_cull_volumes(*scene_).volumes().size(), 1u);
  (*v)["enabled"_key] = false;
  EXPECT_TRUE(genie::gather_cull_volumes(*scene_).empty());
  (*v)["enabled"_key] = true;

  // A faded volume counts by its weight, unless the final one is asked for.
  v->fade().seen = true;
  v->fade().weight = 0.25f;
  EXPECT_FLOAT_EQ(genie::gather_cull_volumes(*scene_).volumes().at(0).weight, 0.25f);
  EXPECT_FLOAT_EQ(genie::gather_cull_volumes(*scene_, true).volumes().at(0).weight, 1.0f);
}

TEST_F(CullVolumeTest, AHiddenOwnerOrAncestorDisablesButAHiddenLayerDoesNot) {
  auto parent = add({});
  auto child = make({});
  parent->add_child("C"_key, as_dynamic(child));
  put<genie::cull_volume_component>(*child, "CullVolumeComponent");
  EXPECT_FALSE(genie::gather_cull_volumes(*scene_).empty());
  (*parent)["visible"_key] = false;
  EXPECT_TRUE(genie::gather_cull_volumes(*scene_).empty());
  (*parent)["visible"_key] = true;
  (*layer_)["visible"_key] = false;
  EXPECT_FALSE(genie::gather_cull_volumes(*scene_).empty());
}

TEST_F(CullVolumeTest, ScopeAndScreenSpaceLayers) {
  auto other = add_layer("Other");
  auto hud = add_layer("Hud");
  (*hud)["screen_space"_key] = true;
  auto v = volume({}, {20.0f, 20.0f, 32.0f});
  auto set = genie::gather_cull_volumes(*scene_);
  EXPECT_FALSE(set.for_layer(*layer_).empty());
  EXPECT_FALSE(set.for_layer(*other).empty());
  EXPECT_TRUE(set.for_layer(*hud).empty());
  (*v)["scope"_key] = "Layer"_key;
  set = genie::gather_cull_volumes(*scene_);
  EXPECT_FALSE(set.for_layer(*layer_).empty());
  EXPECT_TRUE(set.for_layer(*other).empty());
}

// ── Combination ──

TEST(CullVolumeSet, IncludesUniteAndExcludesWin) {
  genie::cull_volume_set set(kCell);
  EXPECT_FLOAT_EQ(set.alpha_at({}), 1.0f);
  set.add(box({0, 0, 0}, {10, 10, 10}, true));
  EXPECT_FLOAT_EQ(set.alpha_at({5, 5, 5}), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_at({15, 5, 5}), 0.0f);
  set.add(box({10, 0, 0}, {20, 10, 10}, true));
  EXPECT_FLOAT_EQ(set.alpha_at({5, 5, 5}), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_at({15, 5, 5}), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_at({25, 5, 5}), 0.0f);
  set.add(box({4, 4, 4}, {6, 6, 6}));
  EXPECT_FLOAT_EQ(set.alpha_at({5, 5, 5}), 0.0f);
  EXPECT_FLOAT_EQ(set.alpha_at({2, 5, 5}), 1.0f);

  genie::cull_volume_set excludes(kCell);
  excludes.add(box({0, 0, 0}, {10, 10, 10}));
  excludes.add(box({5, 0, 0}, {15, 10, 10}));
  EXPECT_FLOAT_EQ(excludes.alpha_at({2, 5, 5}), 0.0f);
  EXPECT_FLOAT_EQ(excludes.alpha_at({7, 5, 5}), 0.0f);
  EXPECT_FLOAT_EQ(excludes.alpha_at({12, 5, 5}), 0.0f);
  EXPECT_FLOAT_EQ(excludes.alpha_at({17, 5, 5}), 1.0f);
}

TEST(CullVolumeSet, AnEmptyIncludeHidesEverything) {
  genie::cull_volume_set set(kCell);
  set.add(box({5, 5, 5}, {5, 5, 5}, true));
  EXPECT_FLOAT_EQ(set.alpha_at({5, 5, 5}), 0.0f);
}

TEST(CullVolumeSet, HandingOverShowsNothingBothOrNeitherHold) {
  for (int step = 0; step <= 10; ++step) {
    const float w = static_cast<float>(step) / 10.0f;
    SCOPED_TRACE(w);
    genie::cull_volume_set rooms(kCell);
    rooms.add(box({0, 0, 0}, {10, 10, 10}, true, 1.0f - w));
    rooms.add(box({8, 0, 0}, {20, 10, 10}, true, w));
    EXPECT_NEAR(rooms.alpha_at({5, 5, 5}), 1.0f - w, 1e-5f);  // the old room
    EXPECT_NEAR(rooms.alpha_at({15, 5, 5}), w, 1e-5f);        // the new one
    EXPECT_EQ(rooms.alpha_at({9, 5, 5}), 1.0f);               // both
    EXPECT_EQ(rooms.alpha_at({30, 5, 5}), 0.0f);              // neither
    genie::cull_volume_set roofs(kCell);
    roofs.add(box({0, 0, 0}, {10, 10, 10}, false, 1.0f - w));
    roofs.add(box({8, 0, 0}, {20, 10, 10}, false, w));
    EXPECT_NEAR(roofs.alpha_at({5, 5, 5}), w, 1e-5f);
    EXPECT_EQ(roofs.alpha_at({9, 5, 5}), 0.0f);
    EXPECT_EQ(roofs.alpha_at({30, 5, 5}), 1.0f);
  }
}

// ── What is inside: objects ──

TEST_F(CullVolumeTest, StandingObjectsAreTestedHalfACellUpAndFlatOnesOnTheFloor) {
  auto upright = add({10.0f, 20.0f, 64.0f});
  auto sprite = put<genie::sprite_component>(*upright, "SpriteComponent");
  EXPECT_EQ(genie::cull_point(*upright, kCell), (vec3{10.0f, 20.0f, 80.0f}));
  (*sprite)["ground_orientation"_key] = "Flat"_key;
  EXPECT_EQ(genie::cull_point(*upright, kCell), (vec3{10.0f, 20.0f, 64.0f}));

  auto words = add({0.0f, 0.0f, 0.0f});
  auto text = put<genie::text_component>(*words, "TextComponent");
  EXPECT_EQ(genie::cull_point(*words, kCell), (vec3{0.0f, 0.0f, 16.0f}));
  (*text)["ground_orientation"_key] = "Flat"_key;
  EXPECT_EQ(genie::cull_point(*words, kCell), (vec3{0.0f, 0.0f, 0.0f}));

  auto card = add({0.0f, 0.0f, 32.0f});
  put<genie::tile_sprite_component>(*card, "TileSpriteComponent");
  EXPECT_EQ(genie::cull_point(*card, kCell), (vec3{0.0f, 0.0f, 48.0f}));
}

TEST_F(CullVolumeTest, TogetherTestsASubtreeAsOneAndIgnoreExemptsIt) {
  auto body = add({0.0f, 0.0f, 0.0f});
  auto head = make({0.0f, -40.0f, 0.0f});
  auto hat = make({0.0f, -20.0f, 0.0f});
  body->add_child("Head"_key, as_dynamic(head));
  head->add_child("Hat"_key, as_dynamic(hat));
  genie::cull_volume_set set(kCell);
  set.add(box({-10, -10, 0}, {10, 10, 32}, true));
  EXPECT_FLOAT_EQ(set.alpha_of(*body), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_of(*head), 0.0f);

  auto target = put<genie::cull_target_component>(*body, "CullTargetComponent");
  EXPECT_FLOAT_EQ(set.alpha_of(*head), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_of(*hat), 1.0f);

  // The nearest one up the tree wins.
  put<genie::cull_target_component>(*head, "CullTargetComponent");
  EXPECT_FLOAT_EQ(set.alpha_of(*body), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_of(*hat), 0.0f);

  (*target)["response"_key] = "Ignore"_key;
  body->pose()->set_position(500.0f, 0.0f);
  EXPECT_FLOAT_EQ(set.alpha_of(*body), 1.0f);
  EXPECT_FLOAT_EQ(set.alpha_of(*hat), 0.0f);
}

// ── What is inside: tiles ──

TEST_F(CullVolumeTest, TheBoxHeightChoosesBetweenFloorsWallsAndRoof) {
  auto map = add_map({});
  map->set_tiles({{0, 0}}, {1});
  map->set_tiles({{0, 0}}, {1}, std::nullopt, {tile_face::south, 0});
  const face_ref floor{}, roof{tile_face::floor, 3}, ramp{tile_face::ramp_east, 0};
  auto holds = [&](float lo, float hi, face_ref at) {
    genie::cull_volume_set set(kCell);
    set.add(box({0, 0, lo * kCell}, {kCell, kCell, hi * kCell}));
    return set.for_map(*map).alpha({0, 0}, at) == 0.0f;
  };
  struct row {
    float lo, hi;
    bool floor, walls, roof;
  };
  for (const row& r : {row{0.0f, 3.0f, true, true, false}, row{0.25f, 3.0f, false, true, false},
           row{0.0f, 0.25f, true, false, false}, row{3.0f, 5.0f, false, false, true}}) {
    SCOPED_TRACE(r.lo);
    EXPECT_EQ(holds(r.lo, r.hi, floor), r.floor);
    EXPECT_EQ(holds(r.lo, r.hi, ramp), r.floor);
    EXPECT_EQ(holds(r.lo, r.hi, roof), r.roof);
    // Every side of a block alike, on each storey.
    for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      for (int32_t level = 0; level < 3; ++level)
        EXPECT_EQ(holds(r.lo, r.hi, {side, level}), r.walls);
  }
}

TEST_F(CullVolumeTest, MapRangesAgreeWithTheirPointsForRandomBoxes) {
  std::vector<std::shared_ptr<genie::tilemap_component>> maps{add_map({}), add_map({75.0f, -40.0f, 64.0f}),
      add_map({16.0f, 8.0f, 0.0f}, 8.0f),          // subdivided
      add_map({3.5f, 7.25f, 10.0f}, 20.0f, false)}; // off the scene grid
  auto mirrored = add_map({64.0f, 0.0f, 0.0f});
  (*mirrored)["flip_x"_key] = true;
  (*mirrored)["flip_pivot"_key] = std::vector<float>{5.0f, 5.0f};
  maps.push_back(mirrored);
  auto turned = add_map({10.0f, 10.0f, 0.0f}, 16.0f, false);
  turned->owner()->pose()->set_rotation(0.5f);
  maps.push_back(turned);

  std::mt19937 rng(67);
  std::uniform_real_distribution<float> corner(-300.0f, 300.0f), extent(1.0f, 400.0f), height(-100.0f, 100.0f),
      weight(0.05f, 1.0f);
  std::uniform_int_distribution<int> coin(0, 1);
  int whole_chunks = 0;
  for (int round = 0; round < 40; ++round) {
    genie::cull_volume_set set(kCell);
    for (int i = 0; i <= round % 4; ++i) {
      vec3 lo{corner(rng), corner(rng), height(rng)};
      if (coin(rng)) // on the lattice, where bounds and centres could meet
        lo = {std::round(lo.x / 16.0f) * 16.0f, std::round(lo.y / 16.0f) * 16.0f, std::round(lo.z / 16.0f) * 16.0f};
      set.add(box(lo, lo + vec3{extent(rng), extent(rng), extent(rng)}, coin(rng) == 1, coin(rng) ? 1.0f : weight(rng)));
    }
    for (size_t m = 0; m < maps.size(); ++m) {
      const genie::tilemap_component& map = *maps[m];
      const genie::map_cull cull = set.for_map(map);
      for (const face_ref at : {face_ref{}, face_ref{tile_face::floor, -2}, face_ref{tile_face::south, 0},
               face_ref{tile_face::east, -1}, face_ref{tile_face::ramp_north, 1}, face_ref{tile_face::west, 2}}) {
        for (int32_t cy = -1; cy <= 1; ++cy) {
          for (int32_t cx = -1; cx <= 1; ++cx) {
            const std::optional<float> all = cull.alpha_over({cx, cy}, at);
            whole_chunks += all.has_value();
            for (int32_t i = 0; i < genie::kTileChunkSize * genie::kTileChunkSize; i += 7) {
              const tile_coord c{cx * genie::kTileChunkSize + i % genie::kTileChunkSize,
                  cy * genie::kTileChunkSize + i / genie::kTileChunkSize};
              const float expected = set.alpha_at(face_point(map, c, at));
              ASSERT_EQ(cull.alpha(c, at), expected)
                  << "map " << m << " round " << round << " cell " << c.x << "," << c.y << " level " << at.level;
              if (all) {
                ASSERT_EQ(*all, expected);
              }
            }
          }
        }
      }
    }
  }
  EXPECT_GT(whole_chunks, 1000);
}

TEST_F(CullVolumeTest, ATargetTakesAMapAsOneOrExemptsIt) {
  auto map = add_map({});
  genie::cull_volume_set set(kCell);
  set.add(box({100, 100, 0}, {200, 200, 32}));
  EXPECT_FLOAT_EQ(set.for_map(*map).alpha({4, 4}, {}), 0.0f);
  EXPECT_FLOAT_EQ(set.for_map(*map).alpha({0, 0}, {}), 1.0f);
  auto target = put<genie::cull_target_component>(*map->owner(), "CullTargetComponent");
  EXPECT_FLOAT_EQ(set.for_map(*map).alpha({4, 4}, {}), 1.0f);
  map->owner()->pose()->set_position(150.0f, 150.0f);
  EXPECT_EQ(set.for_map(*map).alpha_over({7, 7}, {tile_face::floor, 9}), 0.0f);
  (*target)["response"_key] = "Ignore"_key;
  EXPECT_EQ(set.for_map(*map).alpha_over({0, 0}, {}), 1.0f);
}
