// MIT License © 2026 Binary Dice Games
/**
 * @file editor_manager.hpp
 * @brief genie::editor_manager -- per-session undo/redo command queue and
 *        transient selection state, registered as "__GenieEditorManager" in
 *        the "genie" bison namespace.
 */
#pragma once

#include "src/editor/history_kind.hpp"
#include "src/editor/pending_bakes.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"
#include "src/math/shape2d.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <chrono>
#include <cstddef>
#include <memory>
#include <atomic>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class sketch_tool;

class context;
class editor_command;
class group_command;

class editor_manager;
using editor_manager_ptr = std::shared_ptr<editor_manager>;

/**
 * @brief Which transform gizmo the Viewport should draw/drive for the
 * current selection -- set by the `EditorShell` toolbar and menu, read by
 * `render_viewport()`. `none` means the toolbar's "Pan" tool is active: no
 * gizmo is drawn, and click-drag on the viewport pans/zooms the camera
 * instead (see `spec/09_editor/DESIGN.md`). `rect` drags a UI element's
 * edges, corners or body, editing its `UiRectComponent` offsets
 * (spec/44_game_ui/DESIGN.md section 11).
 */
enum class transform_tool { none, move, rotate, scale, bone, rect };

/// @brief The Scene view's tile tool (spec/30_tilemaps/DESIGN.md section
///        6.1); `none` leaves clicks to the transform tools.
enum class tile_tool { none, brush, rect, fill, erase, pick };

/// @brief The block face the tile tool paints on a map with walls: its bottom
///        (the floor of the active level), the wall turned to the viewer,
///        all four sides, its top (the floor one level up), or a ramp on the
///        active level rising toward `tile_ramp_rise()` (spec/54_tilemap_levels).
enum class tile_surface { floor, wall, sides, top, ramp };

/// @brief The slices of the scene grid the tile tools paint on: a level (z)
///        in top and isometric views, a depth row (y) in side views looking
///        north or south, a column (x) in side views looking east or west.
enum class tile_axis { level, row, column };

/// @brief The slice axis a view with @p pitch and @p heading paints across.
constexpr tile_axis slice_axis(view_pitch pitch, view_heading heading) {
  if (pitch != view_pitch::side)
    return tile_axis::level;
  return heading == view_heading::east || heading == view_heading::west ? tile_axis::column : tile_axis::row;
}

/// @brief What the Scene views do with what lies outside the sliced part of the
///        grid: draw it see-through, or not at all.
enum class slice_mode { fade, hide };

/// @brief How much of one grid axis the Scene views show around its selected
///        slice (`editor_manager::tile_slice()`), while `on`.
struct slice_range {
  bool on = false;
  int32_t below = 0; ///< Slices shown below (before) the selected one.
  int32_t above = 0; ///< Slices shown above (after) it.
  friend bool operator==(const slice_range&, const slice_range&) = default;
};

/// @brief Scene views the editor has, each a dockable window
///        (spec/21_editor_ux/DESIGN.md section 4.1).
inline constexpr int32_t kMaxSceneViews = 4;

/// @brief Passed as a view index: the active view.
inline constexpr int32_t kActiveView = -1;

/// @brief The sketch elements currently selected (spec/32_sketch_layer DESIGN
///        6.4): ids within one sketch layer of one scene. Mutually exclusive
///        with the object selection.
struct sketch_selection_state {
  bison::key_t scene_name{0U};
  bison::key_t layer_key{0U}; ///< The sketch layer's stable collection key.
  std::vector<int32_t> ids;
};

/// @brief What the Scene view currently shows, published by the viewport each
///        frame so an agent can resolve "here" (spec/32_sketch_layer DESIGN 8).
struct viewport_state {
  bool valid = false;
  bison::key_t scene_name{0U};
  vec2 center{};
  float zoom = 1.0f;
  rect visible{};
  bool has_cursor = false; ///< The pointer is over the Scene view.
  vec2 cursor_world{};
  view_heading direction = view_heading::north;
};

/// @brief What the Blocks mode of the tile tools paints with
///        (spec/71_block_shapes/DESIGN.md section 7).
struct block_brush {
  block_ref block{kFirstBlockShape, 0, false, block_collision::standard, 1}; ///< A thin wall names no side here.
  bool turned = false;     ///< Turned by hand; until then slopes rise the way the view looks.
  int32_t height = 1;      ///< Levels placed at once, 1..16.
  bool on_surface = true;  ///< Place against the face under the pointer, not on the active level.
  bool recolor = false;    ///< Only change the color of the blocks that are there.
  friend bool operator==(const block_brush&, const block_brush&) = default;
};

/// @brief One block the Blocks mode is about to place, or remove.
struct block_write {
  tile_coord cell{};
  int32_t level = 0;
  block_ref block{};
  bool erase = false; ///< Removes the block and the tiles of its slots.
};

/// @brief The slot of a block the pointer is over in the Tiles mode, whose
///        reference tile the panel shows.
struct block_slot_hover {
  block_ref block{};
  tile_face side = tile_face::floor; ///< `floor`: the top.
};

/// @brief What the Scene views tell each other while a tile tool is active
///        (spec/21_editor_ux/DESIGN.md section 4.1). Frames are ImGui frame
///        numbers: a view closed or tabbed away stops counting by itself.
struct tile_guides {
  std::array<int32_t, kMaxSceneViews> shown_frame{-10, -10, -10, -10}; ///< Last frame each view was drawn.
  int32_t cursor_frame = -10; ///< Last frame the pointer was over a view.
  int32_t cursor_view = 0;    ///< That view.
  object_ref map{};           ///< The map `cell` is a cell of.
  tile_coord cell{};          ///< The block under the pointer.
  int32_t level = 0;          ///< Its level.
};

/// @brief A building a tile tool shows before it acts (spec/75_buildings
///        DESIGN section 6).
struct building_ghost {
  enum class kind_t { place, blocked, erase };
  tile_coord at;          ///< `placed_building::at`.
  int32_t level = 0;
  int32_t tile = 0;       ///< The variant's tile.
  uint8_t turns = 0;
  kind_t kind = kind_t::place;
};

/// @brief What a click of the tile tool would paint where the pointer is,
///        published by the Scene view under it so that the others draw the same
///        ghost (spec/21_editor_ux/DESIGN.md section 4.1).
struct tile_preview {
  int32_t frame = -10;                ///< ImGui frame it was published in.
  int32_t view = 0;                   ///< The view under the pointer.
  object_ref map{};                   ///< The map it is painted on.
  std::vector<tile_coord> cells;      ///< Ground cells to outline.
  paint_result tiles;                 ///< Tiles of the ground floor.
  std::vector<wall_write> walls;      ///< Faces of the map's structure.
  bool wall_images = true;            ///< Draw the faces, not only their slots.
  std::vector<block_write> blocks;    ///< Blocks to place or remove.
  std::vector<building_ghost> buildings; ///< Buildings to place or remove.
};

