// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_editor.hpp
 * @brief The editor-only parts of a Viewport: gizmos, tile and sketch tools,
 *        icons and overlays. Not part of a player build.
 */
#pragma once

#include "src/imgui/shape_gizmo.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/block_tools.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/imgui/cull_volume_gizmo.hpp"
#include "src/imgui/light_gizmo.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/asset_drop.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#endif

#include <imgui.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

//
// Handle/ring sizes below are screen-space constants: a gizmo world-space
// offset is always divided by the selected object's layer-view zoom before
// being handed to view_2d::to_screen() (which re-multiplies by it), so the drawn
// gizmo is the same pixel size regardless of camera zoom, matching Unity's
// own gizmos.
inline constexpr float kGizmoArmLength = 60.0f;

inline constexpr float kCameraZoomDragSpeed = 0.004f;

inline constexpr float kMinCameraZoom = 0.05f;

inline constexpr float kMaxCameraZoom = 20.0f;

// The grid overlay and move snapping both use the scene grid's cells
// (spec/56_scene_grid), so a snapped object lands where tiles are. Rotation
// and scale have no grid: Ctrl-snap rounds them to a fixed angle or ratio.
/// Smallest on-screen grid cell drawn; smaller cells are decimated by
/// powers of two (`render_grid_overlay()`).
inline constexpr float kMinGridPixels = 4.0f;

inline constexpr ImU32 kGridLineColor = IM_COL32(255, 255, 255, 40);

inline constexpr ImU32 kWireframeScrimColor = IM_COL32(0, 0, 0, 140);

inline constexpr ImU32 kWireframeLineColor = IM_COL32(255, 235, 60, 255);

// NavMeshEditorWindow's overlay (render_nav_overlay(),
// spec/17_navigation/DESIGN.md):
// walkable cells tint green, a non-neutral terrain_cost tints amber instead
// (regardless of whether the cost is cheaper or pricier than 1.0 -- this is
// a "cost zone here" indicator, not a cost magnitude readout), static-blocked
// cells tint red, and cells currently blocked by a NavBlockingComponent
// (e.g. a closed door) tint magenta so the two blocking sources read as
// visibly distinct. The test-path polyline uses a bright cyan unlikely to
// be confused with any of the four cell tints.
inline constexpr ImU32 kNavWalkableColor = IM_COL32(60, 200, 90, 70);

inline constexpr ImU32 kNavCostColor = IM_COL32(230, 180, 40, 90);

inline constexpr ImU32 kNavBlockedColor = IM_COL32(220, 60, 60, 90);

inline constexpr ImU32 kNavDynamicBlockedColor = IM_COL32(210, 60, 220, 110);

inline constexpr ImU32 kNavPathColor = IM_COL32(40, 220, 255, 255);

inline constexpr ImU32 kGizmoAxisXColor = IM_COL32(220, 60, 60, 255);

inline constexpr ImU32 kGizmoAxisYColor = IM_COL32(70, 200, 90, 255);

/// @brief A handle that is being dragged.
inline constexpr ImU32 kGizmoActiveColor = IM_COL32(255, 255, 255, 255);

/// @brief Which drag (a specific gizmo handle, or a camera pan/zoom) is in
///        progress, if any.
enum class gizmo_handle {
  none,
  move_x,
  move_y,
  move_z, ///< Height: the pose's z.
  move_free,
  rotate,
  scale_x,
  scale_y,
  scale_free,
  camera_pan,
  camera_zoom,
  bone_fk,   ///< Rotate the dragged bone's parent so the bone follows.
  bone_ik,   ///< Two-bone IK: rotate the grandparent and the parent.
  bone_move, ///< Move the joint itself.
  rect_edit, ///< Rect tool: a UI element's edge, corner or body.
  light_edit, ///< Light gizmo: a radius, angle, aim or elevation handle.
  cull_volume_edit, ///< Cull volume gizmo: a face of the box.
  shape_edit, ///< Shape gizmo: a handle of a component's shape.
  particle_edit, ///< Particle gizmo: a spread, direction or reach.
};

/// @brief One object a gizmo drag transforms, with its pre-drag pose.
struct gizmo_target {
  object_ref ref{};
  /// Parent's world transform, cached at drag start (identity at top level).
  transform2d parent_world{};
  vec2 start_world{};    ///< World position of the object's pivot.
  vec2 start_position{}; ///< Local "position".
  vec2 start_scale{1.0f, 1.0f};
  float start_rotation = 0.0f;
  float start_z = 0.0f; ///< Local height `z`, in world units.
  vec2 pivot_offset{};  ///< From the origin to the point snapping places, in world units.
  float start_height = 0.0f; ///< Height above the ground, parents included.
  bool corners_only = false; ///< A tilemap: its cells snap to the grid's corners.
  /// World space: the object's local y lies closer to the world x axis, so a
  /// scale along world x applies to its local y (scale cannot shear).
  bool swap_scale_axes = false;
};

