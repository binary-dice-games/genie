// MIT License © 2026 Binary Dice Games
/**
 * @file view_2d.hpp
 * @brief genie::view_2d -- how one 2D coordinate space maps onto one
 *        viewport (spec/25_camera_parallax/DESIGN.md section 3.2).
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>
#include <optional>

namespace bdg::genie {

/// @brief Which way a view looks, in quarter turns (spec/53_view_directions/
///        DESIGN.md section 2). `north` puts world -y up on screen, `east`
///        world +x, `south` world +y and `west` world -x. The diagonals are
///        the headings of an isometric view (`view_pitch::isometric`), each
///        an eighth of a turn left of the quarter heading 4 values before it.
enum class view_heading : unsigned char {
  north,
  east,
  south,
  west,
  north_west,
  north_east,
  south_east,
  south_west
};

/// @brief Whether @p h looks along a cell's diagonal (an isometric view).
constexpr bool is_diagonal(view_heading h) {
  return static_cast<unsigned char>(h) >= 4;
}

/// @brief The quarter heading of @p h: itself, or for a diagonal the authored
///        view direction it was made from (`diagonal_heading()`).
constexpr view_heading quarter_heading(view_heading h) {
  return static_cast<view_heading>(static_cast<unsigned char>(h) % 4);
}

/// @brief The diagonal an isometric view with direction @p h looks along: an
///        eighth of a turn to its left (`north` gives `north_west`, with +x
///        running down-right and +y down-left on screen).
constexpr view_heading diagonal_heading(view_heading h) {
  return static_cast<view_heading>(static_cast<unsigned char>(h) % 4 + 4);
}

/// @brief "North", "East", "South" or "West": the view direction as authored,
///        so a diagonal gives its `quarter_heading()`.
constexpr const char* view_heading_name(view_heading h) {
  constexpr const char* kNames[] = {"North", "East", "South", "West"};
  return kNames[static_cast<unsigned char>(quarter_heading(h))];
}

/// @brief @p h turned by @p quarters quarter turns to the right (negative:
///        to the left). A diagonal stays one.
constexpr view_heading turned_heading(view_heading h, int quarters) {
  const int turned = ((static_cast<int>(quarter_heading(h)) + quarters) % 4 + 4) % 4;
  return static_cast<view_heading>(turned + (is_diagonal(h) ? 4 : 0));
}

/// @brief What a view looks along (spec/55_side_view/DESIGN.md section 2):
///        `top` down onto the floor, keeping heights (the oblique view of
///        53), `side` horizontally, so height is screen up and depth does not
///        show without perspective. `isometric` is `top` seen along the
///        cells' diagonals with the ground foreshortened 2:1
///        (spec/61_isometric_view): a square cell is drawn as a diamond.
enum class view_pitch : unsigned char { top, side, isometric };

/// @brief "Top", "Side" or "Isometric".
constexpr const char* view_pitch_name(view_pitch p) {
  return p == view_pitch::side ? "Side" : p == view_pitch::isometric ? "Isometric" : "Top";
}

/// @brief The heading a view of pitch @p p authored to look @p direction has.
constexpr view_heading heading_for(view_heading direction, view_pitch p) {
  return p == view_pitch::isometric ? diagonal_heading(direction) : quarter_heading(direction);
}

/// @brief Screen height of a unit of ground depth in an isometric view: cells
///        are diamonds twice as wide as high.
inline constexpr float kIsometricSquash = 0.5f;

/**
 * @brief A camera view of one coordinate space: the only implementation of
 *        genie's world <-> screen projection.
 *
 * `screen = (turn(world) - camera) * zoom + size / 2 + origin`, where
 * `turn()` rotates the world about the camera by `heading` (an isometric
 * view also scales the ground's y by `ground_squash()`). "View space" is
 * the turned world: its +x is screen right and its +y screen down. World and
 * screen are both Y-down. A viewport's *base* view is built from its camera; each
 * layer's view is derived from it with `for_scale()` (parallax, scale
 * `1 / camera_distance`) or `fixed_to_camera()` (screen-space layers) --
 * see `layer_view()` in `src/scene/layer.hpp`.
 */