/// @brief A change to the Scene view's camera asked for from outside the view
///        (MCP set_scene_view). `frame` wins over `center`/`zoom`.
struct view_request {
  std::vector<object_ref> frame; ///< Objects to centre and fit.
  std::optional<vec2> center;    ///< World position to centre on.
  std::optional<float> zoom;     ///< Screen pixels per world unit.
  std::optional<view_heading> direction; ///< Where to look (spec/53).
};

/// @brief What a tile tool paints with.
struct tile_brush {
  enum class kind_t { terrain, stamp, tile, building };
  kind_t kind = kind_t::terrain;
  int32_t id = 0;        ///< Terrain/stamp/building group id, or tile id.
  int32_t variant = -1;  ///< Stamp or building variant, -1 = random per placement.
  /// Part of the stamp to paint, `{col, row, cols, rows}`; zero size = all.
  std::array<int32_t, 4> region{};
  uint8_t turns = 0; ///< Of a building: quarter turns to the right; 0 has the front facing south.
  friend bool operator==(const tile_brush&, const tile_brush&) = default;
};

/**
 * @brief Which visualization the Viewport's render pass should composite,
 * driven by the `EditorShell`'s render-mode menus and read by
 * `render_viewport_deferred()` every frame -- the same "transient toolbar
 * state, no event needed" contract `transform_tool` already established
 * (see its own doc comment).
 *
 * `normal` is the ordinary lit/textured draw, unchanged from before this
 * field existed. `wireframe` draws every visible mesh cell's outline as an
 * overlay on top of the normal composite
 * (`src/imgui/genie_ui_renderer.cpp`'s `render_wireframe_overlay()`
 * -- see its doc comment for why an overlay, not a real GPU polygon-mode
 * change, was chosen). `color_buffer`/`normal_buffer`
 * composite one of the deferred G-buffer's two attachments directly,
 * skipping the lighting pass.
 */
enum class viewport_debug_view { normal, wireframe, color_buffer, normal_buffer, lighting, shadow_buffer, occlusion_map, sight };

/**
 * @brief Where the transform gizmo rotates and scales a multi-object
 * selection from (spec/09_editor/DESIGN.md, "Multi-selection transforms").
 *  - `center`: the center of the selected objects' bounding box.
 *  - `individual`: every object about its own pivot.
 *  - `active`: every object about the primary (last selected) object's pivot.
 */
enum class pivot_mode { center, individual, active };

/// @brief The axes the move/rotate/scale gizmo is aligned to: the primary
///        object's own (`local`) or the world's (`world`).
enum class gizmo_space { local, world };

/// @brief One undo/redo history entry (spec/29_undo_history section 3.1).
struct history_entry {
  std::string label;                 ///< Full descriptive label.
  history_kind kind = history_kind::other;
  std::vector<std::string> children; ///< A group's child labels, oldest first (capped).
  size_t child_count = 0;            ///< All of a group's children (0: not a group).
};

/// @brief A history position that was written to a file (section 2, 3.4).
struct save_point {
  size_t position = 0;  ///< History position (undo depth) that was saved.
  std::string path;     ///< Resource-relative file written (or opened).
  bison::key_t scene{}; ///< Scene that was saved.
  std::chrono::system_clock::time_point time{};
  bool opened = false;  ///< Recorded by opening the file, not saving it.
};

/// @brief Both stacks as one list plus the save points (section 3.1).
struct history_snapshot {
  /// Entries `[first_index, first_index + entries.size())` of the full
  /// history: index 0 is the oldest applied command, then the redo stack,
  /// next redo first.
  std::vector<history_entry> entries;
  std::vector<save_point> save_points; ///< All of them, by position then time.
  size_t position = 0;                 ///< undo_depth(): indices [0, position) are applied.
  size_t first_index = 0;              ///< Full-history index of entries[0].
  size_t total = 0;                    ///< undo_depth() + redo_depth().
  uint64_t serial = 0;                 ///< history_serial() at the snapshot.
  bool in_group = false;               ///< A command group is open.
};

/**
 * @brief Per-session undo/redo command queue plus transient selection state.
 *
 * Registered as `"__GenieEditorManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`) and reachable as
 * `genie::context::editor_manager`.
 *
 * ## Undo/redo
 *
 * `execute()` applies an `editor_command`'s `redo()` and pushes it onto the
 * undo stack, clearing the redo stack (the standard "new action invalidates
 * any pending redo" rule). `undo()`/`redo()` pop/push the two stacks
 * symmetrically. Every scene mutation the editor makes goes through
 * `execute()` -- see `spec/09_editor/DESIGN.md` for why the command model is
 * restricted to exactly three primitive kinds (create/remove object, set a
 * field, call a method).
 *
 * ## Selection is not undo-tracked
 *
 * `select()`/`clear_selection()`/`current_selection()` track which object is
 * currently selected in the editor UI. This is deliberately *not* pushed
 * through the undo/redo command queue -- selection is transient UI state,
 * not a scene mutation (matches how Unity treats `Selection.activeGameObject`).
 *
 * ## Multi-selection
 *
 * The selection is really an ordered set
 * (`bison::synchronized<std::vector<object_ref>>`, insertion order, no
 * duplicates) -- `select()` replaces it wholesale with a single entry (a plain
 * click), `toggle_selection()` adds/removes one entry without disturbing the
 * rest (a ctrl-click), and `set_selection()` replaces it wholesale with a
 * caller-supplied list (a shift-click range-select, computed by the Hierarchy
 * window from its own visible row order -- `editor_manager` has no notion of
 * "rows" or their order, so it cannot compute a range itself).
 * `current_selection()` returns the *primary* selection, the most recently
 * added entry (`selected_objects().back()`), for consumers that act on one
 * object (tile tool, snapping). The transform gizmo and the outlines use the
 * whole set, and the Inspector shows only a message when it holds more than
 * one (spec/09_editor/DESIGN.md, "Multi-selection").
 *
 * ## Event delivery is enqueue-only
 *
 * Every mutating call here ends with `event_manager::send()` -- never
 * `dispatch()`. Dispatching inline at the point of `send()` would risk
 * deadlock (a handler could re-enter `editor_manager`/`event_manager` while
 * a caller up the stack still expects to be mid-mutation) and couple every
 * call to however long subscribers take to run. Draining happens from
 * `render_viewport()`'s existing per-frame pump
 * (`src/imgui/genie_ui_renderer.cpp`)
 * -- see that file's dispatch call and `spec/09_editor/DESIGN.md` for the
 * documented limitation this implies (events only drain while a `Viewport`
 * is actively rendering in the session).
 *
 * Channels published: `"on_editor_scene_changed"_key` (payload-free; every
 * subscriber does a full refresh rather than interpreting a diff) after
 * `execute()`/`undo()`/`redo()`, and `"on_editor_select_object"_key`
 * (payload `{scene_name, object_id}`, or an absent/null payload meaning
 * "selection cleared") after `select()`/`clear_selection()`.
 *
 * Not exposed over RMI -- pure server-side C++ service, like `event_manager`.
 */
