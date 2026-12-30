// MIT License © 2026 Binary Dice Games
/**
 * @file bench_physics.cpp
 * @brief Times `physics_manager` steps of a settling pile of 3,000 bodies
 *        with 1, 2 and 4 solver workers
 *        (spec/59_main_loop_performance/DESIGN.md section 4.3), and 16
 *        rolling balls at higher step rates (spec/11_physics/DESIGN.md).
 */
#include "src/events/event_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

#ifndef GENIE_BENCH_WORKERS
#define GENIE_BENCH_WORKERS 1, 2, 4
#endif
#ifndef GENIE_BENCH_BODIES
#define GENIE_BENCH_BODIES 3000
#endif
#ifndef GENIE_BENCH_STEPS
#define GENIE_BENCH_STEPS 120
#endif

namespace {

genie::rigidbody_component* add_body(genie::layer& lyr, const std::string& name, float x, float y,
    bdg::bison::key_t type, float w, float h) {
  auto obj = genie::object::create(name);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = type;
  (*rb)["width"_key] = w;
  (*rb)["height"_key] = h;
  obj->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  lyr.add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  return rb.get();
}

double ms_per_step(int32_t workers) {
  auto physics = genie::physics_manager::instantiate(genie::event_manager::instantiate());
  physics->set_workers(workers);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*sc)["cell_size"_key] = 1.0f;
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  add_body(*lyr, "Floor", 0.0f, 5.0f, "Static"_key, 200.0f, 10.0f);
  add_body(*lyr, "Left", -100.0f, -40.0f, "Static"_key, 4.0f, 90.0f);
  add_body(*lyr, "Right", 100.0f, -40.0f, "Static"_key, 4.0f, 90.0f);
  for (int i = 0; i < GENIE_BENCH_BODIES; ++i)
    add_body(*lyr, "B" + std::to_string(i), -95.0f + static_cast<float>(i % 95) * 2.0f, -2.0f - static_cast<float>(i / 95) * 2.1f,
        "Dynamic"_key, 1.5f, 1.5f);
  for (int i = 0; i < 30; ++i) // settle into contact
    physics->debug_step(*sc, 1.0f / 60.0f);
  const int steps = GENIE_BENCH_STEPS;
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < steps; ++i)
    physics->debug_step(*sc, 1.0f / 60.0f);
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / steps;
}

/// @brief Milliseconds for a 1/60 s frame of a table with 16 balls of radius 2
///        rolling at @p step_rate, while they all move.
double ms_per_ball_frame(int32_t step_rate) {
  auto physics = genie::physics_manager::instantiate(genie::event_manager::instantiate());
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  add_body(*lyr, "Top", 0.0f, -41.0f, "Static"_key, 164.0f, 10.0f);
  add_body(*lyr, "Bottom", 0.0f, 41.0f, "Static"_key, 164.0f, 10.0f);
  add_body(*lyr, "Left", -77.0f, 0.0f, "Static"_key, 10.0f, 92.0f);
  add_body(*lyr, "Right", 77.0f, 0.0f, "Static"_key, 10.0f, 92.0f);
  std::vector<genie::rigidbody_component*> balls;
  for (int i = 0; i < 16; ++i) {
    auto* rb = add_body(*lyr, "Ball" + std::to_string(i), -60.0f + static_cast<float>(i % 8) * 16.0f,
        i < 8 ? -12.0f : 12.0f, "Dynamic"_key, 4.0f, 4.0f);
    (*rb)["shape"_key] = "Circle"_key;
    (*rb)["radius"_key] = 2.0f;
    (*rb)["friction"_key] = 0.0f;
    (*rb)["restitution"_key] = 1.0f;
    (*rb)["gravity_scale"_key] = 0.0f;
    balls.push_back(rb);
  }
  const float dt = 1.0f / static_cast<float>(step_rate);
  physics->debug_step(*sc, dt);
  for (size_t i = 0; i < balls.size(); ++i)
    balls[i]->set_linear_velocity(i % 2 ? 120.0f : -120.0f, 35.0f + 5.0f * static_cast<float>(i));
  const int frames = 300;
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < frames * step_rate / 60; ++i)
    physics->debug_step(*sc, dt);
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / frames;
}

} // namespace

int main() {
  genie::register_engine_classes();
  for (int32_t workers : {GENIE_BENCH_WORKERS})
    std::printf("physics: %d bodies, %d worker(s): %.2f ms/step\n", GENIE_BENCH_BODIES, workers, ms_per_step(workers));
  for (int32_t rate : {60, 480, 1920})
    std::printf("physics: 16 rolling balls, %d steps a second: %.3f ms/frame\n", rate, ms_per_ball_frame(rate));
}