/// @brief A part of the grid gizmo (grid_gizmo.cpp).
enum class grid_knob {
  none,
  slice,  ///< An axis's selected floor, row or column.
  above,  ///< The far end of its sliced range.
  below,  ///< The near end.
  toggle, ///< Slicing along the axis on or off.
  mode,   ///< Fade or hide what is sliced away.
};

/// @brief Persists a Viewport's in-progress drag across frames.
///
/// `render_viewport()` is a free function, not a `wish::form` instance, so
/// it has no per-Viewport C++ object of its own to hold this in -- it is
/// instead stashed as `userdata` directly on the `Viewport` node (see
/// `gizmo_state_for()`), the same "transient, node-scoped, never a
/// serialized field" convention `object_parent`/`component_owner` already
/// use in `src/scene/`.
class gizmo_drag_state : public bison::userdata {
 public:
  gizmo_handle handle = gizmo_handle::none;
  object_ref target{};
  /// Everything the drag transforms; the first entry is the one snapping is
  /// measured on (the primary object, when it is transformed).
  std::vector<gizmo_target> targets;
  /// Whether rotate/scale also move the objects around `pivot_world`.
  bool orbit = false;
  /// The `gizmo_frame` the drag began in, which the moving object must not
  /// change: its view's stand, its lift above the layer's and its shift.
  std::optional<vec2> frame_stand;
  float frame_lift = 0.0f;
  vec2 frame_shift{};
  /// The joint a bone drag moves (bone tool).
  object_ref bone_child{};
  // Tile tool stroke (spec/30_tilemaps/DESIGN.md section 4.5): the first
  // old id of every cell the stroke changed, committed as one
  // call_method_command(set_tiles) on release.
  bool tile_stroke = false;
  object_ref tile_target{};
  /// First old value of each wall slot of the stroke: (level, face, x, y).
  surface_tiles wall_old;
  std::map<std::pair<int32_t, int32_t>, int32_t> tile_old;
  std::string tile_page; ///< The page `tile_old` belongs to.
  tile_coord tile_last{};
  tile_coord tile_rect_start{};
  view_heading tile_heading = view_heading::north; ///< The side walls are painted from.
  tile_face tile_ramp = tile_face::ramp_north;     ///< The ramp face a stroke paints.
  std::vector<tile_coord> tile_last_stamp;
  /// Set when a stroke ends, until the pointer leaves `tile_last`: the ghost
  /// of the next roll would hide what was just painted.
  bool tile_fresh = false;
  std::vector<tile_coord> tile_unresolved;
  // Blocks mode strokes (spec/71_block_shapes): they keep to the level they
  // began on, as far from the pointer's cell there as they began.
  int32_t block_level = 0;
  tile_coord block_offset{};
  std::optional<uint8_t> block_turns; ///< Turns of what the stroke places, if it began by turning a block.
  tile_face block_side = tile_face::south; ///< The side of a thin wall brush, or of a slot stroke.
  bool slot_stroke = false;                ///< Painting the slots of shapes.
  vec2 slot_last{};                        ///< Where on screen it last painted.
  bool building_stroke = false;            ///< Placing or erasing buildings (spec/75_buildings).
  // Rect tool drag (spec/44_game_ui/DESIGN.md section 11): the dragged part,
  // the element's rect spec at drag start and its parent's inverse world
  // transform, which turns mouse motion into offset units.
  ui::rect_handle rect_part = ui::rect_handle::none;
  ui::rect_spec rect_start{};
  // Per axis: set when the drag resizes a Content sized axis, to the spec
  // whose offsets are the edges shown at drag start (`Content` ignores the
  // stored ones). Moving such an axis turns it `Fixed`.
  std::array<std::optional<ui::rect_spec>, 2> rect_content_start{};
  transform2d rect_parent_inverse{};
  // Light gizmo drag: the dragged handle, the light's shape and raw field
  // values when it began (the undo state) and its object's rotation.
  light_part light_handle = light_part::none;
  spot_shape spot_start{};
  sun_shape sun_start{};
  float light_start_raw[5]{}; ///< range, inner_range, outer_angle, inner_angle, elevation.
  float light_start_rotation = 0.0f;
  // Cull volume gizmo drag: the dragged face, how far it moves on screen per
  // world unit, and the box and its fields when it began.
  box_face box_part = box_face::none;
  vec2 box_travel{};
  cull_box box_start{};
  vec3 box_start_size{};
  vec3 box_start_offset{};
  // Shape gizmo drag: the component, the handle and the shape when it began,
  // and from the pointer to the handle on screen.
  key_t shape_class{};
  shape_handle shape_grab{};
  shape_params shape_start{};
  vec2 shape_mouse_offset{};
  /// Particle gizmo drag: the field it changes, as it began. `shape_class`
  /// and `shape_mouse_offset` are its component and grab.
  field particle_start{};
  /// World position under the cursor at the moment the drag began.
  vec2 start_mouse_world{};
  /// Where the gizmo was when the drag began (the pivot for move/rotate/
  /// scale).
  vec2 pivot_world{};
  /// World-space direction of the axis being dragged (move_x/scale_x use
  /// the object's world +X; move_y/scale_y use world +Y; unused for the
  /// free/rotate handles).
  vec2 axis_dir_world{1.0f, 0.0f};
  /// World-space angle from the pivot to the mouse at drag start (rotate).
  float start_mouse_angle = 0.0f;
  /// Signed distance from the pivot to the mouse, projected onto
  /// axis_dir_world at drag start -- the ratio basis for scale_x/scale_y.
  float start_axis_dist = 0.0f;
  /// Distance from the pivot to the mouse at drag start -- the ratio basis
  /// for scale_free.
  float start_radial_dist = 0.0f;
  /// Screen position of the mouse when a gizmo drag began, and whether it has
  /// moved away from it: snapping never moves what was only clicked.
  vec2 start_mouse_screen{};
  bool dragged = false;
  // The grid gizmo's drag, and whether the pointer is on the gizmo or drags
  // it: nothing else of the view takes it then.
  grid_knob grid_part = grid_knob::none;
  tile_axis grid_axis = tile_axis::level;
  int32_t grid_start = 0;
  vec2 grid_press{};
  vec2 grid_dir{}; ///< The dragged arm's direction on screen.
  bool grid_hovered = false;
};