class editor_manager : public bison::dynamic {
 public:
  /**
   * @brief Construct a new instance.
   * @param scene_mgr  Session's `scene_manager`, used to resolve command
   *                    targets and drive `scene::reindex_objects()`.
   * @param event_mgr  Session's `event_manager`, used to publish
   *                    `"on_editor_*"` notifications.
   */
  static editor_manager_ptr instantiate(scene_manager_ptr scene_mgr, event_manager_ptr event_mgr);

  /// @brief Construct from a bison base object plus its two dependencies.
  editor_manager(bison::dynamic&& base, scene_manager_ptr scene_mgr, event_manager_ptr event_mgr);

  /// @brief Declared out-of-line (defined where `editor_command` is a
  ///        complete type) so this header doesn't need to include
  ///        `editor_command.hpp` just to destroy the command stacks.
  ~editor_manager();

  /**
   * @brief Run @p action once the left button is released without having
   *        started a drag; at once when it is not held. Used by the Hierarchy
   *        so that dragging a row does not change the selection (and with it
   *        the Inspector the row is being dragged to).
   */
  void run_on_click_release(std::function<void()> action);

  /// @brief Mouse state, reported once per frame by the renderer. A drag drops
  ///        the pending click; a release runs it.
  /// @return True when a pending action ran.
  bool update_pointer(bool down, bool dragging);

  /**
   * @brief Apply @p cmd's forward action, push it onto the undo stack, and
   *        clear the redo stack.
   * @param ctx  Per-session context, passed through to `cmd->redo(ctx)`.
   *             Not stored -- session state is never held as a
   *             long-lived member.
   * @param cmd  Command to execute; ownership transfers to the undo stack.
   *             Its descriptive label is captured just before it runs.
   * @param merge_id  Gesture id (spec/29_undo_history section 6): when
   *             non-zero and equal to the previous execute()'s id, @p cmd is
   *             offered to the top of the undo stack (`try_merge()`) instead
   *             of being pushed, so one drag or one typed name is one entry.
   *             Never merges inside a group or onto a saved position.
   * @return False (and nothing runs) when @p cmd would edit a locked layer
   *         or an object in one (`editor_command::edits_locked_layer()`);
   *         a warning is logged. True otherwise.
   */
  bool execute(context& ctx, std::unique_ptr<editor_command> cmd, uint64_t merge_id = 0);

  /// @brief Assets whose `.meta` was edited and not rebaked yet.
  pending_bakes& unbaked_assets() { return unbaked_; }

  /// @brief Pop the undo stack, call its `undo(ctx)`, and push it onto the
  ///        redo stack.
  /// @return `false` if the undo stack was empty (no-op).
  bool undo(context& ctx);

  /// @brief Pop the redo stack, call its `redo(ctx)`, and push it onto the
  ///        undo stack.
  /// @return `false` if the redo stack was empty (no-op).
  bool redo(context& ctx);

  /// @return `true` if `undo()` would do something.
  bool can_undo() const;

  /// @return `true` if `redo()` would do something.
  bool can_redo() const;

  /// @brief `label()` of the command undo() would revert next, or
  ///        empty when there is none (e.g. for an "Undo Move Object" label).
  std::string undo_description() const;

  /// @brief `label()` of the command redo() would re-apply next, or
  ///        empty when there is none.
  std::string redo_description() const;

  /// @name Command groups (spec/22_mcp_server/DESIGN.md section 4)
  /// Between `begin_group()` and `end_group()`, `execute()` runs each command
  /// immediately but collects it into one `group_command`, pushed as a single
  /// undo step by `end_group()`. The caller must hold the session write lock
  /// for the whole group (so no UI edit interleaves). One group at a time.
  /// @{
  /// @brief Open a group labelled @p label. @return `false` if one is open.
  ///        With @p single_child_prefix, a group that ends up holding one
  ///        command is labelled prefix + that command's label instead.
  bool begin_group(std::string label, std::optional<std::string> single_child_prefix = std::nullopt);
  /// @brief Push the open group as one undo step (nothing if it is empty).
  void end_group();
  /// @brief Undo the open group's commands in reverse and discard them.
  void abort_group(context& ctx);
  /// @return Whether a group is open.
  bool in_group() const;
  /// @}

  /// @brief Monotonic counter bumped by every `execute()`/`undo()`/`redo()`;
  ///        lets a tool detect that someone else edited the scene.
  uint64_t revision() const;

  /// @brief Number of commands on the undo / redo stack.
  size_t undo_depth() const;
  size_t redo_depth() const;
  /// @brief Labels of the undo / redo stack, newest first, at most
  ///        @p limit entries.
  std::vector<std::string> undo_descriptions(size_t limit) const;
  std::vector<std::string> redo_descriptions(size_t limit) const;

  /// @name History view (spec/29_undo_history/DESIGN.md section 3)
  /// @{
  /// Channel sent (payload-free, enqueue-only) after every history_serial()
  /// bump.
  static constexpr bison::key_t kHistoryChannel{bison::hash("on_editor_history_changed")};

  /// @brief Event channel of `notify_view_changed()` (null payload).
  static constexpr bison::key_t kViewChannel{bison::hash("on_editor_view_changed")};
  /// Most child labels a snapshot entry carries for a group.
  static constexpr size_t kMaxGroupChildren = 10;

  /// @brief Both stacks as one list, at most @p limit entries around the
  ///        current position, plus every save point.
  history_snapshot history(size_t limit) const;

  /// @brief Counter bumped by every change to the stacks or save points
  ///        (execute, undo, redo, a pushed group, abort_group,
  ///        clear_history, mark_saved, collapse_before, jump_to, play stop).
  uint64_t history_serial() const;

  /**
   * @brief Undo or redo until `undo_depth() == target_position`.
   *
   * Runs the same per-command steps as undo()/redo(), bumping revision()
   * per step, then sends one "on_editor_scene_changed" and one
   * `kHistoryChannel` event.
   * @param expected_serial  history_serial() the caller's view came from.
   * @return false (no-op) if the serial is stale, a group is open, the
   *         target is out of range or already current.
   */
  bool jump_to(context& ctx, size_t target_position, uint64_t expected_serial);

  /// @brief True if moving the history position from @p from to @p to (both
  ///        in `[0, total]`; undo when `to < from`, redo otherwise) would
  ///        undo or redo a command with `is_sketch()`. MCP uses it so an
  ///        agent can never revert or replay the user's sketch edits
  ///        (spec/32_sketch_layer DESIGN 9).
  bool history_crosses_sketch(size_t from, size_t to) const;

  /**
   * @brief Record that the current position of @p scene was written to (or,
   *        with @p opened, read from) @p path. Saving the same path at the
   *        same position again only refreshes the point's time.
   */
  void mark_saved(bison::key_t scene, std::string path, bool opened = false);

