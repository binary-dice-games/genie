# 02_math — 2D math library (`src/math`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

Header-only, **no dependency on bison or wish** — genie uses its own 2D math
types rather than reusing ImGui's `ImVec2`, so the math layer stays testable
and reusable independent of the UI/render stack. Conversion to `ImVec2`
happens only at the render boundary (`spec/07_rendering/DESIGN.md`), never inside
these headers.

## Types

- **`vec2.hpp`** — `struct vec2 { float x, y; };` with `+ - * /` (scalar and
  component-wise), `dot`, `length`, `normalized`.
- **`transform2d.hpp`** — a 2D affine transform (translation, rotation,
  non-uniform scale, shear) stored as a 3x2 matrix.
  - `compose(parent, local)` — builds a child's world transform from its
    parent's world transform and its own local transform; used by
    `object::world_transform()` (`spec/04_scene_graph/DESIGN.md`) walking up the
    scene tree.
  - `apply(point)` / `apply_vector(dir)` — transform a point (includes
    translation) or a direction (ignores translation).
  - `transform_rect(rect)` — the rotation-aware world AABB of a rect
    (transforms center + half-extent via the matrix's absolute value — the
    standard Arvo AABB-transform trick — *not* a naive re-wrap of
    transformed min/max corners, which is wrong under rotation).
  - `inverse()`.
- **`rect.hpp`** — `struct rect { vec2 min, max; };` with
  `intersects`/`contains`, used for AABBs and the quad-tree
  (`spec/07_rendering/DESIGN.md`), plus `intersect_ray(origin, dir) -> ray_hit`
  (slab-method segment/rect intersection for line-of-sight checks).

## SIMD policy

`simd_config.hpp` centralizes SIMD availability detection: on x86-64, SSE2
is part of the baseline ABI (GCC/Clang via `__SSE2__`, MSVC via
`_M_X64`/`_M_AMD64`) and used with no extra build flags; every other target
(ARM, wasm, 32-bit x86) falls back to a plain scalar loop, selected entirely
at **compile time** — there is no runtime CPU dispatch. Defining
`GENIE_MATH_FORCE_SCALAR` forces the fallback path even on x86-64, which is
how the `genie_math_tests_scalar_fallback` CMake target exercises it from
ordinary dev/CI machines without real ARM/wasm hardware.

Only **batch** operations (many `vec2`/`rect` at once — `add_batch`,
`transform_rect_batch`, `intersects_batch`, `intersect_ray_batch`, ...) use
SIMD; single-value operations stay plain scalar code, since intrinsic
load/shuffle overhead is more likely to lose to scalar code than beat it at
2-4 floats per call. The batch functions exist because genie's actual hot
paths — transforming every vertex of a mesh by one world matrix, computing
world AABBs for every mesh cell when a layer's quad-tree rebuilds,
broad-phase culling one query rect against many candidates — operate on
*lists* against one shared value, not on isolated pairs. Each batch function
matches the actual query shape (one fixed value against a list) rather than
zipping two arbitrary lists together; e.g. "one point against many rects"
(mouse-click hit-testing) is implemented by reusing the "one rect against
many rects" kernel with the point as a zero-size rect, instead of a second
hand-written SIMD kernel.

## Bridging to `bison::dynamic` fields

`bison::dynamic` has no native `vec2`/`vec3`/`vec4`/`rect`/`transform2d`/
color field type — only flat numeric fields (`float`) and flat numeric
*array* fields (`std::vector<float>`). Two adaptor layers bridge genie's
math types onto those two underlying field shapes, both living in their own
`genie_math_dynamic` CMake target (depends on both `genie_math` and
`bison`, kept separate so `genie_math` itself stays bison-free), with tests
in `src/math/tests_dynamic/` (kept separate from the bison-free
`src/math/tests/`).

### Array fields (`field_array_view.hpp`)

For a field that logically holds a *list* of points, AABBs, or transforms,
the underlying `std::vector<float>` is reinterpreted as `T*` with zero
copy, since every genie math type is a standard-layout, padding-free struct
of `float`s (the same layout the SIMD batch helpers above already
reinterpret-cast to/from):

- `field_array_view<T>` (`T` = `vec2`/`rect`/`transform2d`) binds to a
  `bison::field&`, coercing an unset field to an empty vector, and exposes
  it as `size()`/`operator[]`/`resize()`/`push_back()`/iteration over a
  `std::span<T>`. Aliases: `vec2_array_view`, `rect_array_view`,
  `transform2d_array_view`.
- `as_array<T>(const bison::field&)` — read-only `std::span<const T>` for
  call sites that only need to read an already-populated field without
  binding a mutable view.

Any array-shaped `bison::dynamic` field in the scene graph should use this
wrapper rather than hand-rolling another `std::vector<float>`
reinterpret_cast at the call site.

### Single-vector fields (`field_vector_view.hpp`)

Per the root [DESIGN.md](../01_core_architecture/DESIGN.md#architectural-decisions)'s
vector-field decision, a *single* vector-shaped value (`pose_component`'s
position/scale, `sprite_component`'s tint color, `light_component`'s color)
is one field, not one field per component — this is the single-value
counterpart to `field_array_view` above, over the same
`std::vector<float>`-as-flat-numeric-field shape bison already exposes, just
constrained to always hold exactly `N` elements instead of a variable-length
list:

- `field_vector_view<T>` binds to a `bison::field&`, coerces an unset field
  to `N` zero-initialized elements (`N = sizeof(T) / sizeof(float)`) on
  first access rather than leaving it empty (unlike the array adaptor, a
  vector field is never legitimately "absent," so there is no meaningful
  empty state to preserve), and exposes it as a mutable `std::span<float,
  N>` plus `operator T() const`/`operator=(const T&)` conversions so call
  sites can read/write it as an ordinary `vec2`/color value without manually
  indexing the span. Same zero-copy reinterpret as the array adaptor.
- `as_vector<T>(const bison::field&)` — read-only `T` for call sites that
  only have a `const bison::field&` (e.g. a `const bison::dynamic&`
  render-path parameter) and so cannot bind a mutable `field_vector_view`;
  the single-vector counterpart to `as_array<T>()` above. Unlike
  `field_vector_view`'s constructor, does not coerce an unset field to zero
  (there is nothing to write the coerced value back into through a `const`
  reference) — throws if the field isn't already populated.
- Aliased per concrete type as it's needed at each call site (e.g.
  `vec2_field_view`, mirroring `vec2_array_view`'s naming).

`color3`/`color4` (`src/math/color.hpp`) are plain, standard-layout structs
of `float`s, no bison/wish dependency, following `vec2.hpp`'s own shape --
used for every color-shaped single-vector field (`light_component::"color"`
is `color3`; `text_component`/`sprite_component`/`animated_sprite_component`'s
`"color"` tint fields are `color4`).

## Testing

`genie_math_tests` (GoogleTest): transform composition of a parent+child
chain against hand-computed expected points; rect intersection/containment
edge cases; every batch function's output matches its scalar-loop
equivalent across a range of counts (0, odd, even, in-place where
applicable); `transform_rect` checked against the brute-force corner-
transform AABB. `genie_math_tests_scalar_fallback` builds the identical
sources with `GENIE_MATH_FORCE_SCALAR` defined, verifying the non-SIMD path
in the same CI run.