gizmo_drag_state& gizmo_state_for(const wish::ui_element& node);

/// @brief Whether @p obj is drawn as a billboard, which keeps facing the
///        viewer in every view, rather than lying on the ground.
bool drawn_upright(object& obj);

/// @brief The point of @p view's plane under @p screen: `to_world()`, but on
///        the raised floor of a view with `lift` and no `stand`.
vec2 pointer_on(const view_2d& view, vec2 screen);

/// @brief The plane a gizmo is drawn and dragged in, in world coordinates
///        about its pivot, which is drawn where its object's origin is.
struct gizmo_frame {
  view_2d view;
  /// Ground plane only: from the pivot to the ground point below it.
  vec2 shift{};

  ImVec2 screen(vec2 world) const { return to_im(view.to_screen(world + shift)); }
  vec2 world(ImVec2 screen) const { return pointer_on(view, to_vec(screen)) - shift; }
};

/// @brief The frame of a gizmo on @p obj with its pivot at @p pivot.
/// @param standing  The billboard plane (+x screen right, -y height) rather
///        than the ground raised to the pivot (world x and y).
gizmo_frame make_gizmo_frame(const view_2d& base, object& obj, vec2 pivot, bool standing);

vec2 safe_normalized(vec2 v, vec2 fallback);

bool changed(float a, float b);

/// @brief One arm of the move or scale gizmo.
struct gizmo_axis {
  gizmo_handle handle = gizmo_handle::none;
  vec2 dir{1.0f, 0.0f}; ///< World direction (unused by `move_z`).
  ImVec2 tip{};
  ImU32 color = 0;
};

/// @brief The arms of the Move gizmo: x (red) and y (green) along @p axis_x
///        and @p axis_y on the ground, and z (blue) straight up, where the
///        layer has heights. From the side the ground is edge on: only the
///        world axis running across the screen is shown, pointing its way.
std::vector<gizmo_axis> move_axes(const gizmo_frame& ground, const gizmo_frame& standing, vec2 pivot, vec2 axis_x,
    vec2 axis_y);

void draw_move_or_scale_gizmo(
    ImDrawList* dl, transform_tool tool, ImVec2 pivot, const std::vector<gizmo_axis>& axes, gizmo_handle active);

/// @param axis_x  The object's x axis, marked by the spoke.
void draw_rotate_gizmo(ImDrawList* dl, const gizmo_frame& frame, vec2 pivot, vec2 axis_x, bool active);

/// @brief The selected objects a transform applies to: those with a pose, on
///        an unlocked layer and not inside another one (a child follows its
///        parent). The primary (last selected) object comes first.
std::vector<std::pair<object_ref, object*>> transform_targets(context& gs);

/// @brief The gizmo as drawn this frame, for hit-testing.
struct shown_gizmo {
  gizmo_frame plane;    ///< Ground moves, rotation and scale.
  gizmo_frame standing; ///< Height, and every move from the side.
  vec2 pivot{};         ///< World position.
  std::vector<gizmo_axis> axes;
};

/// @brief Hit-tests @p tool's gizmo @p shown against @p mouse, and -- if a
///        handle was hit -- fills in @p state to begin dragging it.
void try_begin_gizmo_drag(gizmo_drag_state& state, transform_tool tool,
    const std::vector<std::pair<object_ref, object*>>& targets, bool orbit, const view_2d& base,
    const shown_gizmo& shown, ImVec2 mouse, bool world_axes);