  /// @brief Whether the current position is the newest save point of
  ///        @p path (no unsaved changes against that file). False when the
  ///        file has no save point.
  bool is_saved(bison::key_t scene, const std::string& path) const;

  /// @brief The file @p scene was last opened from or saved to (its newest
  ///        save point), or empty for a scene never saved.
  std::string scene_path(bison::key_t scene) const;

  /**
   * @brief Discard every entry older than entry @p index; entry @p index
   *        and newer stay. The scene is not touched (no revision bump).
   *        Save points shift down; one exactly at @p index moves to the new
   *        initial state, older ones are dropped.
   * @return Number of entries discarded: 0 (no-op) if the serial is stale,
   *         a group is open, @p index is 0 or past undo_depth().
   */
  size_t collapse_before(size_t index, uint64_t expected_serial);
  /// @}

  /// @brief The scene tools and views default to (transient, not undoable).
  ///        Unset (id 0) means "the first loaded scene".
  void set_active_scene(bison::key_t scene);
  bison::key_t active_scene() const;

  /// @brief Set by the editor shell once it shows this session's scene;
  ///        MCP targets the session with a UI attached.
  void mark_ui_attached();
  bool ui_attached() const;

  /// @brief Asks whichever view shows the scene to frame the current
  ///        selection (e.g. a Hierarchy double-click); the Scene panel
  ///        compares `frame_requests()` against the last value it handled.
  void request_frame();
  /// @brief Monotonic count of `request_frame()` calls.
  uint64_t frame_requests() const;

  /// @brief Asks the shell to show the panel @p name (e.g. "game") and bring
  ///        its tab to the front; same counter protocol as `request_frame()`.
  void request_panel(std::string name);
  /// @brief The count of `request_panel()` calls and the last name asked for.
  std::pair<uint64_t, std::string> panel_request() const;

  /// @brief Asks the shell to open the scene file @p path in place of the
  ///        edited scene, after its unsaved-changes prompt (the World panel);
  ///        same counter protocol as `request_frame()`. Only enqueues, so the
  ///        render thread may call it.
  void request_open_scene(std::string path);
  /// @brief The count of `request_open_scene()` calls and the last path.
  std::pair<uint64_t, std::string> open_scene_request() const;

  /// @brief Resource path of the `.world` the World panel edits and the
  ///        viewport shows around the scene (docs/worlds.md); empty: none.
  ///        Transient, not undo-tracked.
  void set_world_path(std::string path) { *world_path_.wlock() = std::move(path); }
  std::string world_path() const { return *world_path_.rlock(); }

  /// @brief Whether the Scene view draws the scene's bounds and its world's
  ///        other scenes around it (View > "Show World"; on initially).
  void set_show_world(bool show) { show_world_.store(show, std::memory_order_relaxed); }
  bool show_world() const { return show_world_.load(std::memory_order_relaxed); }

  /// @brief Asks the shell to move the Scene view's camera; same counter
  ///        protocol as `request_frame()`.
  void request_view(view_request request);
  /// @brief The count of `request_view()` calls and the last request.
  std::pair<uint64_t, view_request> scene_view_request() const;

  /// @brief Asks the Inspector to focus the selection's name field (Rename,
  ///        F2); same counter protocol as `request_frame()`.
  void request_rename();
  /// @brief Monotonic count of `request_rename()` calls.
  uint64_t rename_requests() const;

  /// @brief Drops both undo and redo history and every save point (e.g.
  ///        after loading another scene, where undoing across the swap is
  ///        meaningless).
  void clear_history();

  /// @name Play mode (spec/21_editor_ux/DESIGN.md section 11)
  /// The session's `context::simulation` state, driven like Unity's Play /
  /// Pause / Step buttons: play() snapshots every loaded scene (to
  /// `<resource_dir>/genie/play/`) and runs the simulation; stop() restores
  /// the snapshots and drops undo history recorded while playing; pause()
  /// and step() freeze / advance one frame. Every call is a no-op when it
  /// does not apply (e.g. stop() while editing). Each sends
  /// "on_editor_scene_changed" so views refresh.
  /// @{
  enum class play_state { editing, playing, paused };
  /// @brief Puts the session in edit mode (simulation stopped) without a
  ///        snapshot -- the editor shell's starting state.
  void enter_edit_mode(context& ctx);
  void play(context& ctx);
  void pause(context& ctx);
  void step(context& ctx);
  void stop(context& ctx);
  play_state current_play_state(const context& ctx) const;
  /// @brief Whether play() snapshotted the scenes and stop() has not yet
  ///        restored them: edits now are throwaway, so they record no prefab
  ///        overrides (spec/24_prefabs/DESIGN.md section 7.1).
  bool in_play_session() const {
    return !play_snapshots_.rlock()->empty();
  }
  /// @}

  /// @brief Replace the whole selection with just @p ref (a plain click).
  ///        Publishes `"on_editor_select_object"_key` with @p ref's fields
  ///        as payload.
  void select(object_ref ref);

  /// @brief Toggle @p ref's membership in the selection without disturbing
  ///        the rest (a ctrl-click): adds it if absent, removes it if
  ///        present. Publishes `"on_editor_select_object"_key` (payload
  ///        reflects the primary selection after the toggle, or null if the
  ///        selection is now empty).
  void toggle_selection(object_ref ref);

  /// @brief Replace the whole selection with @p refs verbatim (a
  ///        shift-click range-select, computed by the caller -- see the
  ///        class doc comment's "Multi-selection" section for why
  ///        `editor_manager` doesn't compute the range itself). Duplicate
  ///        entries in @p refs are not deduplicated by this call; pass a
  ///        pre-deduplicated list if that matters to the caller.
  ///        Publishes `"on_editor_select_object"_key`.
  void set_selection(std::vector<object_ref> refs);

  /// @brief Clear the current selection. Publishes
  ///        `"on_editor_select_object"_key` with a null payload.
  void clear_selection();

  /**
   * @brief Select the asset @p path of class @p asset_class (e.g.
   *        `"FontAsset"`, "fonts/Karla-Regular.ttf") for the Inspector to
   *        show; the Assets panel calls this when a tile is clicked.
   *        Replaces (clears) the object selection, like clicking a different
   *        kind of thing in Unity. Publishes `"on_editor_select_object"_key`
   *        with a null payload.
   */
  void select_asset(std::string asset_class, std::string path);

  /// @brief Tell subscribers the selected asset's contents changed (it
  ///        finished loading): publishes `"on_editor_select_object"_key`
  ///        only if {@p asset_class, @p path} is still the selected asset.
  ///        Safe from any thread.
  void notify_asset_loaded(const std::string& asset_class, const std::string& path);

  /// @return The selected asset as `{class, path}`, or `std::nullopt` --
  ///         always empty while objects are selected.
  std::optional<std::pair<std::string, std::string>> current_asset() const;

  /// @return The *primary* selection (the most recently added entry, i.e.
  ///         `selected_objects().back()`), or `std::nullopt` if nothing is
  ///         selected. Single-object consumers (Inspector, gizmo, viewport
  ///         click-to-select) use this and never need to know the selection
  ///         can hold more than one object.
  std::optional<object_ref> current_selection() const;

