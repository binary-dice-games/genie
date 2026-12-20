// MIT License © 2026 Binary Dice Games
/**
 * @file bench_transforms.cpp
 * @brief Times `object::world_transform()`/`draw_transform()` over a
 *        scene of 10,000 objects in chains of four
 *        (spec/59_main_loop_performance/DESIGN.md section 3.3).
 */
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/server/genie_registry.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

std::shared_ptr<genie::object> make_posed(const std::string& name, float x) {
  auto obj = genie::object::create(name);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  pose->set_position(x, 1.0f);
  pose->set_rotation(0.1f);
  return obj;
}

} // namespace

int main() {
  genie::register_engine_classes();
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  std::vector<genie::object*> all;
  constexpr int kChains = 2500;
  constexpr int kDepth = 4;
  for (int c = 0; c < kChains; ++c) {
    auto root = make_posed("r" + std::to_string(c), static_cast<float>(c));
    genie::object* parent = root.get();
    all.push_back(parent);
    lyr->add_object(bdg::bison::key_t{("r" + std::to_string(c)).c_str()}, dynamic_ptr{std::static_pointer_cast<dynamic>(root)});
    for (int d = 1; d < kDepth; ++d) {
      auto child = make_posed("c", 1.0f);
      genie::object* raw = child.get();
      parent->add_child("c"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
      all.push_back(raw);
      parent = raw;
    }
  }

  float sink = 0.0f;
  for (int pass = 0; pass < 2; ++pass) {
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kFrames = 20;
    for (int f = 0; f < kFrames; ++f)
      for (auto* o : all) {
        sink += o->world_transform().tx;
        sink += o->draw_transform().ty;
      }
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / kFrames;
    std::printf("world+draw transform, %zu objects (chains of %d): %.3f ms/frame\n", all.size(), kDepth, ms);
  }
  std::printf("(sink %f)\n", sink);
  return 0;
}
