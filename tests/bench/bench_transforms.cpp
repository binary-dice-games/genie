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

  // Spawns into the populated layer, each followed by a component query as
  // a frame would make (section 3.4): O(subtree) each, not O(layer). The
  // queried class has no instances, so only an index rebuild costs.
  int visited = 0;
  auto query = [&] {
    lyr->for_each_component<genie::pose_component>("LightComponent"_key,
        [&visited](genie::object&, genie::pose_component&) { ++visited; });
  };
  query();
  constexpr int kSpawns = 1000;
  const auto s0 = std::chrono::steady_clock::now();
  for (int i = 0; i < kSpawns; ++i) {
    auto obj = make_posed("s", static_cast<float>(i));
    lyr->add_object(bdg::bison::key_t{("s" + std::to_string(i)).c_str()}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    query();
  }
  const auto s1 = std::chrono::steady_clock::now();
  std::printf("spawn + component query into %zu objects: %.4f ms per spawn\n", all.size(),
              std::chrono::duration<double, std::milli>(s1 - s0).count() / kSpawns);

  // The old add_object() relinked the whole layer and rebuilt the index.
  constexpr int kRelinks = 50;
  const auto r0 = std::chrono::steady_clock::now();
  for (int i = 0; i < kRelinks; ++i) {
    auto obj = make_posed("o", static_cast<float>(i));
    lyr->add_object(bdg::bison::key_t{("o" + std::to_string(i)).c_str()}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    lyr->link_objects();
    query();
  }
  const auto r1 = std::chrono::steady_clock::now();
  std::printf("same with a full relink (the old add_object): %.4f ms per spawn\n",
              std::chrono::duration<double, std::milli>(r1 - r0).count() / kRelinks);
  std::printf("(sink %f, visited %d)\n", sink, visited);
  return 0;
}