  /// @return Every currently selected object, in the order each was added
  ///         (last entry == `current_selection()`'s primary).
  std::vector<object_ref> selected_objects() const;

  /// @return `true` if @p ref is currently part of the selection.
  bool is_selected(const object_ref& ref) const;

  /// @name Active and selected layer (spec/25_camera_parallax/DESIGN.md 3.3)
  /// Transient like the object selection: no undo.
  /// @{
  /// @brief Make @p layer_key of @p scene_name the active layer: the one
  ///        whose grid is drawn, that pan/zoom anchor to and that "Create"
  ///        uses with nothing selected. Publishes no event (read per frame).
  void set_active_layer(bison::key_t scene_name, bison::key_t layer_key);

  /// @brief The active layer of @p scene_name: the primary selected
  ///        object's layer when an object of that scene is selected (which
  ///        also becomes the stored active layer), else the stored active
  ///        layer if it still exists, else the first reference-plane layer
  ///        (camera distance 1, not screen-space) in
  ///        `for_each_layer_ordered()` order, else the first layer;
  ///        `std::nullopt` if the scene is missing or has no layer.
  std::optional<bison::key_t> active_layer(context& ctx, bison::key_t scene_name);

  /// @brief Select layer @p layer_key of @p scene_name (a Hierarchy layer
  ///        row click) for the Inspector and make it active. Clears the
  ///        object and asset selection. Publishes
  ///        `"on_editor_select_object"_key` with a null payload.
  void select_layer(bison::key_t scene_name, bison::key_t layer_key);

  /// @brief Selects the scene itself (the Hierarchy's root row): the Inspector
  ///        then shows the scene's fields. Clears the other selections.
  void select_scene(bison::key_t scene_name);
  /// @brief The selected scene, if the scene root is what is selected.
  std::optional<bison::key_t> selected_scene() const;

  /// @return The selected layer as `{scene, layer}`, or `std::nullopt` --
  ///         always empty while objects or an asset are selected.
  std::optional<std::pair<bison::key_t, bison::key_t>> selected_layer() const;
  /// @}

  /**
   * @brief Set the transient current transform tool (not undo-tracked, same
   *        rationale as selection). Unlike `select()`/`clear_selection()`,
   *        this publishes no event: `render_viewport()` reads
   *        `current_tool()` synchronously on every render frame regardless
   *        (it already does the same for `current_selection()`), so there is
   *        no dispatch-driven refresh for any subscriber to miss -- see
   *        "Transform gizmo" in `spec/09_editor/DESIGN.md`.
   */
  void set_tool(transform_tool tool);

  /// @brief Set the transient pivot mode of multi-object transforms.
  void set_pivot_mode(pivot_mode mode) { *pivot_mode_.wlock() = mode; }
  /// @return The pivot mode (`pivot_mode::center` initially).
  pivot_mode current_pivot_mode() const { return *pivot_mode_.rlock(); }

  /// @brief Set the transient gizmo orientation (no undo, no event).
  void set_gizmo_space(gizmo_space space) { *gizmo_space_.wlock() = space; }
  /// @return The gizmo orientation (`gizmo_space::local` initially).
  gizmo_space current_gizmo_space() const { return *gizmo_space_.rlock(); }

  /// @return The current transform tool (`transform_tool::none` initially).
  transform_tool current_tool() const;

  /// @brief Selects the tile tool (DESIGN 6.1). A tool other than `none`
  ///        clears the transform tool, and `set_tool()` with a transform
  ///        tool clears this. Transient like `set_tool()`: no undo, no
  ///        event.
  void set_tile_tool(tile_tool tool);
  tile_tool current_tile_tool() const;

  /// @brief Sets what the tile tool paints with.
  void set_tile_brush(tile_brush brush);
  tile_brush current_tile_brush() const;

  /// @brief On a map that takes walls, the face the tile tool paints
  ///        (spec/53_view_directions). Transient; floors initially.
  void set_tile_surface(tile_surface surface) { tile_surface_.store(surface, std::memory_order_relaxed); }
  tile_surface current_tile_surface() const { return tile_surface_.load(std::memory_order_relaxed); }

  /// @brief The world direction the ramps painted with `tile_surface::ramp`
  ///        rise toward; unset (initially), the way the view they are painted
  ///        in looks. Transient.
  void set_tile_ramp_rise(std::optional<view_heading> rise) {
    tile_ramp_rise_.store(rise ? static_cast<int32_t>(*rise) : -1, std::memory_order_relaxed);
  }
  std::optional<view_heading> tile_ramp_rise() const {
    const int32_t rise = tile_ramp_rise_.load(std::memory_order_relaxed);
    return rise < 0 ? std::nullopt : std::optional(static_cast<view_heading>(rise));
  }

  /// @brief The slice the tile tools paint on across @p axis (0 initially,
  ///        clamped to -256..255). The views share all three: each paints on
  ///        the one of its `slice_axis()`. Transient.
  void set_tile_slice(tile_axis axis, int32_t slice) {
    tile_slices_[static_cast<size_t>(axis)].store(std::clamp(slice, -256, 255), std::memory_order_relaxed);
  }
  int32_t tile_slice(tile_axis axis) const {
    return tile_slices_[static_cast<size_t>(axis)].load(std::memory_order_relaxed);
  }

  /// @brief `tile_slice(tile_axis::level)`: the floor painted on.
  void set_tile_level(int32_t level) { set_tile_slice(tile_axis::level, level); }
  int32_t tile_level() const { return tile_slice(tile_axis::level); }

  /// @brief Slices the Scene views along @p axis: what lies outside the range
  ///        around `tile_slice(axis)` is faded or hidden (`set_slice_mode()`).
  ///        Each side is clamped to 0..512. Off initially. Transient.
  void set_slice_range(tile_axis axis, slice_range range) {
    const auto a = static_cast<size_t>(axis);
    slice_on_[a].store(range.on, std::memory_order_relaxed);
    slice_below_[a].store(std::clamp(range.below, 0, 512), std::memory_order_relaxed);
    slice_above_[a].store(std::clamp(range.above, 0, 512), std::memory_order_relaxed);
  }
  slice_range slice_range_of(tile_axis axis) const {
    const auto a = static_cast<size_t>(axis);
    return {slice_on_[a].load(std::memory_order_relaxed), slice_below_[a].load(std::memory_order_relaxed),
        slice_above_[a].load(std::memory_order_relaxed)};
  }
  /// @brief Whether any axis is sliced.
  bool slicing() const {
    return std::any_of(slice_on_.begin(), slice_on_.end(), [](const auto& on) { return on.load(); });
  }

  /// @brief Fade (initially) or hide what the slicing leaves out. Transient.
  void set_slice_mode(slice_mode mode) { slice_mode_.store(mode, std::memory_order_relaxed); }
  slice_mode current_slice_mode() const { return slice_mode_.load(std::memory_order_relaxed); }