/// @brief One joint of the shown skeleton; its bone runs from its parent.
struct bone_joint {
  object* obj = nullptr;
  ImVec2 screen{};
  std::optional<ImVec2> parent_screen; ///< Unset for the root joint.
};

/// @brief The skeleton of the primary selection: the subtree of its nearest
///        ancestor with an AnimationComponent, else of its top-level object.
std::vector<bone_joint> collect_bones(context& gs, const object_ref& selection, const view_2d& base);

void draw_bones(ImDrawList* dl, const std::vector<bone_joint>& bones, const object* selected);

/// @brief The joint hit at @p mouse: a joint circle first, else a bone.
const bone_joint* hit_bone(const std::vector<bone_joint>& bones, ImVec2 mouse);

/// @brief Start dragging @p joint: Alt (or the root joint) moves it, Shift
///        solves two bones, a plain drag rotates its parent, whose art
///        spans the bone; everything below follows rigidly.
void begin_bone_drag(gizmo_drag_state& state, context& gs, key_t scene_name, const bone_joint& joint,
    const view_2d& base);

/// @brief Applies one frame of an in-progress gizmo drag's live visual
///        feedback: calls the owning `pose_component`'s dedicated setters
///        directly (not `set_field_command`) so the owning `layer`'s
///        quad-tree stays correctly dirty-tracked on every frame of the drag
///        -- see `pose_component.hpp`'s doc comment on why a raw field write
///        wouldn't. This intentionally bypasses `editor_manager` for each
///        individual frame (an undo entry per dragged frame would be
///        useless noise); `commit_gizmo_drag()` records exactly one
///        undo/redo step for the whole drag when the mouse is released.
///
/// Holding Ctrl while dragging snaps the live result to the grid/a step; with
/// `editor_manager::snap_to_grid()` moves always do. A move places the primary
/// object's pivot -- its pose position plus its "Floor Pivot" -- on the scene
/// grid: on the floor plane at the nearest tile centre or corner, and along a
/// single axis (an arm, or either screen axis of a side view) at the nearest
/// half cell, a height included. It snaps in world space, *before* converting
/// to the object's local position, so a child of a rotated or scaled parent
/// lands on the drawn grid too.
void update_gizmo_drag(gizmo_drag_state& state, context& gs, const view_2d& base);

/// @brief Records one undo/redo step for the drag that just ended, via
///        `call_method_command` targeting `PoseComponent`'s own setters
///        (not `set_field_command` -- see `update_gizmo_drag()`'s doc
///        comment on why). A no-op if the live value never actually moved
///        from its pre-drag value (e.g. a click-release with no drag in
///        between), so a stray click doesn't add a useless undo entry.
void commit_gizmo_drag(gizmo_drag_state& state, context& gs);

/// @brief The grid gizmo's input for the Scene view showing @p view: drags of
///        its knobs, and the view's slice keys. Call right after the view's
///        image, before the other tools; `gizmo_drag_state::grid_hovered`
///        then says the pointer is the gizmo's.
void handle_grid_gizmo(gizmo_drag_state& state, context& gs, const view_2d& view);

/// @brief Draws the grid gizmo in the view's bottom-left corner, when the grid
///        is on, a tile tool is selected or the grid is sliced. Its arms point
///        the way the view draws the axes.
void draw_grid_gizmo(const gizmo_drag_state& state, context& gs, const view_2d& view);

/// @brief The selected object the Rect tool edits: the primary selection,
///        when it has a `UiRectComponent`.
object* rect_tool_target(context& gs, ui_rect_component** rc_out = nullptr);

/// @brief Draws the Rect tool frame: the element's rect with corner and edge
///        handles (the dragged one filled), and its anchors as small diamonds
///        on the parent rect.
void draw_rect_tool(ImDrawList* dl, const view_2d& view, object& obj, const ui_rect_component& rc,
                    ui::rect_handle active);

/// @brief Starts a Rect tool drag when @p mouse is on a handle of the
///        selected UI element. Returns whether it did.
bool try_begin_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse);

/// @brief Applies the Rect tool drag to the element live (no undo yet).
void update_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base);

/// @brief Ends the Rect tool drag: the element's offsets, and the size mode
///        of a resized Content axis, become one undo step ("Resize UI
///        rect"/"Move UI rect").
void commit_rect_drag(gizmo_drag_state& state, context& gs);

/// @brief The selected object's light the gizmo edits: the primary selection,
///        when it has a Point or Directional `LightComponent` on an unlocked
///        layer, the "Lights" gizmos are shown and the editor is not playing.
object* light_gizmo_target(context& gs, light_component** light_out = nullptr);

/// @brief The selected object, when it has a `CullVolumeComponent` the gizmo
///        may edit (unlocked layer, "Cull Volumes" gizmos shown, not playing).
object* cull_volume_gizmo_target(context& gs, cull_volume_component** volume_out = nullptr);

