// MIT License © 2026 Binary Dice Games
/**
 * @file demo_mover.hpp
 * @brief A small predicted character for trying client-side prediction
 *        (spec/46_network_prediction) in `scenes/prediction.scene`.
 *
 * A temporary demo: spec/47_gameplay_characters replaces it with the
 * engine's player controller.
 */
#pragma once

#include "src/net/prediction.hpp"
#include "src/scene/component.hpp"

#include <functional>

namespace bdg::genie::demo {

/**
 * @brief `"DemoMoverComponent"`: walks and dashes inside a rectangle.
 *
 * Fields: `"speed"` (units/s), `"dash_distance"`, `"dash_cooldown"` (s),
 * `"bounds_min"` / `"bounds_max"` (the walls), `"cooldown"` (runtime).
 */
class demo_mover_component : public component {
 public:
  explicit demo_mover_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<demo_mover_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/// @brief One frame of controls.
struct mover_input {
  float x = 0.0f;
  float y = 0.0f;
  bool dash = false; ///< held; the simulation acts on the press
};

/// @brief Predicts objects carrying a `DemoMoverComponent`.
class demo_mover_simulation : public predicted_simulation {
 public:
  /// @param read  This app's controls, read when a command is sampled.
  explicit demo_mover_simulation(std::function<mover_input()> read) : read_(std::move(read)) {}

  bison::key_t component_class() const override;
  void latch_input(object& obj) override;
  void sample_input(object& obj, std::vector<std::byte>& command) override;
  void clear_presses(std::vector<std::byte>& command) const override;
  void step(object& obj, std::span<const std::byte> command, const sim_step& s) override;
  void save(const object& obj, std::vector<std::byte>& state) const override;
  void load(object& obj, std::span<const std::byte> state) override;
  float error(std::span<const std::byte> a, std::span<const std::byte> b) const override;
  bool owns_field(bison::key_t component, bison::key_t field) const override;

 private:
  std::function<mover_input()> read_;
  bool was_down_ = false;
  bool pressed_ = false; ///< a dash press no command has carried yet
};

/// @brief Registers the demo's component classes (the extension and tests).
void register_demo_classes();

} // namespace bdg::genie::demo