struct view_2d {
  vec2 camera{};      ///< Camera centre, in this space's coordinates.
  float zoom = 1.0f;  ///< Pixels per unit of this space.
  vec2 size{};        ///< Viewport size in pixels.
  vec2 origin{};      ///< Screen position of the viewport's top-left.
  /// Ground perspective strength `s` in `[0, 1)` (spec/49_fake_perspective/
  /// DESIGN.md section 2): the plane is tilted so the scale is `1 + s` at the
  /// screen's bottom edge and `1 - s` at its top edge. 0 is orthographic.
  float perspective = 0.0f;
  /// How much raised geometry (tilemap level floors and walls, see
  /// `to_screen_raised()`) converges with height, in `[0, 1]`: 1 is a camera
  /// looking down (walls lean away from the middle), 0 keeps verticals
  /// parallel to the screen's y axis. Upright billboards never lean. Only
  /// used with `perspective`.
  float lean = 0.0f;
  /// A diagonal exactly when `pitch` is `isometric` (`heading_for()`), except
  /// in the `facing_north()` view of already turned points.
  view_heading heading = view_heading::north;
  view_pitch pitch = view_pitch::top;
  /// World units of height added to everything drawn: the drawn object's
  /// elevation minus the camera's.
  float lift = 0.0f;
  /// `side` with perspective: how far the eye is above the camera's focus, in
  /// world units, so that floors are seen.
  float horizon = 0.0f;
  /// World units per level: the scene grid's `"cell_size"` (spec/56). 0 in
  /// views that are not placed on the grid (screen-space and backdrop
  /// layers, `fixed_to_camera()`). Not used by the projection; it lets a
  /// view built for one object add its `lift`.
  float level_height = 0.0f;
  /// Set for one upright object's overlays: `to_screen()` and `to_world()`
  /// then map points of a billboard standing on this ground point.
  std::optional<vec2> stand{};
  /// The view keeps art on whole screen pixels (a camera with `"pixel_snap"`
  /// and a whole zoom): what stands at a height that is none is rounded to one
  /// (spec/75_buildings/DESIGN.md section 3.6). Not used by the projection.
  bool whole_pixels = false;
  /// Side view: depth rows nearer than this turned coordinate
  /// (`turn_vector(world).y`) are not drawn (spec/55 DESIGN 3.3).
  std::optional<float> near_row{};

  /// @brief Whether the ground point @p world is cut off by `near_row`.
  bool in_front(vec2 world) const { return near_row && turn_vector(world).y > *near_row + 0.5f; }

  /// @brief Whether the view neither turns, tilts nor lifts, so a world
  ///        rectangle is a screen rectangle of the same orientation.
  bool is_identity() const {
    return !needs_upright() && heading == view_heading::north;
  }

  /// @brief Whether a ground point alone does not give a screen position by
  ///        the flat mapping: heights and depth have to be projected.
  bool needs_upright() const { return perspective != 0.0f || pitch != view_pitch::top || lift != 0.0f; }

  /// @brief Screen height of a unit of ground depth, as a multiple of `zoom`:
  ///        1, or `kIsometricSquash`. Heights are never foreshortened.
  float ground_squash() const { return pitch == view_pitch::isometric ? kIsometricSquash : 1.0f; }

  /// @brief A world direction (or offset) as a view-space one.
  vec2 turn_vector(vec2 d) const {
    if (is_diagonal(heading)) {
      const vec2 q = quarter_turn(d);
      return {(q.x - q.y) * kDiagonal, (q.x + q.y) * kDiagonal};
    }
    return quarter_turn(d);
  }

  /// @brief @p d turned by the `quarter_heading()` of `heading`: along the
  ///        cells' axes in every view (`turn_vector()` when not diagonal).
  vec2 quarter_turn(vec2 d) const {
    switch (quarter_heading(heading)) {
    case view_heading::east:
      return {d.y, -d.x};
    case view_heading::south:
      return {-d.x, -d.y};
    case view_heading::west:
      return {-d.y, d.x};
    default:
      return d;
    }
  }

