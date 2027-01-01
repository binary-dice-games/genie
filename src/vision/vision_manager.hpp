// MIT License © 2026 Binary Dice Games
/**
 * @file vision_manager.hpp
 * @brief genie::vision_manager -- what viewers see: queries, vision maps,
 *        tracked objects and their save data
 *        (spec/52_visibility/DESIGN.md section 3.2). Geometry only, so it
 *        works headless.
 */
#pragma once

#include "src/config/game_time.hpp"
#include "src/persistence/save_participant.hpp"
#include "src/vision/sight.hpp"
#include "src/vision/vision_memory.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

class asset_manager;
class event_manager;
class layer;
class object;
class scene;
class scene_manager;

class frame_occluders;
class vision_manager;
using vision_manager_ptr = std::shared_ptr<vision_manager>;

/**
 * @brief Session-scoped sight service (`"__GenieVisionManager"`).
 *
 * `tick()` runs after simulation and before rendering: it updates the vision
 * maps and the tracked objects and sends `sight_visible` / `sight_hidden`
 * events. Queries work any time, from current positions. A scene with no
 * sight component costs one index lookup per layer and tick.
 */
class vision_manager : public bison::dynamic, public save_participant {
 public:
  static vision_manager_ptr instantiate(std::shared_ptr<event_manager> events);
  vision_manager(bison::dynamic&& base, std::shared_ptr<event_manager> events);
  ~vision_manager() override;

  void set_asset_manager(std::shared_ptr<asset_manager> assets) {
    assets_ = std::move(assets);
  }
  void set_scene_manager(std::weak_ptr<scene_manager> scenes) {
    scenes_ = std::move(scenes);
  }
  void set_game_time(game_time_ptr time) {
    time_ = std::move(time);
  }

  // ── Frame ──────────────────────────────────────────────────────────────

  /// @brief `tick(sc, dt)` with the scaled time since the last call.
  void tick(scene& sc);
  /// @brief Updates maps and tracked objects of @p sc by @p dt game seconds.
  void tick(scene& sc, float dt);
  /// @brief Restarts the frame clock, as if @p preroll seconds had passed.
  void reset_clock(float preroll = 0.0f);
  /// @brief Forgets every map cell (new play session, `reset_globals`).
  void reset();
  /// @brief Returns the tracked objects of @p sc to "not evaluated" (drawn).
  void reset_targets(scene& sc);

  // ── Queries (DESIGN 5.1) ───────────────────────────────────────────────

  /// @brief Whether an eye of @p channel sees world point @p p now.
  bool can_see(scene& sc, vec2 p, uint32_t channel = 1);
  /// @brief The closest any eye of @p channel came to seeing @p p.
  sight::verdict why(scene& sc, vec2 p, uint32_t channel = 1);
  /// @brief Fraction of @p obj's sample points seen by @p channel.
  float visibility_of(scene& sc, object& obj, uint32_t channel = 1);
  /// @brief Whether no occluder of @p mask standing on @p level crosses the
  ///        segment. Needs no eye.
  bool line_of_sight(scene& sc, vec2 a, vec2 b, uint32_t mask = 1, int32_t level = 0);
  /// @brief The illumination level (DESIGN 3.3) at @p p.
  float light_level(scene& sc, vec2 p);

  // ── Memory writes (DESIGN 5.1) ─────────────────────────────────────────

  /// @brief Marks cells [x0, y0, ...] of map object @p map_id of @p sc as
  ///        explored. A trailing odd value is ignored.
  void reveal(scene& sc, bison::key_t map_id, const std::vector<int32_t>& cells);
  /// @brief Forgets every cell of map object @p map_id of @p sc, or of every
  ///        map of every scene when @p map_id is 0.
  void clear(scene& sc, bison::key_t map_id = {});

  /// @brief The active scene, for the reflected methods (null without one).
  scene* active_scene_for_methods() const;

  /// @brief The memory of map object @p object_id of the scene named
  ///        @p scene_name, created empty on first use.
  std::shared_ptr<vision_memory> memory_of(
      bison::key_t scene_name,
      bison::key_t object_id);

  /// @brief Game seconds of sight simulation.
  double clock() const {
    return clock_;
  }

  /// @brief Occlusion rows built since construction (tests).
  size_t rows_built() const {
    return rows_built_;
  }

  // ── Save data ──────────────────────────────────────────────────────────

  bison::dynamic_ptr capture() override;
  void restore(const bison::dynamic_ptr& data) override;

 private:
  struct world {
    std::vector<sight::eye> eyes;
    std::vector<sight::light> lights;
  };
  struct map_record {
    std::shared_ptr<vision_memory> memory;
    bool persist = true;
  };
  using map_key = std::pair<uint32_t, uint32_t>; ///< Scene name, object id.

  world gather(scene& sc, bool need_lights);
  std::vector<sight::eye> gather_eyes(scene& sc, frame_occluders& occluders);
  std::vector<sight::light> gather_lights(scene& sc, frame_occluders& occluders);
  const std::vector<occlusion::texel>& row_for(
      std::vector<occlusion::edge>& edges,
      vec2 origin,
      float range,
      uint32_t mask,
      float bias);
  void resolve_tilesets(layer& lyr);
  bool occluders_of(
      frame_occluders& occluders,
      layer& lyr,
      const rect& bounds,
      int32_t level,
      std::vector<occlusion::edge>& out);
  void update_maps(scene& sc, const world& w);
  void update_targets(scene& sc, const world& w, float dt);
  float visibility_in(const world& w, object& obj, uint32_t channel) const;
  bison::key_t name_of(const scene& sc) const;

  std::shared_ptr<event_manager> events_;
  std::shared_ptr<asset_manager> assets_;
  std::weak_ptr<scene_manager> scenes_;
  game_time_ptr time_;

  std::map<map_key, map_record> maps_;
  std::unordered_map<uint64_t, std::vector<occlusion::texel>> rows_;
  size_t rows_built_ = 0;
  double clock_ = 0.0;
  float since_map_update_ = 0.0f;
  bool map_updated_ = false;
  std::optional<std::chrono::steady_clock::time_point> last_tick_;
  float preroll_ = 0.0f;
  bool warned_no_eye_ = false;
  bool warned_viewer_cap_ = false;
};

/// @brief Registers `"__GenieVisionManager"`; safe to call more than once.
void register_vision_manager();

} // namespace bdg::genie
