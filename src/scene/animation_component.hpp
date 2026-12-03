// MIT License © 2026 Binary Dice Games
/**
 * @file animation_component.hpp
 * @brief genie::animation_component -- plays the animations of an
 *        `AnimationAsset` on its object's subtree
 *        (spec/37_animation_system/DESIGN.md section 5), registered as
 *        "AnimationComponent".
 */
#pragma once

#include "src/scene/component.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief A playback request, consumed by `property_animation_manager`.
struct animation_request {
  enum class kind_t { play, pause, resume, stop, seek };
  kind_t kind = kind_t::play;
  std::string name;
  float seconds = -1.0f; ///< Fade (play, <0 = "blend_time") or time (seek).
  std::optional<bool> loop;
  bool restore = false;
};

/// @brief What the manager last knew about playback, for queries.
struct animation_status {
  bool playing = false;
  std::string current;
  float time = 0.0f;
};

/**
 * @brief Data-only component (spec 11/14 convention): fields `"asset"`,
 *        `"animation"`, `"autoplay"`, `"speed"`, `"blend_time"`. The methods
 *        queue requests the manager applies on its next tick; the queue and
 *        status are transient: not copied and not saved.
 */
class animation_component : public component {
 public:
  explicit animation_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<animation_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  std::string asset_path() const { return get_as<std::string>(bison::key_t{"asset"}, std::string{}); }
  std::string autoplay_animation() const { return get_as<std::string>(bison::key_t{"animation"}, std::string{}); }
  bool autoplay() const { return get_as<bool>(bison::key_t{"autoplay"}, true); }
  float speed() const { return get_as<float>(bison::key_t{"speed"}, 1.0f); }
  float blend_time() const { return get_as<float>(bison::key_t{"blend_time"}, 0.0f); }

  /// @brief Start @p name from its first frame, cross-fading over @p fade
  ///        seconds (negative = "blend_time"). @p loop overrides the
  ///        animation's own setting.
  void play(const std::string& name, float fade = -1.0f, std::optional<bool> loop = std::nullopt);
  /// @brief Freeze time.
  void pause();
  void resume();
  /// @brief End playback; @p restore returns properties to their rest values.
  void stop(bool restore = false);
  /// @brief Jump to @p seconds within the current animation.
  void seek(float seconds);

  bool is_playing() const { return status_.playing; }
  const std::string& current() const { return status_.current; }
  float time() const { return status_.time; }

  /// @name Manager side
  /// @{
  std::vector<animation_request> take_requests() { return std::exchange(requests_, {}); }
  void set_status(animation_status status) { status_ = std::move(status); }
  /// @}

 private:
  std::vector<animation_request> requests_;
  animation_status status_;
};

void register_animation_component();

} // namespace bdg::genie