  /// @brief Inverse of `turn_vector()`.
  vec2 unturn_vector(vec2 d) const {
    if (is_diagonal(heading))
      d = {(d.x + d.y) * kDiagonal, (d.y - d.x) * kDiagonal};
    switch (quarter_heading(heading)) {
    case view_heading::east:
      return {-d.y, d.x};
    case view_heading::south:
      return {-d.x, -d.y};
    case view_heading::west:
      return {d.y, -d.x};
    default:
      return d;
    }
  }

  /// @brief The ground offset drawn as the view-space offset @p d of screen
  ///        size (screen pixels / `zoom`), without perspective: undoes the
  ///        foreshortening, then the turn.
  vec2 ground_vector(vec2 d) const { return unturn_vector({d.x, d.y / ground_squash()}); }

  /// @brief @p r (world ground) grown to also hold the floor points of what
  ///        stands between @p lowest and @p highest above or below the ground
  ///        and is drawn inside @p r: heights are screen up in every view.
  rect raised_reach(rect r, float lowest, float highest) const {
    const rect base = r;
    for (const float height : {std::min(lowest, 0.0f), std::max(highest, 0.0f)}) {
      const vec2 shift = ground_vector({0.0f, height});
      r.min = {std::min(r.min.x, base.min.x + shift.x), std::min(r.min.y, base.min.y + shift.y)};
      r.max = {std::max(r.max.x, base.max.x + shift.x), std::max(r.max.y, base.max.y + shift.y)};
    }
    return r;
  }

  /// @brief The world point @p p in view space (turned about `camera`).
  vec2 turn(vec2 p) const {
    if (heading == view_heading::north)
      return p;
    return camera + turn_vector(p - camera);
  }

  /// @brief Inverse of `turn()`.
  vec2 unturn(vec2 q) const {
    if (heading == view_heading::north)
      return q;
    return camera + unturn_vector(q - camera);
  }

  /// @brief The same camera facing north: the view that draws view-space
  ///        coordinates (`turn()`, `view_transform()`).
  view_2d facing_north() const {
    view_2d v = *this;
    v.heading = view_heading::north;
    return v;
  }