/// @brief Draws the box of @p volume, a handle on each face and an outline of
///        every tile face it holds.
void draw_cull_volume_gizmo(ImDrawList* dl, const view_2d& base, scene& sc, object& obj,
    const cull_volume_component& volume, box_face active);

/// @brief Starts dragging the face whose handle is under @p mouse, if any.
bool try_begin_cull_volume_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse);
/// @brief Applies the drag to the component live (no undo yet).
void update_cull_volume_drag(gizmo_drag_state& state, context& gs);
/// @brief Ends the drag: `"size"` and `"offset"` become one undo step.
void commit_cull_volume_drag(gizmo_drag_state& state, context& gs);

/// @brief Draws the shapes of the selected object's components: all of their
///        outlines, and handles on the active one
///        (`editor_manager::active_shape()`).
/// @param gizmo  Where the transform gizmo's pivot is on screen, if it shows:
///        it covers the handle of a centre there.
void draw_shape_gizmos(
    ImDrawList* dl, context& gs, const gizmo_drag_state& state, const view_2d& base, std::optional<vec2> gizmo);

/// @brief Starts dragging the handle under @p mouse, if any; with Alt on a
///        point, removes it. Returns whether the click was used.
bool try_begin_shape_drag(
    gizmo_drag_state& state, context& gs, const view_2d& base, std::optional<vec2> gizmo, ImVec2 mouse);

/// @brief Gives the handles to another shape of the selected object whose
///        outline is under @p mouse. Returns whether there was one.
bool try_activate_shape(context& gs, const view_2d& base, ImVec2 mouse);

/// @brief Applies the drag to the component live (no undo yet); Escape puts
///        the shape back and ends the drag.
void update_shape_drag(gizmo_drag_state& state, context& gs, const view_2d& base);
/// @brief Ends the drag as one undo step.
void commit_shape_drag(gizmo_drag_state& state, context& gs);

/// @brief Draws what the selected object's particle components add to their
///        shapes: the flight of an emitter's particles, the direction of wind
///        and where its falloff ends, the reach of an attractor.
void draw_particle_gizmos(ImDrawList* dl, context& gs, const gizmo_drag_state& state, const view_2d& base);

/// @brief Starts dragging the handle under @p mouse, if any.
bool try_begin_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse);

/// @brief Follows the pointer. Ctrl or Snap to Grid: steps of 15 degrees or
///        quarter cells. Escape puts the value back.
void update_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base);

/// @brief Records the drag as one undo step.
void commit_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base);

/// @brief The scene's cell size, for snapping.
float grid_cell_of(object& obj);

/// @brief The view the light gizmo of @p obj is drawn and dragged in: the
///        floor, or from the side the view plane. There a Point light's stands
///        where it is lit from, at its height above its floor point
///        (spec/55_side_view), a Directional one's at its object.
view_2d light_gizmo_view(const view_2d& base, object& obj, const light_component& light);

spot_shape spot_shape_of(const view_2d& view, object& obj, const light_component& light);

sun_shape sun_shape_of(const view_2d& view, object& obj, const light_component& light);

/// @brief Draws a Point light's cone/circles and handles. A full-circle light
///        (angle 360) shows both radii as circles.
void draw_spot_gizmo(ImDrawList* dl, const view_2d& view, const spot_shape& s, light_part active);

/// @brief Draws a Directional light's aim arrow and elevation arc.
void draw_sun_gizmo(ImDrawList* dl, const view_2d& view, const sun_shape& s, light_part active);

/// @brief The selected viewer's gizmo (spec/52_visibility 5.4): its range and
///        field of view, the near radius, and what it sees past the
///        occluders of its layer.
void draw_viewer_gizmo(ImDrawList* dl, const view_2d& view, layer& lyr, object& obj, const vision_component& viewer);

/// @brief Starts a light gizmo drag when @p mouse is on a handle of the
///        selected light. Returns whether it did.
bool try_begin_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse);

/// @brief Applies the light gizmo drag to the light live (no undo yet).
void update_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base);

/// @brief Ends the light gizmo drag: the edited fields (or the rotation of an
///        aimed Directional light) become one undo step.
void commit_light_drag(gizmo_drag_state& state, context& gs);

/// @brief A click on the object @p ref: Ctrl or Shift adds it to / removes it
///        from the selection; a plain click selects just it, unless it is
///        already part of the selection (which is then kept).
void click_select(context& gs, const object_ref& ref);

/// @brief Draws the component icons over the Viewport image (the selected
///        object's icons get a ring).
void render_viewport_icons(wish::imgui_renderer& r, const wish::context& s, const view_2d& view, scene& sc);

/// @brief The part of @p sc the grid gizmo slices the Scene views to
///        (`editor_manager::set_slice_range()`), or nothing when no axis is
///        sliced. Slices count in the selected map's cells when it has levels,
///        else in the scene grid's.
std::optional<slice_cut> make_slice_cut(context& gs, const scene& sc);

