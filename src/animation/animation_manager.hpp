// MIT License © 2026 Binary Dice Games
/**
 * @file animation_manager.hpp
 * @brief genie::animation_manager -- per-session driver of every
 *        `animated_sprite_component`'s playback state, registered as
 *        "__GenieAnimationManager" in the "genie" bison namespace.
 */
#pragma once

#include <vector>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_ref.hpp"
#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace bdg::genie {

class scene;
class object;
class animated_sprite_component;
class tilemap_component;

class animation_manager;
using animation_manager_ptr = std::shared_ptr<animation_manager>;

/**
 * @brief Per-session singleton that advances every `animated_sprite_component`
 * in a scene (spec/14_animation/DESIGN.md's "`animation_manager`" section),
 * owning the live playback progress that component deliberately holds none of
 * -- mirrors `physics_manager`/`audio_manager`'s own "component holds zero live
 * engine state, this manager owns the id-keyed map" convention.
 *
 * Registered as `"__GenieAnimationManager"` in the `"genie"` bison
 * namespace. One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`/.../`physics_manager`) and reachable as
 * `genie::context::animation_manager`. Takes the session's `event_manager`
 * (to publish `"animation_start"`/`"animation_end"`) and `asset_manager`
 * (to resolve each component's `atlas_asset` and its animation's frame
 * list) as constructor dependencies, mirroring `audio_manager::instantiate(
 * assets, resource_dir)`'s sibling-manager-dependency shape.
 *
 * **Per-frame tick.** `tick()` is called once per loaded scene per frame,
 * from `genie::update_session()` (`src/imgui/genie_ui_renderer.cpp`) --
 * the same call-site shape `audio_manager`/`physics_manager` already use --
 * *before* `render_viewport_deferred()` draw
 * anything this frame (spec/14_animation/DESIGN.md's "`animation_manager`"
 * section explains why: unlike physics/audio's accepted one-frame lag, an
 * animated sprite's current frame is read back the very same frame it's
 * computed, via `current_frame_image_name()`, so it must already be current by
 * the time drawing happens).
 *
 * **Object ids are session-global**, not scoped to one scene
 * (`bison::rmi::shared::generate_id()`), so this manager keeps one flat
 * id-keyed track map rather than `physics_manager`'s per-scene
 * `world_state` map -- animation playback has no per-scene engine state
 * (no Box2D world, no miniaudio engine) to bucket by.
 *
 * **Sprite pivots** (spec/27_sprite_sorting/DESIGN.md section 3.6). Each
 * time an animated sprite shows a new frame whose atlas image has named
 * pivot points, the owner gets `on_sprite_points` (bison method call) and
 * `"sprite_points"` is published, with `"image"`, `"animation"` and
 * `"points"` (a dynamic of point name -> `[x, y]` in world coordinates,
 * placed on the object's `SpriteComponent` quad). Tilemaps do the same for
 * each cell whose animated tile changes to a frame with points, adding
 * `"cell"` (`[x, y]`); the animation clock is the map's `tile_time()`
 * at the time it was last drawn at.
 *
 * It also drives the tilemaps that do not follow the session clock
 * (spec/45_animated_tilemap/DESIGN.md section 3.2): every
 * `TileSpriteComponent`, and a map with `"loop"` off or one that has been
 * paused or `restart()`ed. A tile sprite whose page has animated tiles also
 * gets `on_animation_start`/`"animation_start"` when the page starts
 * playing. It sets their
 * `playback_time()`, and when a non-looping page's longest tile animation
 * ends it calls `on_animation_end` and publishes `"animation_end"` once, with
 * the page name as `"animation"`.
 */
