// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.hpp
 * @brief genie::ui_manager -- the per-session game UI manager
 *        (spec/44_game_ui/DESIGN.md section 4): the layout pass of UI
 *        canvases. Input routing, focus, panels, actions and bindings are
 *        added by later steps of spec/44_game_ui/PLAN.md.
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/game_ui/ui_actions.hpp"
#include "src/game_ui/ui_bindings.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/object.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

class audio_manager;
class event_manager;
class layer;
class scene;
class text_component;
class ui_button_component;
class ui_interactable;
class ui_manager;
using ui_manager_ptr = std::shared_ptr<ui_manager>;

/// @brief The view a scene's screen canvases are laid out for.
struct ui_viewport {
  vec2 size_px{0.0f, 0.0f}; ///< Window (render target) size in pixels.
  float zoom = 1.0f;        ///< Window pixels per layer unit (the camera zoom).
  vec2 camera{0.0f, 0.0f};  ///< Camera centre (world layers' Screen canvases).
  /// Safe-area insets in pixels: left, top, right, bottom.
  ui::edges4 safe_insets{};

  bool operator==(const ui_viewport&) const = default;
};

/// @brief Measures a text's natural size: the widest line and the height,
///        wrapped at @p wrap_width when it is > 0. `std::nullopt` when the
///        font is not available yet (the layout then keeps the box).
using ui_text_measurer = std::function<std::optional<vec2>(text_component& text, float wrap_width)>;

/// @brief The pointer as the game view sees it this frame (mouse or the
///        primary touch).
struct ui_pointer {
  bool inside = false;     ///< Over the game view.
  vec2 screen{0.0f, 0.0f}; ///< Position in the base view's screen units.
  bool down = false;       ///< Primary button (or touch) held.
};

/// @brief Counters of the last layout() call, for tests and the profiler.
struct ui_layout_stats {
  int canvases = 0;
  int elements = 0; ///< Rects placed.
  int writes = 0;   ///< Fields that changed (a clean UI writes none).
};

/**
 * @brief Lays out the session's UI canvases.
 *
 * Every frame the renderer calls layout() for the scene it draws, with the
 * game camera's view, before culling. Each canvas root (a
 * `UiCanvasComponent` with no canvas above it) is sized from the view
 * (`Screen`) or its `"size"` (`World`); then, top-down, every visible child
 * with a `UiRectComponent` is placed by its parent's `UiLayoutComponent` or
 * by its own anchors, its `Content` sizes coming from its text, image or
 * layout. The pass writes the pose position, the mesh and text box sizes and
 * pivots -- only values that changed, re-indexing those objects for culling
 * -- so an unchanged UI costs one walk and writes nothing. Hidden objects
 * take no space; a subtree under an object without a `UiRectComponent` is
 * not laid out.
 */
class ui_manager : public bison::dynamic {
 public:
  /// @brief A new manager.
  static ui_manager_ptr instantiate();

  explicit ui_manager(bison::dynamic&& base);

  /// @brief Lay out @p sc's canvases for @p viewport. @p measure sizes
  ///        `Content` text (may be empty: text keeps its box).
  void layout(scene& sc, const ui_viewport& viewport, const ui_text_measurer& measure);

  /// @brief The viewport of the last layout() of @p sc, if any (views of
  ///        the scene without a game camera reuse it).
  std::optional<ui_viewport> last_viewport(const scene& sc) const;

  /**
   * @brief The clip rect of @p obj in its layer's space (an axis-aligned
   *        box, the intersection of its ancestor `UiMaskComponent`s' rects)
   *        from the last layout() of @p sc, or null when no mask is above
   *        it. An empty clip has `min > max` on an axis.
   */
  const rect* clip_of(const scene& sc, const object& obj) const;

  /// @brief The player's `ui.scale` (accessibility), multiplied into every
  ///        canvas scale. Default 1.
  void set_ui_scale(float scale);
  float ui_scale() const { return ui_scale_; }