/// @brief The view the editor grid is drawn with: the active layer's
///        `layer_view()` of @p base, or @p base without one.
view_2d grid_view(context& gs, key_t scene_name, const view_2d& base);

/// @brief The selected tilemap the tile tool paints on: a selected object
///        with a `TilemapComponent` on an unlocked layer whose tileset (and
///        atlas) is loaded.
struct tile_target {
  object* obj = nullptr;
  tilemap_component* map = nullptr;
  tileset_asset* ts = nullptr;
  atlas_asset* atlas = nullptr;
  object_ref ref{};
  /// Picks random tiles and stamp variants: the map's seed for the current
  /// stroke (`editor_manager::tile_roll()`).
  int32_t seed = 0;
};

/// @param blocks  For what only touches blocks: a map without a (loaded)
///                tileset counts too, `ts` and `atlas` are then null.
std::optional<tile_target> selected_tilemap(context& gs, bool blocks = false);

/// @brief Whether the tile tool owns left clicks this frame (a tile tool is
///        selected and a paintable tilemap is the selection).
bool tile_tool_owns_clicks(context& gs);

/// @brief The level the tile tool writes on a map: the active one, or
///        for block tops the floor above it.
int32_t painted_level(const editor_manager& em);

/// @brief World height of @p level of the map @p t: levels are scene
///        cells (spec/56_scene_grid/DESIGN.md 3.4).
float level_height(const tile_target& t, int32_t level);

/// @brief The cell under @p screen on the plane of @p level.
tile_coord level_cell(const tile_target& t, const view_2d& view, vec2 screen, int32_t level);

/// @brief The view a wall under the pointer is painted from: the view's own
///        direction, or in an isometric view, which shows two sides of every
///        block, the one of the near side on the hovered half of @p cell.
view_heading wall_heading(const tile_target& t, const view_2d& view, vec2 screen, int32_t level, tile_coord cell);

/// @brief The view row of the plane a side view paints on: the face of depth
///        row @p slice (cells of size @p cell from @p origin) turned to the
///        viewer.
float facing_row(const view_2d& view, vec2 origin, vec2 cell, int32_t slice);

void draw_and_handle_tile_tool(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s,
    const view_2d& base, int32_t scene_view);

/// @brief The Blocks mode of the tile tool (spec/71_block_shapes/DESIGN.md
///        section 7): preview, strokes and keys on the selected map @p t.
void handle_block_tool(gizmo_drag_state& state, context& gs, const tile_target& t, const view_2d& view,
    int32_t scene_view);

/// @brief The Tiles mode over a block's shape: highlights the faces that show
///        the slot under the pointer, and paints, erases, fills or picks that
///        slot.
/// @return Whether the pointer or the stroke is on a shape, so that the
///         painted surface does not matter.
bool handle_slot_tool(gizmo_drag_state& state, context& gs, const tile_target& t, const view_2d& view, tile_tool tool);

/// @brief The tile tool on buildings (spec/75_buildings/DESIGN.md section 6):
///        places the building brush, and erases or picks the building under the
///        pointer whatever the brush is.
/// @return Whether the pointer or the stroke is on buildings, so that no other
///         tool acts.
bool handle_building_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view);

/// @brief Draws @p ghosts: their pictures, or their boxes in the group's color,
///        red where one cannot stand or is to be erased.
void draw_building_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const std::vector<building_ghost>& ghosts);

/// @brief The cell and level of the block, wall or ramp of map @p t seen at
///        @p screen (from the side: on the active slice), if nothing hides it.
std::optional<std::pair<tile_coord, int32_t>> block_under(
    context& gs, const tile_target& t, const view_2d& view, vec2 screen);

/// @brief The building of map @p t whose picture, or box where it shows blocks
///        (@p solid: always), is seen at @p screen, or null. Valid until the map
///        changes.
const placed_building* building_under(
    context& gs, const tile_target& t, const view_2d& view, vec2 screen, bool solid = false);

/// @brief Whether @p picture of a building of @p map is solid at @p screen in the
///        unturned @p view: inside its card, where its texel is not clear.
bool building_picture_hit(
    context& gs, tilemap_component& map, const shown_building& picture, const view_2d& view, vec2 screen);

/// @brief A quad standing over @p ground at heights @p z, on screen.
std::array<ImVec2, 4> on_screen(
    const view_2d& view, const std::array<vec2, 4>& ground, const std::array<float, 4>& z);
/// @brief Twice the area of @p p, positive when its corners run clockwise.
float area_of(const std::array<ImVec2, 4>& p);
/// @brief Whether @p at is inside the convex @p p.
bool inside(const std::array<ImVec2, 4>& p, vec2 at);
/// @brief The cell of the plane a side view paints on: a column of the active
///        slice, and a level.
std::pair<tile_coord, int32_t> side_cell(context& gs, const tile_target& t, const view_2d& view, vec2 screen);