  /// @brief Snap moved objects to tile centres and corners of the scene grid
  ///        (toolbar "Snap to Grid"; off initially). Transient.
  void set_snap_to_grid(bool on) { snap_to_grid_.store(on, std::memory_order_relaxed); }
  bool snap_to_grid() const { return snap_to_grid_.load(std::memory_order_relaxed); }

  /// @brief Whether the Scene views draw the edges of the selected tilemap's
  ///        tiles, each with its tile so that nearer tiles hide them (off
  ///        initially). Transient.
  void set_show_tile_edges(bool on) { show_tile_edges_.store(on, std::memory_order_relaxed); }
  bool show_tile_edges() const { return show_tile_edges_.load(std::memory_order_relaxed); }

  /// @brief Whether the tile tools edit blocks (form and color) instead of
  ///        tiles (spec/71_block_shapes/DESIGN.md section 7). Transient.
  void set_blocks_mode(bool on) { blocks_mode_.store(on, std::memory_order_relaxed); }
  bool blocks_mode() const { return blocks_mode_.load(std::memory_order_relaxed); }

  /// @brief The Blocks mode's brush; its height is clamped to 1..16.
  void set_block_brush(block_brush brush);
  block_brush current_block_brush() const { return *block_brush_.rlock(); }

  /// @brief Whether the Blocks mode still draws the map's tiles and lights
  ///        instead of its blocks in solid colors. Transient.
  void set_show_block_tiles(bool on) { show_block_tiles_.store(on, std::memory_order_relaxed); }
  bool show_block_tiles() const { return show_block_tiles_.load(std::memory_order_relaxed); }

  /// @brief Whether the Tiles mode outlines the shapes and shows the reference
  ///        tile of the slot under the pointer. Transient.
  void set_show_block_guides(bool on) { show_block_guides_.store(on, std::memory_order_relaxed); }
  bool show_block_guides() const { return show_block_guides_.load(std::memory_order_relaxed); }

  /// @brief The slot last under the pointer in the Tiles mode, if any.
  void set_block_slot_hover(std::optional<block_slot_hover> slot) { *block_slot_hover_.wlock() = slot; }
  std::optional<block_slot_hover> current_block_slot_hover() const { return *block_slot_hover_.rlock(); }

  /// @brief Whether the Scene view marks edge-on walls (View menu "Side
  ///        Walls"; off initially). Transient like `set_show_grid()`.
  void set_show_side_walls(bool show) { show_side_walls_.store(show, std::memory_order_relaxed); }
  bool show_side_walls() const { return show_side_walls_.load(std::memory_order_relaxed); }

  /// @brief Brush size, clamped to 1..9.
  void set_tile_brush_size(int32_t size);
  int32_t tile_brush_size() const;

  /// @brief Counts the tile tool's strokes. Each one picks its random tiles
  ///        and stamp variants afresh, so painting over a cell again rerolls it.
  uint32_t tile_roll() const { return tile_roll_.load(std::memory_order_relaxed); }
  void advance_tile_roll() { tile_roll_.fetch_add(1, std::memory_order_relaxed); }

  /// @brief Toggles the tile grid overlay drawn over the selected tilemap.
  void set_show_tile_grid(bool show);
  bool show_tile_grid() const;

  /// @brief The view menus, shortcuts and agents act on, and the one a
  ///        `kActiveView` argument means: the last one clicked (view 0
  ///        initially). Transient.
  /// @return Whether it changed.
  bool set_active_view(int32_t view);
  int32_t active_view() const { return active_view_.load(std::memory_order_relaxed); }

  /// @brief Sends `kViewChannel`: view or tile tool state (active view,
  ///        slices, surface, directions) changed outside the panels showing it.
  ///        Only enqueues, so the render thread may call it.
  void notify_view_changed();

  /// @brief Set the transient current debug view (not undo-tracked, same
  ///        rationale as `set_tool()` -- no event published, since the
  ///        Viewport re-derives everything from `current_debug_view()` on
  ///        every render frame regardless).
  void set_debug_view(viewport_debug_view mode, int32_t view = kActiveView);

  /// @return The current debug view (`viewport_debug_view::normal` initially).
  viewport_debug_view current_debug_view(int32_t view = kActiveView) const;

  /// @brief Toggle the transient "draw a reference grid in the Viewport"
  ///        state (not undo-tracked; no event published, same rationale as
  ///        `set_tool()`/`set_debug_view()`).
  void set_show_grid(bool show);

  /// @return `true` if the Viewport should draw its grid overlay (`false`
  ///         initially).
  bool show_grid() const;

  /// @brief Which way a Scene view looks (spec/53_view_directions; view 2
  ///        east, the others north initially). Transient like
  ///        `set_show_grid()`: no undo, no event.
  void set_view_direction(view_heading heading, int32_t view = kActiveView) {
    view_at(view).direction.store(heading, std::memory_order_relaxed);
  }
  view_heading view_direction(int32_t view = kActiveView) const {
    return view_at(view).direction.load(std::memory_order_relaxed);
  }

  /// @brief Whether a Scene view looks from the top (view 0 initially), the
  ///        side (spec/55_side_view; views 1 and 2) or isometrically (spec/61;
  ///        view 3). Transient.
  void set_view_pitch(view_pitch pitch, int32_t view = kActiveView) {
    view_at(view).pitch.store(pitch, std::memory_order_relaxed);
  }
  view_pitch scene_view_pitch(int32_t view = kActiveView) const {
    return view_at(view).pitch.load(std::memory_order_relaxed);
  }

  /// @brief Whether a Scene view shows the scene in 3D (ground perspective)
  ///        rather than flat (spec/55_side_view). Transient.
  void set_view_perspective(bool on, int32_t view = kActiveView) {
    view_at(view).perspective.store(on, std::memory_order_relaxed);
  }
  bool view_perspective(int32_t view = kActiveView) const {
    return view_at(view).perspective.load(std::memory_order_relaxed);
  }

  /// @brief Whether a side Scene view hides the depth rows in front of the
  ///        one being edited (spec/55_side_view). Transient.
  void set_hide_nearer_slices(bool on, int32_t view = kActiveView) {
    view_at(view).hide_nearer.store(on, std::memory_order_relaxed);
  }
  bool hide_nearer_slices(int32_t view = kActiveView) const {
    return view_at(view).hide_nearer.load(std::memory_order_relaxed);
  }

  /// @brief Run the active camera's post-processing chain in the Scene view
  ///        too (spec/34_post_processing/DESIGN.md section 5.6; off
  ///        initially). Transient like `set_show_grid()`.
  void set_post_preview(bool on);
  bool post_preview() const;

  /// @brief Whether Scene views hide what the cull volumes in effect hide,
  ///        without fades (spec/67_cull_volumes). Not saved; off by default.
  void set_cull_preview(bool on);
  bool cull_preview() const;

