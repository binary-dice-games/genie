// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.hpp
 * @brief genie::ui_manager -- the per-session game UI manager
 *        (spec/44_game_ui/DESIGN.md section 4): the layout pass of UI
 *        canvases, pointer input routing, panels, focus and navigation,
 *        widget actions and value bindings.
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/config/game_time.hpp"
#include "src/game_ui/ui_bindings.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/game_ui/ui_navigation.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/object.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

class localization_manager;
class audio_manager;
class event_manager;
class input_manager;
class layer;
class scene;
class text_component;
class ui_button_component;
class ui_dropdown_component;
class ui_scroll_view_component;
class ui_text_input_component;
class ui_interactable;
class ui_panel_component;
class ui_scrollbar_component;
class ui_selector_component;
class ui_slider_component;
class ui_toggle_component;
struct ui_option;
class video_settings_state;
class ui_manager;
using ui_manager_ptr = std::shared_ptr<ui_manager>;
namespace ui_detail {
struct ui_element_ref;
}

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

/// @brief Measures @p s in @p style's font and size (one line, no wrap):
///        text input caret placement. `std::nullopt` when the font is not
///        available yet.
using ui_string_measurer = std::function<std::optional<vec2>(text_component& style, const std::string& s)>;

/// @brief The pointer as the game view sees it this frame (mouse or the
///        primary touch).
struct ui_pointer {
  bool inside = false;     ///< Over the game view.
  vec2 screen{0.0f, 0.0f}; ///< Position in the base view's screen units.
  bool down = false;       ///< Primary button (or touch) held.
  vec2 wheel{0.0f, 0.0f};  ///< Mouse wheel notches this frame (+y: up, +x: right).
};

/// @brief An editing key of a text input (DESIGN 6.10).
enum class ui_edit_key { left, right, up, down, home, end, backspace, del, enter, select_all, copy, cut, paste };

/// @brief One frame of keyboard text entry, for the text input being
///        edited.
struct ui_text_entry {
  std::string typed;             ///< Text typed this frame (UTF-8; committed IME text included).
  std::string composition;       ///< IME text being composed (empty: none).
  std::vector<ui_edit_key> keys; ///< Editing keys pressed this frame (repeats included), in order.
  bool shift = false;            ///< Shift held (extends the selection).
  bool ctrl = false;             ///< Ctrl held (multi-line: Ctrl+Enter submits).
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
  ~ui_manager() override;

  /// @brief Lay out @p sc's canvases for @p viewport. @p measure sizes
  ///        `Content` text (may be empty: text keeps its box).
  ///        @p measure_string places text input carets (may be empty: the
  ///        caret stays at the text's start).
  void layout(scene& sc, const ui_viewport& viewport, const ui_text_measurer& measure,
              const ui_string_measurer& measure_string = {});

  /**
   * @brief Drop the state (panel stacks, bindings, clips, layout offsets) of
   *        every scene whose `scene::serial()` is not in @p loaded, and
   *        resume the game time if one of them had paused it. Called once
   *        per frame with the loaded scenes.
   */
  void release_unloaded_scenes(const std::vector<std::uint64_t>& loaded);

  /// @brief Scenes and objects that state is kept for; for tests.
  std::size_t debug_state_count() const;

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

  /// @brief The player's `ui.text_scale` (accessibility): multiplies the
  ///        size of every text laid out on a canvas (text_component's
  ///        size_scale()), on top of the canvas scale. Values <= 0 become 1.
  void set_text_scale(float scale);
  float text_scale() const { return text_scale_; }

