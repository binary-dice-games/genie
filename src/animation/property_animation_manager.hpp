// MIT License © 2026 Binary Dice Games
/**
 * @file property_animation_manager.hpp
 * @brief genie::property_animation_manager -- per-session driver of every
 *        `animation_component` (spec/37_animation_system/DESIGN.md section 6).
 */
#pragma once

#include "src/animation/animation_binding.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class scene;
class animation_component;
class property_animation_manager;
using property_animation_manager_ptr = std::shared_ptr<property_animation_manager>;

/**
 * @brief Owns the live playback state of the animation components, which
 *        hold only data. Render-thread only, like the other per-frame
 *        managers. Tracks are bound by name every time they are applied, so
 *        structural changes need no invalidation.
 */
class property_animation_manager {
 public:
  property_animation_manager(event_manager_ptr events, asset_manager_ptr assets)
      : events_(std::move(events)), assets_(std::move(assets)) {}

  /// @brief Advance by the wall-clock time since the last tick (clamped).
  void tick(scene& sc);
  /// @brief Advance by exactly @p dt_seconds (tests, single steps).
  void debug_step(scene& sc, float dt_seconds);
  /// @brief Restart the frame clock (see animation_manager::reset_clock()).
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale (spec/44_game_ui section 9.5):
  ///        frame deltas are multiplied by it. Null = real time.
  void set_game_time(game_time_ptr time) { game_time_ = std::move(time); }
  /// @brief Forget all playback state (scene change, leaving play mode).
  void release_scene_state();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

 private:
  game_time_ptr game_time_; ///< set_game_time()
  /// One animation being played.
  struct source {
    std::string name;
    float time = 0.0f;
    std::optional<bool> loop;
    bool finished = false;
  };

  struct state {
    /// The asset of the component's path, kept once it has content.
    std::string asset_path;
    asset_ptr asset;
    uint64_t asset_epoch = 0;
    std::optional<source> current;
    /// The animation fading out. Empty while `frozen` is the source.
    std::optional<source> outgoing;
    /// Values captured when a fade interrupted a fade, and the animations
    /// that produced them.
    std::map<property_id, anim_value> frozen;
    std::vector<std::string> frozen_clips;
    float fade_time = 0.0f;
    float fade_length = 0.0f;
    bool paused = false;
    bool dirty = false; ///< Apply once even though time does not advance.
    bool autoplay_checked = false;
    std::map<property_id, anim_value> rest;    ///< Before the first write.
    std::map<property_id, anim_value> applied; ///< Last written.
    std::set<std::string> warned;
    int32_t revision = -1;
    const scene* owner = nullptr;

    bool fading() const { return outgoing.has_value() || !frozen_clips.empty(); }
    void end_fade() {
      outgoing.reset();
      frozen.clear();
      frozen_clips.clear();
    }
  };

  struct clock_state {
    std::chrono::steady_clock::time_point last;
    bool has_last = false;
    uint64_t generation = 0;
  };

  struct sample_entry {
    property_ref property;
    anim_value value;
  };
  using samples = std::map<property_id, sample_entry>;

  void step(scene& sc, float dt);
  void advance(object& obj, animation_component& comp, state& st, float dt);
  void handle_requests(object& obj, animation_component& comp, state& st, const animation_data& data);
  void start(object& obj, animation_component& comp, state& st, const animation_data& data,
      const std::string& name, float fade, std::optional<bool> loop);
  void restore(object& obj, state& st, const animation_data& data);
  /// @return Whether a non-looping animation finished in this step.
  bool advance_source(source& src, const anim_clip& clip, float dt);
  samples sample(object& obj, state& st, const anim_clip& clip, const source& src);
  /// Blend the fading-out side into @p values by the fade's weight.
  void cross_fade(object& obj, state& st, const animation_data& data, samples& values, float source_dt, float dt);
  void warn_once(object& obj, state& st, const std::string& message);
  void fire(object& obj, const std::string& animation, bool is_start);

  event_manager_ptr events_;
  asset_manager_ptr assets_;
  std::unordered_map<bison::hash_t, state> states_;
  std::unordered_map<const scene*, clock_state> clocks_;
  uint64_t clock_generation_ = 0;
  float clock_preroll_ = 0.0f;
};

} // namespace bdg::genie