  /// @brief Whether the particle effects of the selected objects run while
  ///        editing (spec/73_particle_shapes section 5). On by default.
  ///        Transient like `set_show_grid()`.
  void set_particle_preview(bool on) { particle_preview_.store(on, std::memory_order_relaxed); }
  bool particle_preview() const { return particle_preview_.load(std::memory_order_relaxed); }

  /// @brief Holds the previewed particles still.
  void set_particle_preview_paused(bool on) { particle_preview_paused_.store(on, std::memory_order_relaxed); }
  bool particle_preview_paused() const { return particle_preview_paused_.load(std::memory_order_relaxed); }

  /// @brief Debug view "solo up to here": cameras run only their effect
  ///        slots `0..slot` (-1, the default, runs them all). Transient.
  void set_post_solo_slot(int32_t slot);
  int32_t post_solo_slot() const;

  /// @brief Show/hide the edit-mode Viewport icons of one `ViewportIcon`
  ///        category ("Lights", "Audio"...). All categories are shown
  ///        initially. Transient like `set_show_grid()`: no undo, no event.
  void set_gizmo_category_visible(const std::string& category, bool visible);

  /// @return `true` unless @p category was hidden.
  bool gizmo_category_visible(const std::string& category) const;

  /// @brief The component class whose shape has the handles when the selected
  ///        object has several (spec/74_shapes section 5.1). Transient.
  void set_active_shape(bison::key_t component_class) { active_shape_.store(component_class.id); }
  bison::key_t active_shape() const { return bison::key_t{active_shape_.load()}; }

  /// @brief The shape of "Copy Shape", if any. Transient.
  void set_copied_shape(shape_params shape) { *copied_shape_.wlock() = std::move(shape); }
  std::optional<shape_params> copied_shape() const { return *copied_shape_.rlock(); }

  /// @brief Toggle the transient "draw the baked navigation grid (walkable/
  ///        blocked/cost-tinted cells, plus the last queried test path) in
  ///        the Viewport" state -- same independent-toggle contract as
  ///        `set_show_grid()` (not undo-tracked, no event published), driven
  ///        by `NavMeshEditorWindow` rather than the toolbar. Kept
  ///        independent of `show_grid()`/`current_debug_view()` (not folded
  ///        into either) so the reference grid and the nav mesh can be shown
  ///        together, e.g. to sanity-check nav grid cell size against it.
  void set_show_nav_overlay(bool show);

  /// @return `true` if the Viewport should draw its nav mesh overlay
  ///         (`false` initially).
  bool show_nav_overlay() const;

  /// @brief Toggle the transient "outline every collider (rigidbodies,
  ///        triggers, tilemap collision) in the Viewport" state. Same
  ///        contract as `set_show_grid()`: not undo-tracked, no event.
  void set_show_physics_overlay(bool show);

  /// @return `true` if the Viewport should draw collider outlines (`false`
  ///         initially).
  bool show_physics_overlay() const;

  /// @brief Let the Game view honor the debug view and the grid, navigation
  ///        and collision overlays (off initially: the editor's Game view
  ///        ignores them). Set by the player's Debug panel
  ///        (`game_shell`, spec/21_editor_ux/DESIGN.md). Transient.
  void set_game_debug_tools(bool on);
  bool game_debug_tools() const;

  /// @brief Toggles drawing of sketch layers in the Scene view (View menu
  ///        "Show Sketch"; on initially). Transient like `set_show_grid()`.
  ///        See spec/32_sketch_layer/DESIGN.md section 5.4.
  void set_show_sketch(bool show);
  bool show_sketch() const;

  /// @brief Opacity multiplier applied to every visible sketch layer other
  ///        than the active one (the onion-paper effect, DESIGN 5.5).
  ///        Clamped to [0.1, 1]; 1 disables the effect. Default 0.35.
  void set_sketch_inactive_alpha(float alpha);
  float sketch_inactive_alpha() const;

  /// @brief True while the editor is in sketch mode (DESIGN 6.1): sketch
  ///        tools replace the transform tools. Transient.
  void set_sketch_mode(bool on);
  bool sketch_mode() const;

  /// @brief The sketch-mode tool state machine (spec/32_sketch_layer DESIGN 6.2).
  sketch_tool& sketch();

  /// @brief Selects sketch elements @p ids of @p layer_name in @p scene_name,
  ///        clearing the object/asset/layer selection (the two selections are
  ///        mutually exclusive, DESIGN D7). An empty list clears the sketch
  ///        selection only.
  void set_sketch_selection(bison::key_t scene_name, bison::key_t layer_key, std::vector<int32_t> ids);
  /// @brief The current sketch selection (empty `ids` when none).
  sketch_selection_state sketch_selection() const;

  /// @brief Counter bumped by every selection change (objects, sketch
  ///        elements, assets, layers): a cheap "did it change" for agents.
  uint64_t selection_revision() const;

  /// @brief Published by the Scene view every frame.
  void set_viewport_state(const viewport_state& state);
  viewport_state current_viewport_state() const;

  /// @brief The tile cursor and visible views the Scene views share, written
  ///        by each as it is drawn. Transient.
  void set_tile_guides(const tile_guides& guides) { *tile_guides_.wlock() = guides; }
  tile_guides current_tile_guides() const { return *tile_guides_.rlock(); }

  /// @brief The tile tool's ghost, exchanged by the Scene views. Written and
  ///        read by the renderer; transient.
  void set_tile_preview(tile_preview preview) { *tile_preview_.wlock() = std::move(preview); }
  tile_preview current_tile_preview() const { return *tile_preview_.rlock(); }

  /// @brief Sets the world-space waypoints of `NavMeshEditorWindow`'s last
  ///        test-path query, drawn as a polyline by `render_nav_overlay()`
  ///        (`src/imgui/genie_ui_renderer.cpp`) whenever `show_nav_overlay()`
  ///        is true -- same independent transient-state contract as
  ///        `set_show_grid()` (not undo-tracked, no event published). Pass
  ///        an empty vector to clear it (e.g. no path was found).
  void set_nav_test_path(std::vector<vec2> path);

  /// @return A copy of the last `set_nav_test_path()` waypoints (empty if
  ///         none was ever set, or it was cleared).
  std::vector<vec2> nav_test_path() const;

 private:
  bool pointer_down_ = false;
  std::function<void()> pending_click_;
  pending_bakes unbaked_;
  /// Pops/runs/pushes one undo (redo) step without events; false if none.
  bool undo_step(context& ctx);
  bool redo_step(context& ctx);
  /// Bumps history_serial() and sends kHistoryChannel.
  void history_changed();
  /// Drops save points whose position is above @p max_position.
  void drop_save_points_above(size_t max_position);
  bool has_save_point_at(size_t position) const;

  scene_manager_ptr scene_manager_;
  event_manager_ptr event_manager_;

  bison::synchronized<std::vector<save_point>> save_points_;
  bison::synchronized<uint64_t> history_serial_{0};
  /// merge_id of the last execute() (0: the next execute never merges).
  bison::synchronized<uint64_t> merge_id_{0};

