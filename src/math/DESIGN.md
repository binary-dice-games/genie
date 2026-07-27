# src/math — 2D math library

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture.

Header-only, **no dependency on bison or wish** — genie uses its own 2D math
types rather than reusing ImGui's `ImVec2`, so the math layer stays testable
and reusable independent of the UI/render stack. Conversion to `ImVec2`
happens only at the render boundary (`src/render/DESIGN.md`), never inside
these headers.

## Types

- **`vec2.hpp`** — `struct vec2 { float x, y; };` with `+ - * /` (scalar and
  component-wise), `dot`, `length`, `normalized`.
- **`transform2d.hpp`** — a 2D affine transform (translation, rotation,
  non-uniform scale, shear) stored as a 3x2 matrix.
  - `compose(parent, local)` — builds a child's world transform from its
    parent's world transform and its own local transform; used by
    `object::world_transform()` (`src/scene/DESIGN.md`) walking up the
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
  (`src/render/DESIGN.md`), plus `intersect_ray(origin, dir) -> ray_hit`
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

## Bridging to `bison::dynamic` fields (`field_array_view.hpp`)

`bison::dynamic` has no native `vec2`/`rect`/`transform2d` field type — only
flat `std::vector<float>`. A *single* `vec2`-shaped field (e.g.
`pose_component::position_x/y`) is still stored as separate `*_x`/`*_y`
floats — that convention is unchanged and is **not** what this header
addresses.

What `field_array_view.hpp` addresses is the *array* case — a field that
logically holds a list of points, AABBs, or transforms — where the
underlying `std::vector<float>` can be reinterpreted as `T*` with zero copy,
since every genie math type is a standard-layout, padding-free struct of
`float`s (the same layout the SIMD batch helpers above already
reinterpret-cast to/from):

- `field_array_view<T>` (`T` = `vec2`/`rect`/`transform2d`) binds to a
  `bison::field&`, coercing an unset field to an empty vector, and exposes
  it as `size()`/`operator[]`/`resize()`/`push_back()`/iteration over a
  `std::span<T>`. Aliases: `vec2_array_view`, `rect_array_view`,
  `transform2d_array_view`.
- `as_array<T>(const bison::field&)` — read-only `std::span<const T>` for
  call sites that only need to read an already-populated field without
  binding a mutable view.

Deliberately kept out of `genie_math` itself (which stays bison-free) —
this header lives in its own `genie_math_dynamic` CMake target, depending on
both `genie_math` and `bison`, with its own test directory
(`src/math/tests_dynamic/`, kept separate from the bison-free
`src/math/tests/`). Any future array-shaped `bison::dynamic` field in the
scene graph should use this wrapper rather than hand-rolling another
`std::vector<float>` reinterpret_cast at the call site.

## Testing

`genie_math_tests` (GoogleTest): transform composition of a parent+child
chain against hand-computed expected points; rect intersection/containment
edge cases; every batch function's output matches its scalar-loop
equivalent across a range of counts (0, odd, even, in-place where
applicable); `transform_rect` checked against the brute-force corner-
transform AABB. `genie_math_tests_scalar_fallback` builds the identical
sources with `GENIE_MATH_FORCE_SCALAR` defined, verifying the non-SIMD path
in the same CI run.