/// @brief Draws the ghosts of @p blocks: shapes in their color, or the outline
///        of what is erased.
void draw_block_ghosts(
    ImDrawList* dl, const view_2d& view, const tile_target& t, const std::vector<block_write>& blocks);

/// @brief Draws a `BlockPalette` (the Tiles panel in Blocks mode): the shapes
///        in the brush's color, and the map's color swatches.
void draw_block_palette(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s);

/// @brief Draws a `BlockGuide` (the Tiles panel): the reference tile of the
///        slot under the pointer over the brush's tile.
void draw_block_guide(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s);

/// @brief Writes slots of @p t live, remembering each one's first old value
///        for the stroke's undo step.
void apply_wall_stroke(gizmo_drag_state& state, const tile_target& t, const std::vector<wall_write>& writes);

/// @brief Ends a tile or block stroke as one undo step.
void commit_tile_stroke(gizmo_drag_state& state, context& gs);

/// @brief Tells the other Scene views what @p view, the one under the pointer,
///        previews this frame (spec/21_editor_ux/DESIGN.md section 4.1).
void share_tile_preview(context& gs, const tile_target& t, int32_t view, tile_preview preview);

void draw_stamp_picker(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s);

/// @brief Makes the Scene view's image (the last ImGui item) a drop target
///        for assets dragged from the Assets panel ("GenieAsset" payloads):
///        a drop creates the asset's object under the cursor, as a child of
///        the selected object, keeping the selection (`drop_asset_at()`,
///        spec/21_editor_ux/DESIGN.md section 16).
void handle_asset_drop(const wish::context& s, const view_2d& base, key_t scene_name);

/// @brief Sets the zoom of the Scene view @p node, showing @p base, to
///        @p new_zoom, keeping what a layer of scale @p anchor_scale shows
///        under @p mouse there: a ground point, or from the side a column and
///        height.
void zoom_view_at(wish::ui_element& node, const view_2d& base, float anchor_scale, float new_zoom, vec2 mouse);

/// @brief Moves the camera of the Scene view @p node, showing @p base, so that
///        what a layer of scale @p anchor_scale shows follows the mouse, which
///        moved by @p moved to @p mouse; from the side, across and in height.
void pan_view(wish::ui_element& node, const view_2d& base, float anchor_scale, vec2 mouse, vec2 moved);

void draw_and_handle_gizmo(
    const wish::ui_element& node, const wish::context& s, const view_2d& base, scene& sc, key_t scene_name);

/// @brief Draws reference grid lines, spaced @p cell units of @p view's
///        space apart (the scene grid, on the ground: the Game view's debug
///        grid; Scene views draw their edited plane, `draw_plane_grid()`) -- the active layer's view (spec/25_camera_parallax/
///        DESIGN.md section 6.3), so a nearer layer gets bigger cells and a
///        farther one smaller -- across whatever of that space the viewport
///        sees. `editor_manager::show_grid()`'s visual half;
///        `update_gizmo_drag()`'s move snapping is the other half. When a cell
///        would be smaller than `kMinGridPixels` on screen, only every 2^k-th
///        line is drawn; snapped positions still lie on the full grid.
void render_grid_overlay(const view_2d& view, float cell);

/// @brief Dims the already-composited image, then draws every visible mesh
///        cell's outline on top -- `editor_manager::viewport_debug_view::wireframe`'s
///        implementation (see the section comment above for why this is an
///        overlay rather than a real GPU fill-mode change). No image
///        resolution needed: only `SpriteComponent`'s own cell rect and the
///        object's `world_transform()` matter for an outline, the same
///        "requires only a mesh, not an image" contract
///        `find_object_at_point()` already established for picking.
void render_wireframe_overlay(scene& sc, const view_2d& base);

/// @brief Outlines every collider the physics system builds -- rigidbody
///        shapes (green static, orange dynamic, blue kinematic, including
///        their `"offset"`), trigger volumes (cyan), tilemap and tile sprite
///        collision polygons (green) -- gated by
///        `editor_manager::show_physics_overlay()`. Which shapes there are
///        follows the scene's physics plane, never the view
///        (`physics_plane_view`): this mirrors `sync_tilemaps()` in
///        physics_manager.cpp. Rigidbodies come from `rigidbody_collider()`,
///        which `physics_manager` also builds them from, so the outlines
///        match the simulated shapes (bodies move because play mode writes
///        their pose back).
void render_physics_overlay(scene& sc, const view_2d& base, asset_manager* assets);

/// @brief Draws every visible sketch layer (spec/32_sketch_layer/DESIGN.md 5.4,
///        5.5): inactive sketches first at `opacity * inactive_alpha` (the
///        onion-paper effect, only when several are visible), the active
///        sketch last at its own opacity. Each is drawn on its own sheet
///        (`sketch_plane`) and left out where that is seen edge on. Elements
///        are culled to the view.
void render_sketch_overlay(scene& sc, const view_2d& view, float inactive_alpha);