  /// @brief The session's video state: the display modes listed by the
  ///        selector's `Resolutions` (unique sizes, `"WxH"` values) and
  ///        `DisplayModes` (`"WxH@R"` values) option sources.
  void set_video_settings(std::shared_ptr<video_settings_state> video) { video_ = std::move(video); }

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
   * Also runs the panels (open/close requests, transitions) and
   * gamepad/keyboard navigation from @p nav (DESIGN 5.5, 5.6).
   *
   * @param dt    Unscaled seconds since the last call (fades, repeat,
   *              hold, panel transitions).
   * @param nav   This frame's `UI` action state (read_ui_nav_input()).
   * @param text  This frame's typed text and editing keys, for the text
   *              input being edited.
   * @return Whether the pointer is the UI's this frame (over an
   *         interactable or `"blocks_input"` rect, captured by a widget,
   *         or blocked by a modal panel): world picking must then ignore
   *         it.
   */
  bool process_input(scene& sc, const view_2d& base, const ui_pointer& pointer, float dt,
                     const ui_nav_input& nav = {}, const ui_text_entry& text = {});

  // ── Text entry (DESIGN 6.10) ──────────────────────────────────────────

  /// @brief Whether a text input is being edited (clicked, or submitted
  ///        while focused) as of the last process_input(): the renderer
  ///        then starts SDL text input and the input manager suspends the
  ///        text keys' bindings.
  bool wants_text_input() const { return editing_ != 0; }
  /// @brief The edited text input's caret, in the base view's screen
  ///        units (where the IME candidate window goes).
  std::optional<rect> text_input_area() const { return text_area_; }
  /// @brief The edited text input's object id (0: none).
  std::uint32_t editing_id() const { return editing_; }
  // ── Touch controls (DESIGN 6.15) ──────────────────────────────────────

  /**
   * @brief The game runs (or not: it is being edited, or paused). While it
   *        does, each `UiTouchControlsComponent` shows and hides its object;
   *        else they stay as authored. Call before layout().
   */
  void set_running(bool running) { running_ = running; }
  /// @brief The window in the base view's screen units: where the fingers'
  ///        positions are measured. Without it no touch control takes any.
  void set_window(const rect& window) { window_ = window; }

  /// @brief Clipboard access for Ctrl+C/X/V (may be empty: no clipboard).
  void set_clipboard(std::function<std::string()> get, std::function<void(const std::string&)> set);
  /// @brief Last used device and bindings for input prompts (may be null).
  void set_input_manager(std::shared_ptr<input_manager> input);

  /// @brief The last process_input() result (`genie.ui.is_pointer_over_ui`).
  bool pointer_over_ui() const { return pointer_over_ui_; }

  // ── The Game view (spec/49_fake_perspective/DESIGN.md section 3.7) ─────

  /// @brief The Game view as of the last process_input(): the base view
  ///        (camera, zoom, ground perspective) and the pointer in its screen
  ///        units. Empty before the first Game-view frame.
  const std::optional<view_2d>& game_view() const { return view_; }
  /// @brief What that view shows of the world at the camera's own depth, in
  ///        units; zero before the first one (`genie.camera.view_size`).
  vec2 view_size() const;
  /// @brief The pointer in the last Game view's screen units.
  const ui_pointer& game_pointer() const { return pointer_; }
  /// @brief The ground point under screen point @p screen: the exact inverse
  ///        of the Game view's projection, perspective included. Without a
  ///        Game view the point is returned unchanged.
  vec2 screen_to_world(vec2 screen) const { return view_ ? view_->to_world(screen) : screen; }
  /// @brief The screen position of the ground point @p world (inverse of
  ///        `screen_to_world()`).
  vec2 world_to_screen(vec2 world) const { return view_ ? view_->to_screen(world) : world; }

  /// @brief Clicks published since the manager was created (tests).
  int click_count() const { return clicks_; }

  // ── Panels (DESIGN 5.5) ────────────────────────────────────────────────

  /// @brief The session's game time, paused by `"pause_game"` panels (may
  ///        be null).
  void set_game_time(game_time_ptr time);

  /**
   * @brief Open @p panel (an object with a `UiPanelComponent`) on its
   *        canvas's stack: hides the panel below when `"hide_below"`,
   *        shows @p panel with its transition, focuses its default widget
   *        and publishes `ui_panel_opened`. A panel already in the stack
   *        pops back to it instead.
   * @return False when @p panel has no `UiPanelComponent` or no canvas.
   */
  bool open_panel(scene& sc, object& panel);

  /**
   * @brief Close @p panel and every panel above it: plays the close
   *        transition, then hides it; shows the panel below again and
   *        restores its focus; publishes `ui_panel_closed`.
   * @return False when @p panel is not open.
   */
  bool close_panel(scene& sc, object& panel);

  /**
   * @brief Close the top panel of the front-most canvas that has one.
   * @param cancel  The `ui_cancel` action: only a `"close_on_back"` panel.
   * @return Whether a panel closed.
   */
  bool back(scene& sc, bool cancel = false);

  /// @brief back() on the next process_input() (scripts: `genie.ui.back()`).
  void request_back() { back_requested_ = true; }

  /// @brief open_panel() (@p open) or close_panel() of the panel object
  ///        @p object_id on the next process_input() (scripts:
  ///        `genie.ui.open(panel)` / `genie.ui.close(panel)`).
  void request_panel(std::uint32_t object_id, bool open) { panel_requests_.emplace_back(object_id, open); }

  /// @brief The top panel of the front-most canvas with an open panel, as
  ///        of the last process_input() (0: none; `genie.ui.top_panel()`).
  std::uint32_t top_panel() const { return top_panel_; }

  /// @brief The object ids of @p canvas's panel stack, bottom first.
  std::vector<std::uint32_t> panel_stack(const scene& sc, const object& canvas) const;

  // ── Focus (DESIGN 5.6) ────────────────────────────────────────────────

  /**
   * @brief Focus @p widget (null clears the focus) and show the focus
   *        highlight when @p visible. Publishes `ui_focus_changed`.
   */
  void set_focus(scene& sc, object* widget, bool visible = true);

  /// @brief set_focus() on the next process_input() (scripts:
  ///        `genie.ui.focus(obj)`); 0 clears it.
  void request_focus(std::uint32_t object_id) {
    focus_request_ = object_id;
    focus_requested_ = true;
  }

  /// @brief The focused widget's object id (0: none).
  std::uint32_t focused_id() const { return focused_; }
  /// @brief Whether the focus highlight shows (hidden after pointer use).
  bool focus_visible() const { return focus_visible_; }

  /// @brief Where the "Languages" option source comes from.
  void set_localization(std::shared_ptr<localization_manager> localization);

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
  struct panel_anim;
  struct scene_panels;
  struct nav_scope;

  void sync_panels(scene& sc);
  void forget_object(const object* obj);
  void animate_panels(scene& sc, float dt);
  void apply_anim(object& panel, panel_anim& anim);
  void finish_anim(scene& sc, std::uint32_t panel_id, panel_anim& anim);
  void start_anim(scene& sc, object& panel, ui_panel_component& comp, bool opening);
  void update_pause(scene& sc);
  void publish(bison::key_t channel, std::uint32_t source, bison::dynamic_ptr params = {});
  void navigate(scene& sc, const nav_scope& scope, const ui_nav_input& nav, float dt);

  // Value widgets.
  void sync_values(scene& sc, float dt);
  /// Publishes `ui_value_changed` (or `ui_value_committed`) on @p obj.
  void value_changed(scene& sc, object& obj, const bison::field& value, bool committed, int32_t index = -1);
  void user_toggle(scene& sc, object& obj, ui_toggle_component& toggle, bool on);
  std::vector<ui_option> options_of(const ui_selector_component& selector) const;
  void step_selector(scene& sc, object& obj, ui_selector_component& selector, int delta);
  void set_slider(scene& sc, object& obj, ui_slider_component& slider, float value);
  void commit_slider(scene& sc, object& obj, ui_slider_component& slider);
  void set_scrollbar(scene& sc, object& obj, ui_scrollbar_component& bar, float value);
  bool nav_adjust(scene& sc, object& obj, ui_interactable& widget, ui_nav_dir dir);
  void drag_value(scene& sc, object& obj, ui_interactable& widget, vec2 point, bool pressed);
  void page_tabs(scene& sc, object& root, int delta);

  // Scroll views, dropdowns, text inputs, prompts, tooltips
  // (ui_manager_widgets.cpp).
  using element_list = std::vector<ui_detail::ui_element_ref>;
  void scroll_input(scene& sc, const view_2d& base, const ui_pointer& pointer, bool pressed, const element_list& all,
                    const ui_nav_input& nav, float dt);
  void sync_widgets(scene& sc, const view_2d& base, const ui_pointer& pointer, const element_list& all, float dt);
  void sync_scroll_views(scene& sc, float dt);
  void reveal(scene& sc, object& item, bool focus);
  void open_dropdown(scene& sc, object& obj, ui_dropdown_component& dropdown);
  void close_dropdown(scene& sc, object& obj, ui_dropdown_component& dropdown);
  bool pick_dropdown_item(scene& sc, object& item);
  void sync_dropdowns(scene& sc);
  void begin_edit(scene& sc, object& obj);
  void end_edit(scene& sc);
  void text_pointer(scene& sc, object& obj, ui_text_input_component& input, vec2 point, bool pressed);
  void edit_text(scene& sc, const ui_text_entry& entry, float dt);
  void text_changed(scene& sc, object& obj, ui_text_input_component& input);
  void sync_text_inputs(scene& sc, const view_2d& base);
  void measure_text_inputs(scene& sc, const ui_string_measurer& measure);
  void sync_prompts(scene& sc);

  // Touch controls (ui_manager_touch.cpp).
  void show_touch_controls(scene& sc);
  void sync_touch_controls(scene& sc, const view_2d& base, const element_list& back_to_front);
  bool running_ = false;
  std::optional<rect> window_;
  void sync_tooltips(scene& sc, const view_2d& base, const ui_pointer& pointer, const element_list& all, float dt);

  /// A pointer drag that may become a scroll (DESIGN 5.7).
  struct scroll_drag {
    std::uint32_t view = 0;  ///< The scroll view object (0: none).
    layer* lyr = nullptr;
    vec2 start{0.0f, 0.0f};  ///< Press point, viewport-local.
    vec2 last{0.0f, 0.0f};
    vec2 start_offset{0.0f, 0.0f};
    bool active = false;     ///< Past the threshold: the scroll view has it.
  };
  scroll_drag scroll_drag_;
  /// Offsets the layout pass adds to scroll contents and tooltips, and
  /// their placements before the offset (parent-local).
  std::unordered_map<const object*, vec2> layout_offsets_;
  std::unordered_map<const object*, rect> offset_bases_;
  std::uint32_t editing_ = 0;
  std::optional<rect> text_area_;
  std::function<std::string()> clipboard_get_;
  std::function<void(const std::string&)> clipboard_set_;
  std::shared_ptr<input_manager> input_;
  std::uint32_t last_focused_ = 0; ///< Follow-focus: the focus last revealed.
  /// The slider being stepped by navigation (committed when it stops).
  std::uint32_t nav_edit_ = 0;
  bool last_page_prev_ = false;
  bool last_page_next_ = false;

  std::unordered_map<std::uint64_t, std::unique_ptr<scene_panels>> panels_;
  /// Slide transition offsets the layout pass adds to panel positions.
  std::unordered_map<const object*, vec2> slide_offsets_;
  /// Canvas roots' rects from the last layout (slide distances).
  std::unordered_map<const object*, rect> canvas_rects_;
  game_time_ptr game_time_;
  bool pausing_ = false;
  float paused_scale_ = 1.0f;
  bool back_requested_ = false;
  bool panel_opened_ = false; ///< Since the last `navigate()`.
  std::vector<std::pair<std::uint32_t, bool>> panel_requests_;
  std::uint32_t top_panel_ = 0;
  bool focus_requested_ = false;
  std::uint32_t focus_request_ = 0;
  std::uint32_t focused_ = 0;
  bool focus_visible_ = false;
  bool want_default_focus_ = false;
  std::uint32_t want_focus_ = 0;
  ui_nav_input last_nav_;
  ui_nav_repeater repeater_;
  std::optional<vec2> last_pointer_screen_;
  float ui_scale_ = 1.0f;
  float text_scale_ = 1.0f;
  std::shared_ptr<video_settings_state> video_;
  ui_layout_stats stats_;
  std::unordered_map<std::uint64_t, ui_viewport> viewports_;
  std::unordered_map<std::uint64_t, std::unordered_map<const object*, rect>> clips_;
  std::shared_ptr<event_manager> events_;
  std::shared_ptr<audio_manager> audio_;
  bison::key_t hovered_{0U};
  bison::key_t captured_{0U};
  std::unordered_set<std::uint32_t> lit_; ///< Widgets shown hovered, pressed or selected in the last frame.
  bool was_down_ = false;
  bool pointer_over_ui_ = false;
  std::optional<view_2d> view_; ///< The last Game view (process_input()).
  ui_pointer pointer_;          ///< The pointer in it.
  bool hold_fired_ = false;
  bool repeat_fired_ = false;
  float held_ = 0.0f;
  float next_repeat_ = 0.0f;
  vec2 last_point_{0.0f, 0.0f};
  int clicks_ = 0;
  std::shared_ptr<localization_manager> localization_;
  ui_binding_services binding_services_;
  std::unordered_map<std::uint64_t, ui_binding_set> bindings_;
  float fps_ = 0.0f;
};

/// @brief Register `ui_manager` as `"__GenieUiManager"`.
void register_ui_manager();

} // namespace bdg::genie
