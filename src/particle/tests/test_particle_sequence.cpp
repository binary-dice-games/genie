// MIT License © 2026 Binary Dice Games
/// @file test_particle_sequence.cpp
/// @brief An emitter that uses none of the newer fields gives exactly the
///        particles it always gave (spec/73_particle_shapes/DESIGN.md
///        section 2). The numbers were recorded before that project.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

template <class T>
std::shared_ptr<T> add(genie::object& obj, bison::key_t klass) {
  auto comp = dynamic::instantiate<T>("genie"_key, klass);
  obj.set_component(klass, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
  return comp;
}

struct expected {
  size_t index;
  float x, y, size, r, age;
};

} // namespace

TEST(ParticleSequence, IsWhatItWasBeforeShapes) {
  genie::register_engine_classes();
  auto particles = genie::particle_manager::instantiate(genie::event_manager::instantiate(), nullptr, nullptr);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  auto obj = genie::object::create("emitter");
  (*obj)["id"_key] = bison::key_t{4242U};
  auto pose = add<genie::pose_component>(*obj, "PoseComponent"_key);
  pose->set_position(30.0f, -20.0f);
  pose->set_rotation(0.7f);
  auto emitter = add<genie::particle_emitter_component>(*obj, "ParticleEmitterComponent"_key);
  (*emitter)["spawn_rate"_key] = 90.0f;
  (*emitter)["life"_key] = std::vector<float>{0.5f, 1.2f};
  (*emitter)["initial_speed"_key] = std::vector<float>{20.0f, 80.0f};
  (*emitter)["initial_direction_spread_degrees"_key] = 50.0f;
  (*emitter)["size"_key] = std::vector<float>{2.0f, 9.0f};
  (*emitter)["tint_min"_key] = std::vector<float>{0.0f, 0.0f, 0.0f, 1.0f};
  lyr->add_object("e"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto forces = genie::object::create("forces");
  add<genie::pose_component>(*forces, "PoseComponent"_key)->set_position(60.0f, 40.0f);
  auto wind = add<genie::particle_force_field_component>(*forces, "ParticleForceFieldComponent"_key);
  (*wind)["turbulence"_key] = 40.0f;
  auto attractor = add<genie::particle_attractor_component>(*forces, "ParticleAttractorComponent"_key);
  (*attractor)["shape"_key] = "Line"_key;
  (*attractor)["length"_key] = 80.0f;
  lyr->add_object("f"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(forces)});

  for (int i = 0; i < 100; ++i)
    particles->debug_step(*sc, 1.0f / 60.0f);
  std::vector<genie::particle_manager::particle_draw_info> got;
  particles->for_each_live_particle(
      bison::key_t{4242U}, [&](const genie::particle_manager::particle_draw_info& p) { got.push_back(p); });
  const std::vector<expected> want = {
      {0, 123.155052f, 72.4359589f, 5.89765024f, 0.865940988f, 1.06666636f},
      {25, 52.9330406f, -4.98922443f, 8.48931694f, 0.35064435f, 0.566666782f},
      {38, 61.0033493f, -2.63221216f, 5.9493618f, 0.846713305f, 0.416666806f},
      {75, 30.5698185f, -19.5051632f, 5.86179018f, 0.530263901f, 0.0166666675f},
  };
  ASSERT_EQ(got.size(), 76u);
  for (const expected& e : want) {
    SCOPED_TRACE(e.index);
    EXPECT_NEAR(got[e.index].world_position.x, e.x, 1e-3f);
    EXPECT_NEAR(got[e.index].world_position.y, e.y, 1e-3f);
    EXPECT_NEAR(got[e.index].size, e.size, 1e-4f);
    EXPECT_NEAR(got[e.index].tint.r, e.r, 1e-5f);
    EXPECT_NEAR(got[e.index].age, e.age, 1e-5f);
  }
}