  /// @brief The bounding box of world rect @p r in view space.
  rect turn_rect(const rect& r) const {
    if (heading == view_heading::north)
      return r;
    const vec2 a = turn(r.min), b = turn(r.max);
    rect out{{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
    if (is_diagonal(heading)) {
      for (const vec2 corner : {turn({r.max.x, r.min.y}), turn({r.min.x, r.max.y})}) {
        out.min = {std::min(out.min.x, corner.x), std::min(out.min.y, corner.y)};
        out.max = {std::max(out.max.x, corner.x), std::max(out.max.y, corner.y)};
      }
    }
    return out;
  }

  /// @brief An object's world transform as its view-space one, so that code
  ///        written for a north view (`facing_north()`) draws and picks it.
  ///        A flat object turns with the ground; an @p upright one only moves,
  ///        keeping its shape, so that the point @p local_floor it stands on
  ///        lands on that point turned (spec/53_view_directions 3.1).
  transform2d view_transform(const transform2d& world, bool upright, vec2 local_floor = {}) const {
    if (heading == view_heading::north)
      return world;
    if (upright) {
      const vec2 base = world.apply(local_floor);
      const vec2 moved = turn(base) - base;
      transform2d out = world;
      out.tx += moved.x;
      out.ty += moved.y;
      return out;
    }
    const vec2 x = turn_vector({1.0f, 0.0f}), y = turn_vector({0.0f, 1.0f});
    const vec2 t = turn({0.0f, 0.0f});
    return transform2d::compose(transform2d{x.x, y.x, x.y, y.y, t.x, t.y}, world);
  }

  /// sin 45 = cos 45, the extra turn of a diagonal heading.
  static constexpr float kDiagonal = 0.70710678118654752f;

  /// Smallest depth factor `depth()` returns: points at or past the horizon
  /// clamp here instead of dividing by zero.
  static constexpr float kMinDepth = 0.02f;

  /// @brief Change of `depth()` per unit of screen height (in units of
  ///        1 / `zoom`) at the camera: 0 without perspective.
  float depth_slope() const {
    return perspective == 0.0f || size.y <= 0.0f ? 0.0f : perspective * 2.0f * zoom / size.y;
  }

  /// @brief Depth factor `w` of the ground row at view-space @p view_y: 1 at
  ///        the camera's row, below 1 nearer the camera (drawn bigger).
  float depth(float view_y) const {
    if (perspective == 0.0f || size.y <= 0.0f)
      return 1.0f;
    const float w = 1.0f - depth_slope() * ground_squash() * (view_y - camera.y);
    return w < kMinDepth ? kMinDepth : w;
  }

  /// @brief Ground scale at view row @p view_y: pixels per world unit there,
  ///        as a multiple of `zoom` (`1 / depth()`).
  float scale_at(float view_y) const { return 1.0f / depth(view_y); }

  /// @brief Screen position (pixels) of the ground point @p world.
  vec2 to_screen(vec2 world) const {
    if (stand)
      return to_screen_upright(*stand, world);
    if (lift != 0.0f)
      return to_screen_upright(world, world);
    return ground_screen(world);
  }

  /// @brief `to_screen()` of a ground point at height 0, ignoring `lift`.
  vec2 ground_screen(vec2 world) const {
    const vec2 q = turn(world);
    if (pitch == view_pitch::side)
      return {(q.x - camera.x) * zoom * scale_at(q.y) + size.x * 0.5f + origin.x, side_screen_y(q.y, 0.0f)};
    const float k = scale_at(q.y);
    return {(q.x - camera.x) * zoom * k + size.x * 0.5f + origin.x,
            (q.y - camera.y) * ground_squash() * zoom * k + size.y * 0.5f + origin.y};
  }

  /// @brief Screen y in a `side` view of height @p z at view row @p view_y.
  float side_screen_y(float view_y, float z) const {
    // Without perspective there is no eye height: z is just screen up.
    const float eye = perspective == 0.0f ? 0.0f : horizon;
    return -((z - eye) * scale_at(view_y) + eye) * zoom + size.y * 0.5f + origin.y;
  }

  /// @brief Inverse of `to_screen()`. Precondition: `zoom != 0`. A screen
  ///        point at or above the horizon maps to the far clamp. A `side` view
  ///        gives the point of the camera's own depth row under @p screen (use
  ///        `to_world_upright()` for its height).
  vec2 to_world(vec2 screen) const {
    if (stand)
      return to_world_upright(*stand, screen);
    const float sx = (screen.x - origin.x - size.x * 0.5f) / zoom;
    const float sy = (screen.y - origin.y - size.y * 0.5f) / zoom;
    if (pitch == view_pitch::side)
      return unturn({sx + camera.x, camera.y});
    float w = 1.0f;
    if (perspective != 0.0f && size.y > 0.0f) {
      const float d = 1.0f + perspective * 2.0f / size.y * zoom * sy;
      w = 1.0f / (d < kMinDepth ? kMinDepth : d);
    }
    return unturn({sx * w + camera.x, sy * w / ground_squash() + camera.y});
  }

  /// @brief The ground point whose point @p z world units up (before `lift`)
  ///        is drawn at @p screen: where the pointer meets a level of the grid
  ///        (`top` pitch). Empty at or above the horizon.
  std::optional<vec2> point_on_floor(vec2 screen, float z) const {
    const float height = z + lift;
    const float sx = screen.x - origin.x - size.x * 0.5f;
    const float sy = screen.y - origin.y - size.y * 0.5f;
    const float squash = ground_squash();
    const float a = depth_slope() * squash;
    // Solves sy = zoom * (squash * u - height) / (1 - a * u) for
    // u = view y - camera y.
    const float den = zoom * squash + a * sy;
    if (den <= 0.0f)
      return std::nullopt;
    const float u = (sy + zoom * height) / den;
    if (1.0f - a * u < kMinDepth)
      return std::nullopt;
    const float w = depth_after_rise(camera.y + u, height);
    return unturn({camera.x + sx * w / zoom, camera.y + u});
  }

  /// @brief Where the pointer at @p screen meets the vertical plane at view row
  ///        @p view_y (`side` pitch): x is the view-space x there, y the
  ///        height above the view's base (`lift` removed).
  vec2 point_on_row(vec2 screen, float view_y) const {
    const float sx = screen.x - origin.x - size.x * 0.5f;
    const float sy = screen.y - origin.y - size.y * 0.5f;
    const float eye = perspective == 0.0f ? 0.0f : horizon;
    const float d = depth(view_y);
    return {camera.x + sx * d / zoom, eye + (-sy / zoom - eye) * d - lift};
  }

  /// @brief Clip-space (NDC) position of the ground point @p world, ignoring
  ///        `origin`: the viewport's top-left maps to `(-1, -1)`, its
  ///        bottom-right to `(1, 1)` (spec/07_rendering/DESIGN.md,
  ///        "Clip-space orientation"). Precondition: non-zero `size`.
  vec2 to_clip(vec2 world) const {
    const vec2 s = to_screen(world) - origin;
    return {s.x / size.x * 2.0f - 1.0f, s.y / size.y * 2.0f - 1.0f};
  }

  /// @brief Screen position of @p point on an upright object standing at the
  ///        ground point @p base: the offset from the base, scaled by the
  ///        ground scale at the base (spec/49 section 2). The object is one
  ///        billboard facing the screen: a single scale all over it, so its
  ///        verticals stay vertical whatever `lean` is. Only @p base turns
  ///        with the view; `point - base` is in view space (screen right,
  ///        height), so billboards keep facing the viewer. Equals
  ///        `to_screen(point)` when `is_identity()`.
  vec2 to_screen_upright(vec2 base, vec2 point) const { return project_from(base, point, lift); }

  /// @brief Screen position of @p point of raised geometry over the ground
  ///        point @p base: a tilemap's level floors and walls, which are no
  ///        billboards. As `to_screen_upright()`, but x takes the depth of
  ///        the point's own height, so with `lean` a wall meets the floor on
  ///        top of it.
  vec2 to_screen_raised(vec2 base, vec2 point) const {
    return project_from(base, point, base.y - point.y + lift);
  }

  /// @brief Inverse of `to_screen_upright()`: the point of an upright object
  ///        standing at the ground point @p base that is drawn at @p screen.
  ///        Used for exact picking of billboards.
  vec2 to_world_upright(vec2 base, vec2 screen) const {
    const vec2 b = ground_screen(base);
    const vec2 q = turn(base);
    const float k = zoom * scale_at(q.y);
    // In a side view `b.y` is the screen height of the base's floor.
    const float z = (b.y - screen.y) / k;
    const float w = depth_after_rise(q.y, lift);
    const float x = camera.x + (screen.x - size.x * 0.5f - origin.x) * w / zoom;
    return {heading == view_heading::north ? x : base.x + (x - q.x), base.y - (z - lift)};
  }

  /// @brief Depth factor of a point @p z world units above the view-space
  ///        ground row @p base_y: rising is as good as moving that many units toward
  ///        the camera (a 45-degree look; spec/49 section 2).
  float depth_after_rise(float base_y, float z) const {
    if (pitch == view_pitch::side)
      return depth(base_y); // a pinhole looking level: height changes no depth
    if (perspective == 0.0f || size.y <= 0.0f)
      return 1.0f;
    const float w = depth(base_y) - lean * perspective * 2.0f * zoom / size.y * z;
    return w < kMinDepth ? kMinDepth : w;
  }

  /// @brief `to_clip()` for an upright object's @p point (see
  ///        `to_screen_upright()`).
  vec2 to_clip_upright(vec2 base, vec2 point) const {
    const vec2 s = to_screen_upright(base, point) - origin;
    return {s.x / size.x * 2.0f - 1.0f, s.y / size.y * 2.0f - 1.0f};
  }

  /// @brief `to_clip()` for a @p point of raised geometry (see
  ///        `to_screen_raised()`).
  vec2 to_clip_raised(vec2 base, vec2 point) const {
    const vec2 s = to_screen_raised(base, point) - origin;
    return {s.x / size.x * 2.0f - 1.0f, s.y / size.y * 2.0f - 1.0f};
  }

  /// @brief The world rect the viewport covers (for culling). With
  ///        perspective: the bounding box of the visible ground, padded by
  ///        `perspective` times the half view size so that upright objects,
  ///        drawn larger than their world size near the camera, are not culled
  ///        while partly on screen.
  rect visible_rect() const {
    float half_w = (size.x * 0.5f) / zoom;
    float half_h = (size.y * 0.5f) / zoom;
    if (pitch == view_pitch::side) {
      // Every depth row may show: what a row lies behind hides, not culls.
      constexpr float kRows = 1.0e5f;
      const float x = half_w / (1.0f - perspective) * (1.0f + perspective);
      const vec2 a = unturn_vector({-x, -kRows}), b = unturn_vector({x, kRows});
      return rect{{camera.x + std::min(a.x, b.x), camera.y + std::min(a.y, b.y)},
          {camera.x + std::max(a.x, b.x), camera.y + std::max(a.y, b.y)}};
    }
    // The extent of a view-space box about the camera, turned back to the world.
    auto unturned_box = [&](vec2 lo, vec2 hi) {
      rect out{camera, camera};
      for (const vec2 corner : {lo, vec2{hi.x, lo.y}, hi, vec2{lo.x, hi.y}}) {
        const vec2 p = camera + unturn_vector(corner);
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
      }
      return out;
    };
    if (perspective == 0.0f && is_diagonal(heading)) {
      const vec2 reach{half_w, half_h / ground_squash()};
      return unturned_box({-reach.x, -reach.y}, reach);
    }
    if (perspective == 0.0f) {
      const bool sideways = heading == view_heading::east || heading == view_heading::west;
      const float x = sideways ? half_h : half_w, y = sideways ? half_w : half_h;
      return rect{{camera.x - x, camera.y - y}, {camera.x + x, camera.y + y}};
    }
    const float s = perspective;
    const float pad_x = s * half_w;
    const float pad_y = s * half_h;
    const float far_w = half_w / (1.0f - s);
    return unturned_box({-far_w - pad_x, (-half_h / (1.0f - s) - pad_y) / ground_squash()},
        {far_w + pad_x, (half_h / (1.0f + s) + pad_y) / ground_squash()});
  }

  /// @brief This view with `zoom * s`: a layer at distance `1 / s`.
  view_2d for_scale(float s) const {
    view_2d v = *this;
    v.zoom = zoom * s;
    return v;
  }

  /// @brief This view with the camera at the origin: a layer that does not
  ///        move with the camera but keeps its zoom. It is neither tilted nor
  ///        turned: screen-space layers (the HUD) ignore both.
  view_2d fixed_to_camera() const {
    view_2d v = *this;
    v.camera = vec2{};
    v.perspective = 0.0f;
    v.heading = view_heading::north;
    v.pitch = view_pitch::top;
    v.lift = 0.0f;
    v.horizon = 0.0f;
    v.level_height = 0.0f;
    v.stand.reset();
    v.near_row.reset();
    return v;
  }

private:
  /// Screen position of @p point over the ground point @p base, with x taken
  /// at the depth of @p depth_height above it.
  vec2 project_from(vec2 base, vec2 point, float depth_height) const {
    const vec2 b = ground_screen(base);
    const float z = base.y - point.y + lift; // height above the floor
    const vec2 q = turn(base);
    const float x = heading == view_heading::north ? point.x : q.x + (point.x - base.x);
    const float k = zoom * scale_at(q.y);
    if (pitch == view_pitch::side)
      return {size.x * 0.5f + origin.x + (x - camera.x) * k, side_screen_y(q.y, z)};
    // Height brings a point nearer the camera, so it is drawn larger about
    // the screen's centre column (verticals converge below the view, like a
    // camera looking down); the vertical extent stays in world units.
    const float w = depth_after_rise(q.y, depth_height);
    return {size.x * 0.5f + origin.x + (x - camera.x) * zoom / w, b.y - z * k};
  }
};

} // namespace bdg::genie