  bison::synchronized<std::vector<std::unique_ptr<editor_command>>> undo_stack_;
  bison::synchronized<std::vector<std::unique_ptr<editor_command>>> redo_stack_;
  /// Ordered set, insertion order, no duplicates -- see the class doc
  /// comment's "Multi-selection" section. The back() (if non-empty) is the
  /// "primary" selection `current_selection()` returns.
  bison::synchronized<std::vector<object_ref>> selection_;
  /// Selected asset `{class, path}`; mutually exclusive with `selection_`
  /// (every object-selection change clears it).
  bison::synchronized<std::optional<std::pair<std::string, std::string>>> asset_selection_;
  /// Selected layer `{scene, layer}`; mutually exclusive with `selection_`
  /// and `asset_selection_`.
  bison::synchronized<std::optional<std::pair<bison::key_t, bison::key_t>>> layer_selection_;
  bison::synchronized<std::optional<bison::key_t>> scene_selection_;
  /// Stored active layer `{scene, layer}` (see `active_layer()`).
  bison::synchronized<std::optional<std::pair<bison::key_t, bison::key_t>>> active_layer_;
  bison::synchronized<uint64_t> frame_requests_{0};
  bison::synchronized<std::pair<uint64_t, std::string>> panel_request_;
  bison::synchronized<std::pair<uint64_t, view_request>> view_request_;
  bison::synchronized<std::pair<uint64_t, std::string>> open_scene_request_;
  bison::synchronized<std::string> world_path_;
  bison::synchronized<uint64_t> revision_{0};
  /// Open command group (see begin_group()); null when none is open.
  bison::synchronized<std::unique_ptr<group_command>> group_;
  bison::synchronized<bison::key_t> active_scene_;
  bison::synchronized<bool> ui_attached_{false}; // explicit: synchronized<bool>{} leaves it indeterminate
  /// Play-mode snapshots: (scene name, sandbox-relative file), and the undo
  /// stack depth when play() started.
  bison::synchronized<std::vector<std::pair<bison::key_t, std::string>>> play_snapshots_;
  bison::synchronized<size_t> play_undo_mark_{0};
  bison::synchronized<uint64_t> rename_requests_{0};
  /// Default-constructed to `transform_tool::none` (its zero value) --
  /// mirrors `selection_`'s reliance on `std::optional`'s empty default
  /// rather than an explicit `synchronized<T>` initializer.
  bison::synchronized<transform_tool> tool_;
  bison::synchronized<pivot_mode> pivot_mode_;
  bison::synchronized<gizmo_space> gizmo_space_;
  /// Explicitly initialized in the constructor too, purely for consistency
  /// with `tool_` above -- `bool`'s default is reliably
  /// `false` even under the same uncertainty, but this keeps every
  /// transient-state member's initialization visible in one place rather
  /// than half implicit, half explicit.
  bison::synchronized<bool> show_grid_;
  /// What one Scene view shows, set from its own toolbar.
  struct scene_view_state {
    std::atomic<view_heading> direction{view_heading::north};
    std::atomic<view_pitch> pitch{view_pitch::top};
    std::atomic<bool> perspective{false};
    std::atomic<bool> hide_nearer{false};
    std::atomic<viewport_debug_view> mode{viewport_debug_view::normal};
  };
  /// @p view, or the active view for `kActiveView`.
  const scene_view_state& view_at(int32_t view) const {
    return views_[static_cast<size_t>(view < 0 ? active_view() : std::min(view, kMaxSceneViews - 1))];
  }
  scene_view_state& view_at(int32_t view) {
    return const_cast<scene_view_state&>(std::as_const(*this).view_at(view));
  }
  std::array<scene_view_state, kMaxSceneViews> views_;
  std::atomic<int32_t> active_view_{0};
  std::atomic<bool> post_preview_{false};
  std::atomic<bool> cull_preview_{false};
  std::atomic<bool> particle_preview_{true};
  std::atomic<bool> particle_preview_paused_{false};
  std::atomic<bool> game_debug_tools_{false};
  std::atomic<int32_t> post_solo_slot_{-1};
  /// Explicitly initialized in the constructor, same reasoning as
  /// `show_grid_`.
  bison::synchronized<bool> show_nav_overlay_;
  bison::synchronized<bool> show_physics_overlay_;
  bison::synchronized<bool> show_sketch_;
  bison::synchronized<float> sketch_inactive_alpha_;
  bison::synchronized<bool> sketch_mode_;
  std::unique_ptr<sketch_tool> sketch_tool_;
  void note_selection_changed();
  bison::synchronized<sketch_selection_state> sketch_selection_;
  std::atomic<uint64_t> selection_revision_{0};
  bison::synchronized<viewport_state> viewport_state_;
  bison::synchronized<tile_guides> tile_guides_;
  bison::synchronized<tile_preview> tile_preview_;
  /// `ViewportIcon` categories the user hid (empty: all shown).
  bison::synchronized<std::set<std::string>> hidden_gizmo_categories_;
  std::atomic<bison::hash_t> active_shape_{0};
  bison::synchronized<std::optional<shape_params>> copied_shape_;
  /// Empty by default (`std::vector`'s own safe default) -- no explicit
  /// constructor initialization needed, unlike `tool_`/
  /// `show_grid_`/`show_nav_overlay_` above.
  bison::synchronized<std::vector<vec2>> nav_test_path_;
  bison::synchronized<tile_tool> tile_tool_{tile_tool::none};
  bison::synchronized<tile_brush> tile_brush_{};
  bison::synchronized<int32_t> tile_brush_size_{1};
  std::atomic<uint32_t> tile_roll_{0};
  bison::synchronized<bool> show_tile_grid_{true};
  std::atomic<tile_surface> tile_surface_{tile_surface::floor};
  std::atomic<int32_t> tile_ramp_rise_{-1}; ///< A `view_heading`, -1: the view's.
  std::atomic<bool> show_side_walls_{false};
  std::atomic<bool> show_world_{true};
  std::array<std::atomic<int32_t>, 3> tile_slices_{}; ///< By `tile_axis`.
  std::array<std::atomic<bool>, 3> slice_on_{};     ///< By `tile_axis`.
  std::array<std::atomic<int32_t>, 3> slice_below_{}; ///< By `tile_axis`.
  std::array<std::atomic<int32_t>, 3> slice_above_{}; ///< By `tile_axis`.
  std::atomic<slice_mode> slice_mode_{slice_mode::fade};
  std::atomic<bool> snap_to_grid_{false};
  std::atomic<bool> blocks_mode_{false};
  bison::synchronized<block_brush> block_brush_{};
  std::atomic<bool> show_block_tiles_{false};
  std::atomic<bool> show_block_guides_{false};
  bison::synchronized<std::optional<block_slot_hover>> block_slot_hover_{};
  std::atomic<bool> show_tile_edges_{false};
};

/**
 * @brief Register `"__GenieEditorManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_editor_manager();

} // namespace bdg::genie
