// MIT License © 2026 Binary Dice Games
/**
 * @file particle_fixture.hpp
 * @brief A scene with emitters and forces, stepped by hand, for the tests of
 *        spec/73_particle_shapes.
 */
#pragma once

#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie::test {

using namespace bdg::bison;

class particle_scene_test : public ::testing::Test {
 protected:
  using fields = std::initializer_list<std::pair<const char*, field>>;
  using draw_info = particle_manager::particle_draw_info;

  void SetUp() override {
    register_engine_classes();
    events_ = event_manager::instantiate();
    physics_ = physics_manager::instantiate(events_);
    particles_ = particle_manager::instantiate(events_, nullptr, physics_);
    scene_ = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    world_ = add_layer("World");
  }

  std::shared_ptr<layer> add_layer(const char* name, bool screen_space = false) {
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["screen_space"_key] = screen_space;
    scene_->add_layer(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return lyr;
  }

  /// An object with one component of class T; into @p parent, else a layer.
  template <class T>
  T& add(vec3 at, bison::key_t klass, fields values, std::shared_ptr<layer> lyr = {}, object* parent = nullptr) {
    const std::string name = "o" + std::to_string(++count_);
    auto obj = object::create(name);
    auto pose = dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    pose->set_position(at.x, at.y, at.z);
    auto comp = dynamic::instantiate<T>("genie"_key, klass);
    for (const auto& [key, value] : values)
      (*comp)[bison::key_t{key}] = value;
    obj->set_component(klass, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    if (parent)
      parent->add_child(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    else
      (lyr ? lyr : world_)->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    last_ = obj.get();
    return *comp;
  }
  particle_emitter_component& emitter(vec3 at, fields values, std::shared_ptr<layer> lyr = {},
      object* parent = nullptr) {
    auto& e = add<particle_emitter_component>(at, "ParticleEmitterComponent"_key, values, std::move(lyr), parent);
    id_ = last_->id();
    return e;
  }
  /// Emits @p n particles in its first step and no more.
  particle_emitter_component& burst(vec3 at, float n, fields values, std::shared_ptr<layer> lyr = {}) {
    auto& e = emitter(at, values, std::move(lyr));
    e["spawn_rate"_key] = 0.0f;
    e["burst_count"_key] = floats{n, n};
    return e;
  }
  particle_force_field_component& wind(vec3 at, fields values, std::shared_ptr<layer> lyr = {}) {
    return add<particle_force_field_component>(at, "ParticleForceFieldComponent"_key, values, std::move(lyr));
  }
  particle_attractor_component& attractor(vec3 at, fields values, std::shared_ptr<layer> lyr = {}) {
    return add<particle_attractor_component>(at, "ParticleAttractorComponent"_key, values, std::move(lyr));
  }

  void step(float dt = 0.0f, int times = 1) {
    for (int i = 0; i < times; ++i)
      particles_->debug_step(*scene_, dt);
  }
  std::vector<draw_info> live(bison::key_t id) const {
    std::vector<draw_info> out;
    particles_->for_each_live_particle(id, [&](const draw_info& p) { out.push_back(p); });
    return out;
  }
  std::vector<draw_info> live() const { return live(id_); }
  size_t count() const { return particles_->debug_live_particle_count(id_); }

  using floats = std::vector<float>;
  event_manager_ptr events_;
  physics_manager_ptr physics_;
  particle_manager_ptr particles_;
  scene_ptr scene_;
  std::shared_ptr<layer> world_;
  object* last_ = nullptr; ///< The object made last.
  bison::key_t id_{};      ///< Of the emitter made last.
  int count_ = 0;
};

} // namespace bdg::genie::test
