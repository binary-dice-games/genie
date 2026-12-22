// MIT License © 2026 Binary Dice Games
/**
 * @file bench_physics.cpp
 * @brief Times `physics_manager` steps of a settling pile of 3,000 bodies
 *        with 1, 2 and 4 solver workers
 *        (spec/59_main_loop_performance/DESIGN.md section 4.3).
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

void add_body(genie::layer& lyr, const std::string& name, float x, float y, bdg::bison::key_t type, float w,
    float h) {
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

} // namespace

int main() {
  genie::register_engine_classes();
  for (int32_t workers : {GENIE_BENCH_WORKERS})
    std::printf("physics: %d bodies, %d worker(s): %.2f ms/step\n", GENIE_BENCH_BODIES, workers, ms_per_step(workers));
}
