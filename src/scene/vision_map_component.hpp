// MIT License © 2026 Binary Dice Games
/**
 * @file vision_map_component.hpp
 * @brief genie::vision_map_component -- per-cell visible / explored /
 *        illuminated state over a ground grid (spec/52_visibility/DESIGN.md
 *        section 3.5), registered as "VisionMapComponent".
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"
#include "src/vision/vision_memory.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace bdg::genie {

class object;
class tilemap_component;

/**
 * @brief A vision map: a tilemap's own grid on a tilemap object, else a grid
 *        of `"cell_size"` cells.
 *
 * The cells live in a `vision_memory` owned by `vision_manager` (so they
 * survive a scene reload and go into save games); the component holds a
 * pointer to it, attached on the first tick.
 */
class vision_map_component : public component {
 public:
  explicit vision_map_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<vision_map_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  vec2 cell_size() const;
  uint32_t channel() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, channel_field_, bison::key_t{"channel"}, 1));
  }
  float memory_time() const { return cached_field_or<float>(*this, memory_field_, bison::key_t{"memory_time"}, 30.0f); }
  float explore_threshold() const {
    return std::clamp(cached_field_or<float>(*this, explore_field_, bison::key_t{"explore_threshold"}, 0.2f), 0.0f, 1.0f);
  }
  bool persist() const { return cached_field_or<bool>(*this, persist_field_, bison::key_t{"persist"}, true); }
  float light_threshold() const {
    return cached_field_or<float>(*this, threshold_field_, bison::key_t{"light_threshold"}, 0.1f);
  }

  const std::shared_ptr<vision_memory>& memory() const { return memory_; }
  void attach_memory(std::shared_ptr<vision_memory> memory) { memory_ = std::move(memory); }

  /// @brief The state of cell @p c (all clear before the first tick).
  vision_cell cell(tile_coord c) const { return memory_ ? memory_->get(c) : vision_cell{}; }
  bool is_visible(tile_coord c) const { return cell(c).visible > 0; }
  bool is_explored(tile_coord c) const { return cell(c).explored > 0; }

  /// @brief Lit at least to `"light_threshold"`, seen or not.
  bool is_illuminated(tile_coord c) const {
    const uint8_t level = cell(c).illuminated;
    return level > 0 && static_cast<float>(level) / 255.0f >= light_threshold();
  }

  /// @brief The object this component is attached to, or null.
  object* owner() const;

 private:
  std::shared_ptr<vision_memory> memory_;
  mutable bison::field* cell_size_field_ = nullptr;
  mutable bison::field* channel_field_ = nullptr;
  mutable bison::field* memory_field_ = nullptr;
  mutable bison::field* explore_field_ = nullptr;
  mutable bison::field* persist_field_ = nullptr;
  mutable bison::field* threshold_field_ = nullptr;
};

/// @brief The grid of a vision map: local cell geometry, local-to-world and
///        the sibling tilemap it follows (null: the map's own cells).
struct vision_grid {
  tile_grid grid;
  transform2d to_world;
  tilemap_component* map = nullptr;
};

/// @brief The grid of @p comp on @p owner.
vision_grid vision_map_grid(const vision_map_component& comp, const object& owner);

/// @brief Registers `"VisionMapComponent"`; safe to call more than once.
void register_vision_map_component();

} // namespace bdg::genie