  /// @brief Counters of the last layout() call.
  const ui_layout_stats& last_stats() const { return stats_; }

  // ── Input (DESIGN 5.7, 6.1, 6.2) ──────────────────────────────────────

  /// @brief Where `ui_click`/`ui_state_changed` are published (may be null).
  void set_event_manager(std::shared_ptr<event_manager> events);
  /// @brief Plays widget sounds (may be null).
  void set_audio_manager(std::shared_ptr<audio_manager> audio);

  /**
   * @brief Routes one frame of pointer input to @p sc's UI, before world
   *        picking: hit-tests canvases front first and their elements top
   *        first (inside their masks), runs the widgets' state machines
   *        (hover, press capture, click on press or release, repeat, hold
   *        to confirm), publishes `ui_click` and `ui_state_changed`, plays
   *        widget sounds and applies their transitions. Also delivers
   *        click() requests. Uses the clips of the last layout().
   * @param base  The game view in screen units (each layer's view derives
   *              from it, `layer_view()`).
   * @param dt    Seconds since the last call (fades, repeat, hold).
   * @return Whether the pointer is the UI's this frame (over an
   *         interactable or `"blocks_input"` rect, or captured by a
   *         widget): world picking must then ignore it.
   */
  bool process_input(scene& sc, const view_2d& base, const ui_pointer& pointer, float dt);

  /// @brief The last process_input() result (`genie.ui.is_pointer_over_ui`).
  bool pointer_over_ui() const { return pointer_over_ui_; }

  /// @brief Clicks published since the manager was created (tests).
  int click_count() const { return clicks_; }

  // ── Actions (DESIGN 8.1) ──────────────────────────────────────────────

  /// @brief What widget action lists may use (genie::context sets it).
  void set_action_services(ui_action_services services);

  /**
   * @brief Run @p widget's action list in @p list_field (of @p component,
   *        e.g. a button's `"on_click"`). Failures log once per action.
   * @return The number of failed actions.
   */
  int run_actions(scene& sc, object& widget, const bison::dynamic& component, bison::key_t list_field,
                  const ui_action_args& args = {});

  // ── Bindings (DESIGN 8.2) ─────────────────────────────────────────────

  /// @brief Where binding sources come from (genie::context sets it).
  void set_binding_services(ui_binding_services services);

  /**
   * @brief Synchronize the `"<field>_binding"` fields of every object
   *        below @p sc's canvases (hidden ones included) with their
   *        sources. Called once per frame while the game runs.
   * @param dt  Unscaled seconds since the last frame (`engine:fps`).
   * @return The number of fields written.
   */
  int update_bindings(scene& sc, float dt);

 private:
  void play(const ui_interactable& widget, const char* sound_field);
  void fire_click(scene& sc, object& obj, ui_button_component& button);

  struct pass;
  float ui_scale_ = 1.0f;
  ui_layout_stats stats_;
  std::unordered_map<const scene*, ui_viewport> viewports_;
  std::unordered_map<const scene*, std::unordered_map<const object*, rect>> clips_;
  std::shared_ptr<event_manager> events_;
  std::shared_ptr<audio_manager> audio_;
  bison::key_t hovered_{0U};
  bison::key_t captured_{0U};
  bool was_down_ = false;
  bool pointer_over_ui_ = false;
  bool hold_fired_ = false;
  bool repeat_fired_ = false;
  float held_ = 0.0f;
  float next_repeat_ = 0.0f;
  vec2 last_point_{0.0f, 0.0f};
  int clicks_ = 0;
  ui_action_services action_services_;
  ui_binding_services binding_services_;
  std::unordered_map<const scene*, ui_binding_set> bindings_;
  float fps_ = 0.0f;
  std::unordered_set<const void*> warned_actions_;
};

/// @brief Register `ui_manager` as `"__GenieUiManager"`.
void register_ui_manager();

} // namespace bdg::genie