/// @brief Sketch mode's Scene-view input and overlay (spec/32_sketch_layer
///        DESIGN 6): pointer events become `sketch_tool` gestures on the
///        active sketch's sheet, shortcut keys pick tools and run actions, and the
///        in-progress shape, the selection boxes and the cell/brush guides
///        are drawn. Wheel zoom and middle-drag / Space-drag panning stay.
void draw_and_handle_sketch_tool(const wish::ui_element& node, const wish::context& s, const view_2d& base);

/// @brief Draws `NavMeshEditorWindow`'s baked navigation grid -- every
///        visible cell tinted by walkable/blocked/dynamically-blocked/cost
///        state (see `kNavWalkableColor`'s doc comment for the color
///        legend) via `nav_manager::for_each_cell_in_view()`, plus
///        `editor_manager::nav_test_path()`'s last queried path as a
///        polyline -- gated by `editor_manager::show_nav_overlay()`, same
///        call-site shape as `render_grid_overlay()`/`render_wireframe_overlay()`
///        above (right after each render mode's own composite).
///
///        Drawn with the base (distance-1) view: navigation is not projected
///        (spec/25_camera_parallax/DESIGN.md section 6.8).
void render_nav_overlay(const context& gs, scene& sc, const view_2d& view);

/// @brief Draws an arrow pointing uphill over every ramp of the maps
///        (spec/54_tilemap_levels DESIGN 4), so a flat view tells ramps from
///        floors.
void render_ramp_arrows(scene& sc, const view_2d& base, const slice_cut* cut = nullptr);

/// @brief Marks the walls seen edge on, which a flat view cannot draw. An
///        isometric view looks along the cells' diagonals and has none.
void render_side_walls(scene& sc, const view_2d& base, const slice_cut* cut = nullptr);

/// @brief `,` and `.` turn Scene view @p view left and right while hovered.
void handle_view_direction_keys(const context& gs, int32_t view);

/// @brief Ground perspective of the Scene view's 3D mode when the scene's
///        camera has none.
inline constexpr float kScenePerspective = 0.35f;

/// @brief The plane of the grid the Scene view edits: a level of the floor in a
///        top view, the facing side of a depth row in a side view.
struct edit_plane {
  view_2d view;          ///< Draws the plane (includes the tilemap's height).
  bool vertical = false; ///< Side view.
  vec2 origin{};         ///< World position of cell (0, 0).
  vec2 cell{32.0f, 32.0f};
  float level_height = 32.0f;
  float z = 0.0f;    ///< Top view: the plane's height in world units.
  int32_t level = 0; ///< The slice: a level, or in a side view a depth row or column.
  float row = 0.0f;  ///< Side view: the plane's view-space y.

  /// Screen position of (@p u, @p v) on the plane: a floor point, or in a side
  /// view a view-space x and a height.
  ImVec2 at(float u, float v) const {
    if (vertical) {
      const vec2 base = view.unturn({u, row});
      return to_im(view.to_screen_raised(base, {base.x, base.y - v}));
    }
    return to_im(view.to_screen_raised({u, v}, {u, v - z}));
  }
  /// The plane coordinates under @p screen, if it shows there.
  std::optional<vec2> point(vec2 screen) const {
    if (vertical)
      return view.point_on_row(screen, row);
    return view.point_on_floor(screen, z);
  }
  /// Where the grid lines start in plane coordinates, and their spacing.
  vec2 start() const {
    return vertical ? vec2{view.turn(origin).x, 0.0f} : origin;
  }
  vec2 step() const {
    if (!vertical)
      return cell;
    const bool sideways = view.heading == view_heading::east || view.heading == view_heading::west;
    return {sideways ? cell.y : cell.x, level_height};
  }
};

/// @brief The active plane of @p scene_name: the selected tilemap's cells and
///        level, else the active layer's with the editor grid's cells, on the
///        ground from above.
edit_plane make_edit_plane(context& gs, scene& sc, key_t scene_name, const view_2d& base);

void draw_plane_grid(ImDrawList* dl, const edit_plane& p);

/// @brief Marks where the pointer meets the plane: the cell under it, lines
///        along the plane through the point, its drop to the floor and its
///        coordinates.
void draw_plane_cursor(ImDrawList* dl, const edit_plane& p);

/// @brief While a tile tool is active, shows in this view what the other
///        Scene views are doing (spec/21_editor_ux/DESIGN.md section 4.1): the
///        slices they paint on, as strips where those cross this view's plane
///        @p p, and the block under the pointer in one of them. Tells the
///        others the same about this view, which the pointer is over when
///        @p hovered.
void share_tile_guides(ImDrawList* dl, context& gs, const edit_plane& p, int32_t view, bool hovered);

/// @brief A compass in a turned view's top-right corner: the needle points to
///        the world's north.
void draw_view_compass(const view_2d& view);

void render_selection_outline(const wish::context& s, const view_2d& base, scene& sc);

} // namespace bdg::genie::viewport

#endif