class animation_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (no RMI methods to register on the
  ///        prototype).
  static animation_manager_ptr instantiate(event_manager_ptr events, asset_manager_ptr assets);

  /// @brief Construct from a bison base object, the session's event
  ///        manager, and its asset manager.
  animation_manager(bison::dynamic&& base, event_manager_ptr events, asset_manager_ptr assets);

  /**
   * @brief Restarts this manager's frame clock: the next tick() measures its
   *        time step from now minus @p preroll_seconds instead of from the
   *        previous tick(), so time spent paused (editor play mode, spec/
   *        21_editor_ux/DESIGN.md section 11) is not simulated in one jump.
   *        Call from the render thread, like tick().
   */
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale (spec/44_game_ui section 9.5):
  ///        frame deltas are multiplied by it. Null = real time.
  void set_game_time(game_time_ptr time) { game_time_ = std::move(time); }

  /**
   * @brief Advance every `animated_sprite_component` in @p sc by however much
   *        wall-clock time has elapsed since @p sc was last ticked, firing
   *        `on_animation_start`/`on_animation_end` (bison method calls) and
   *        publishing `"animation_start"`/`"animation_end"` through
   *        `event_manager` as playback starts/restarts or finishes --
   *        called once per loaded scene per frame (see the class doc
   *        comment).
   * @param sc  The scene to advance.
   */
  void tick(scene& sc);

  /// @brief Forget every playback state: the active scene changed
  ///        (spec/35_async_loading/DESIGN.md section 4).
  void release_scene_state();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

  /**
   * @brief Test-only: advance every `animated_sprite_component` in @p sc by
   *        exactly @p dt_seconds, immediately, bypassing the wall-clock
   *        accumulator `tick()` otherwise uses -- mirrors
   *        `physics_manager::debug_step()`.
   */
  void debug_step(scene& sc, float dt_seconds);

  /**
   * @brief The atlas image name of the frame currently being displayed for
   *        @p object_id's `animated_sprite_component` (e.g.
   *        `"enemy_attack_03"`), as of the most recent `tick()`/
   *        `debug_step()` call. For scripts, tools and tests: drawing uses
   *        the frame number the mesh holds (`shown_image()`).
   * @return Empty if @p object_id isn't currently tracked, has no
   *         `"animation"` selected, or the selected animation resolves to
   *         no frames.
   */
  std::string current_frame_image_name(bison::key_t object_id) const;

  /// @brief 0-based index into the current animation's frame list for
  ///        @p object_id. Test-only introspection hook.
  int32_t debug_current_frame_index(bison::key_t object_id) const;

  /// @brief Number of full play-throughs completed so far for
  ///        @p object_id's current (non-looping) animation. Test-only
  ///        introspection hook.
  int32_t debug_iterations_completed(bison::key_t object_id) const;

  /// @brief Whether @p object_id's current animation has finished (only
  ///        ever true for a non-looping animation that reached its
  ///        `"iterations"` count -- it then holds its last frame). Test-only
  ///        introspection hook.
  bool debug_is_finished(bison::key_t object_id) const;

 private:
  game_time_ptr game_time_; ///< set_game_time()
  struct anim_track {
    std::string animation; // Last-seen "animation" field value.
    int32_t frame_index = 0;
    int32_t iterations_completed = 0;
    float elapsed = 0.0f;
    bool finished = false;
    atlas_ref source;       ///< The animation played; frameless while unresolved.
    int32_t frame_count = 0; ///< Of `source`, at the last step.
    /// Frame whose pivot points were last published (-1 = none yet).
    int32_t points_frame = -1;
    /// The object's SpriteComponent, which shows the current frame
    /// (spec/42_sprite_surface/DESIGN.md section 3.3); weak, so a removed
    /// object is never touched.
    std::weak_ptr<bison::dynamic> mesh;
    const scene* owner = nullptr; // Scene that last stepped this track (eviction is per scene).
  };

  event_manager_ptr events_;
  asset_manager_ptr assets_;

  struct scene_tick_state {
    std::chrono::steady_clock::time_point last_tick;
    bool has_last_tick = false;
    uint64_t clock_generation = 0; ///< last reset_clock() applied
  };
  uint64_t clock_generation_ = 0; ///< bumped by reset_clock()
  float clock_preroll_ = 0.0f;

  std::unordered_map<bison::key_t, anim_track, bison::key_t, bison::key_t> tracks_;
  // Keyed by scene name (mirrors physics_manager::world_state's per-scene
  // bucketing): a shared, single last-tick cursor would starve every scene
  // but the most-recently-ticked one whenever a session has more than one
  // loaded scene, since each tick() call after the first would measure only
  // the near-zero wall-clock time elapsed since the previous scene's tick()
  // moments earlier in the same frame.
  std::unordered_map<bison::key_t, scene_tick_state, bison::key_t, bison::key_t> scene_tick_state_;

  struct tilemap_track {
    std::string page;
    /// The page its pivot points were last published from: of a direction
    /// set, another one after a turn.
    std::string points_page;
    std::string points_set; ///< `page()` then.
    double points_time = 0.0; ///< Tile time of that.
    uint32_t restarts = 0;
    double elapsed = 0.0;   ///< Seconds into the current play-through.
    int32_t iterations_completed = 0; ///< Full play-throughs without "loop".
    bool own_clock = false; ///< Not the session clock.
    bool finished = false;  ///< A non-looping page played through.
    bool start_pending = false; ///< A tile sprite's page start not yet told.
    const scene* owner = nullptr;
    /// Atlas image last seen per animated tile id (pivot events), of the
    /// atlas load `atlas_generation`.
    std::unordered_map<int32_t, int32_t> tile_frames;
    uint64_t atlas_generation = 0;
  };
  std::unordered_map<bison::key_t, tilemap_track, bison::key_t, bison::key_t> tilemap_tracks_;

  void step_tilemap(bison::key_t id, object& obj, tilemap_component& map, float dt);
  /// @brief Seconds the longest tile animation of @p map's active page
  ///        takes, of a direction set that of all its pages, so that a turn
  ///        never ends or restarts it; 0 while unresolved or without one.
  double page_duration(tilemap_component& map);

  /// @brief Publish the pivot points of the frame @p track shows, when it
  ///        changed (see the class comment).
  void publish_sprite_points(object& obj, bison::key_t id, anim_track& track);
  /// @brief Publish the pivot points of every cell of @p map whose animated
  ///        tile changed frame since the last tick.
  void publish_tile_points(object& obj, bison::key_t id, tilemap_component& map, tilemap_track& track);
  /// @brief Call `on_sprite_points` on @p obj and publish `"sprite_points"`.
  void fire_points(object& obj, bison::key_t id, bison::dynamic_ptr params);

  void step_scene(scene& sc, float dt);
  void advance(bison::key_t id, object& obj, animated_sprite_component& anim, float dt);
  void fire_event(object& obj, bison::key_t id, const std::string& animation, bool is_start);
};

/**
 * @brief Register `"__GenieAnimationManager"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_animation_manager();

} // namespace bdg::genie
