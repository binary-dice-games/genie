# 17_navigation — navigation mesh & pathfinding (`src/navigation`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

Box2D-backed collision (`spec/11_physics/DESIGN.md`) only ever answers "is this
colliding right now" — never "how do I get from A to B." `src/navigation/`
adds a grid-based navigation mesh built from that same collision geometry:
`nav_manager::bake()` rasterizes every `Static` `RigidbodyComponent`/
`NavTerrainComponent` shape into a cost-weighted grid, `find_path()` runs
weighted A* over it, and dynamic obstacles (doors, enemies) can mark/unmark
cells blocked without a full rebake. Both of genie's view conventions are
supported: an omnidirectional "Topdown" mode and a ground/jump/fall-aware
"Sideview" mode for platformer-style movement.

**Algorithm: custom grid-based A*, not a vendored navmesh library**
(Recast/Detour). The problem is explicitly grid-based, with per-edge cost
and cheap dynamic-obstacle toggling — a polygon-mesh library built around
3D-voxelized walkable surfaces is the wrong shape for a uniform 2D grid, and
genie's own idiom (`quad_tree`, `spec/07_rendering/DESIGN.md`) already favors
small, dependency-free in-house spatial code over vendored geometry
libraries. Not Jump Point Search either — JPS assumes uniform edge cost and
prunes based on that assumption, incompatible with weighted terrain.

## `nav_grid` (`src/navigation/nav_grid.hpp`)

A sparse, cost-weighted grid + weighted-A* pathfinder, header-only and
entirely dependency-free (no bison/scene includes) — mirrors
`quad_tree.hpp`'s own self-contained design so it is unit-testable in
isolation. **Sparse, not dense**: genie's world extent is effectively
unbounded (`layer::kWorldExtent`), so a dense 2D array sized to the whole
world is never safe — cells live in sparse 32×32-cell chunks per level
(`nav_cell_store`, a hash map of chunks keyed by chunk coordinate, with a
presence bit per cell), and an absent cell is equivalent to
`walkable == false`. A* keeps its bookkeeping in a per-thread, stamped,
chunked search state, and `version()` counts changes for memos
(spec/59_main_loop_performance/DESIGN.md section 5.1). Grid copies share
their data copy-on-write, so `nav_manager::request_path()` searches a
snapshot on a worker thread (same document, section 5.7). A bake is a
scene gather (main thread) followed by a pure grid build, and
`bake_async()` runs the build on that worker (section 8.1). On top-down
grids those worker searches go through `nav_hierarchy` (HPA*,
`src/navigation/nav_hierarchy.hpp`, section 5.6) once start and goal are
two or more chunks apart. Each chunk carries a revision
(`chunk_revision_at()`) and `layout_revision()` counts wall/floor/volume
changes, so its cluster graph is rebuilt only where cells changed.
Synchronous `find_path*()` keeps the plain A*.

**Cost model**: no separate edge-cost table — the cost of moving into a
cell is `distance * destination_cell.terrain_cost` (1.0 orthogonal,
sqrt(2) diagonal, or the actual cell-space Euclidean distance for a
Sideview jump/fall edge). `topdown_neighbors()` is 8-way with
corner-cutting prevention (a diagonal move is excluded unless both
orthogonal cells adjacent to it are also walkable). The A* heuristic
(octile distance) does not account for a `terrain_cost` below 1.0, so a
very cheap "road" cell can make the search mildly non-admissible in
principle — acceptable for game pathfinding, where "a good path, found
quickly" matters more than a formal optimality proof.

**Sideview movement** (`platformer_neighbors()`) classifies a walkable cell
as **standable** iff the cell directly below it is blocked
(`recompute_standable()`), then generates three edge kinds between
standable cells only: **walk** (left/right, same height or a one-cell step
up — a step *down* is deliberately not a separate offset, since it's
exactly what a 1-cell-deep fall edge already produces), **fall** (stepping
into an open, non-standable adjacent cell and scanning straight down for
the first standable landing cell), and **jump** (any other standable cell
within `jump_distance`/`jump_height` reach whose straight line isn't
geometrically obstructed, `segment_clear()`). This is a simplified
*reachability* rule, not a physically simulated parabolic arc derived from
the scene's actual Box2D gravity — a stated follow-up, not implemented.
Flight is a per-query override (`allow_flight`), not a separate bake: a
flying agent's connectivity is exactly the Topdown omnidirectional rule, so
`find_path()` swaps in `topdown_neighbors()` even on a Sideview-baked grid,
rather than needing its own bake or mode.

**`find_path()`**: snaps arbitrary world-space start/end points to the
nearest walkable cell (`nearest_walkable()`, expanding-ring search — needed
since a point can legally be flush against a wall), runs weighted A* (binary
heap, octile heuristic), then **cost-aware string-pulls** the raw
cell-center waypoints via `segment_clear()` (a bounded, `rect::
intersect_ray()`-based obstruction check). The cost-awareness matters: on a
fully open but unevenly costed grid (a "rough terrain" patch with nothing
physically blocking it), every point is in line of sight of every other
one, so a *purely geometric* string-pull would collapse a cost-avoiding
detour straight back through the expensive patch it was built to avoid —
`string_pull()` only takes a shortcut when its sampled terrain cost
(`estimate_segment_cost()`) isn't meaningfully worse than what the search
itself already found for that span. Both costs are in cell units (a segment's
length divided by the cell size, times terrain cost), so the comparison holds
at any cell size.

`segment_clear()` tests the cells a segment passes through and their
neighbours (O(length), the same answer as scanning the segment's bounding
box), and only the walls registered in the 8 × 8-cell buckets along it.
`string_pull()` stops looking ahead from a waypoint after 16 consecutive
failed candidates (spec/59_main_loop_performance/DESIGN.md section 5.2, D2).

`bake()`/`find_path()` are each also exposed as bison methods
(spec/18_architecture_migration/PLAN.md step 7's public-API-surface audit), taking the target
`scene` as a `dynamic_ptr` param (`nav_manager` has no `scene_manager`
dependency of its own to resolve one by name) -- `bake()`'s bison method
always uses `nav_bake_params_from_scene()`, matching `NavMeshEditorWindow`'s
own calling convention, since a scene's `nav_*` fields are already the
single source of truth for its bake params.

**Caller contract**: `segment_clear()` treats an *absent* cell exactly like
an explicitly blocked one, so any caller relying on it (jump-edge
feasibility, string-pulling) must have pre-filled its whole navigable bounds
before relying on it — correct once `bake()`'s two-pass "mark the whole
bounds open, then block the obstacle-covered cells" order has run, but a
caller that only opens a handful of specific cells (a sparse test grid) will
see false obstructions from cells nobody ever opened.

## `nav_manager` (`src/navigation/nav_manager.hpp/.cpp`)

Session-scoped singleton mirroring `physics_manager`'s exact shape
(`spec/11_physics/DESIGN.md`): one `nav_grid` per *scene* (not per session, same
reasoning as one `b2WorldId` per scene), constructor-injected
`event_manager`, no pimpl (unlike `physics_manager`'s Box2D isolation,
`nav_grid.hpp` has no heavy third-party dependency to hide).

**Rasterizes scene geometry directly, not through `physics_manager`.**
`physics_manager` deliberately keeps every Box2D type behind its own pimpl
with no public shape accessor — `bake()` instead reads
`RigidbodyComponent`/`NavTerrainComponent` fields (see
[../11_physics/DESIGN.md](../11_physics/DESIGN.md) for `rigidbody_component`'s
own shape/field model) and `object::world_transform()` directly, the same
information `physics_manager::sync_pre_step()` itself reads to build Box2D
shapes, with no dependency on `physics_manager` at all. Point-in-shape
tests are exact and rotation-aware (`world.inverse()` maps a candidate
cell's world center into the shape's own local space), not just an AABB
overlap.

**`bake(scene&, nav_bake_params)`** — explicit only, never automatic:

1. Auto-derives bounds as the union of every `Static` `RigidbodyComponent`
   and `NavTerrainComponent` shape's world AABB, expanded by
   `bounds_margin` (a scene with open ground past its placed geometry needs
   the margin to have any walkable area there at all). No geometry at all
   leaves the scene un-baked.
2. Marks every cell within bounds open.
3. Rasterizes every `Static` body's shape (`rigidbody_collider()`, so with
   its `"offset"` and `"Sprite"` collider) as blocked. **Only `Static`
   bodies ever bake as blocking** — a `Dynamic` body's position isn't
   stable authoring data (re-baking every physics step would be far too
   expensive), and `Kinematic` bodies (the natural fit for a door) are the
   intended use case for `NavBlockingComponent` instead, so a door's state
   can flip without touching the baked grid at all.
4. Grows every blocked cell outward by `ceil(agent_radius / cell_size)`
   cells (Minkowski-sum padding), so a point-based A* still respects agent
   size without a per-agent-size grid.
5. Applies `NavTerrainComponent`'s `cost_multiplier` to still-walkable
   cells via `max(existing, new)`, so overlapping cost zones don't stack
   multiplicatively.
6. `recompute_standable()` in Sideview mode.

**`tick(scene&)`** keeps an *already-baked* grid's cells in sync with every
currently-blocking `NavBlockingComponent`, every frame — no separate
dynamic-overlay layer `find_path()` needs to know about. A cell newly
covered by an obstacle has its prior state saved (`nav_grid::cell_state()`)
and is marked blocked; a cell no longer covered has its state restored
exactly (`nav_grid::set_cell_state()`). Rebuilding the full "currently
blocked" set from scratch every tick (rather than incremental ref-counting)
is simpler and correct: presence in this tick's set vs. last tick's is
exactly the "became blocked"/"became unblocked" transition, and multiple
overlapping obstacles over the same cell naturally can't prematurely
unblock it (the cell only leaves the set once *no* currently-blocking
component covers it). Publishes `"nav_grid_changed"_key` (dispatched
immediately, mirroring `physics_manager`'s own collision/trigger event
pattern) only when the overlay actually changed.

**In-flight replanning is out of scope.** `find_path()` is a point-in-time
query; an agent already mid-path is not automatically notified or
re-routed when a cell along its remaining path becomes blocked.
`"nav_grid_changed"` gives calling code a hook to react and decide to
re-query — no automatic replanning is implemented.

## Persistence

Only *authoring* data is serialized, never the baked grid itself — the same
principle `RigidbodyComponent` already establishes for Box2D bodies (zero
live engine state, rebuilt each session). `scene` carries five plain fields
(`"nav_grid_cell_size"`, `"nav_jump_height"`,
`"nav_jump_distance"`, `"nav_agent_radius"`, `"nav_bounds_margin"`; the
`Topdown`/`Sideview` mode follows `"physics_plane"` since
spec/56_scene_grid removed `"nav_mode"`) that
ride along in `scene::save()`/`load()`'s existing binary serialization
automatically; `nav_bake_params_from_scene()` converts them back into a
`nav_bake_params` for `bake()`. `NavBlockingComponent`/`NavTerrainComponent`
are ordinary components on ordinary objects, so they persist through the
existing object graph the same way `RigidbodyComponent`/`TriggerComponent`
do. Baking is never automatic on scene load — a scene must be explicitly
`bake()`-d (e.g. via `NavMeshEditorWindow`'s Bake button) before
`find_path()`/`tick()` do anything.

## `NavBlockingComponent` / `NavTerrainComponent`

Both live in `src/scene/` (`nav_blocking_component.hpp/.cpp`,
`nav_terrain_component.hpp/.cpp`) as ordinary components following the
standard pattern described in [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) —
registered under `"genie"`, parent `"Component"_key`, manual `clone_ptr()`
override, zero live engine state.

**`NavBlockingComponent`** — marks the owning object as a *dynamic*
navigation obstacle (a door, an enemy, or any other runtime-changing
blocker):
- `"shape"` (`key_t`, default `"Box"_key`) — `"Box"_key`/`"Circle"_key`,
  matching `RigidbodyComponent`/`TriggerComponent`'s own convention.
- `"width"`/`"height"` (`float`, default `1.0`) — box full extents, ignored
  unless `"shape"` is `"Box"_key`.
- `"radius"` (`float`, default `0.5`) — circle radius, ignored unless
  `"shape"` is `"Circle"_key`.
- `"blocking"` (`bool`, default `true`) — whether this obstacle currently
  blocks navigation. A script flips this directly (a door sets it `false`
  on open, `true` on close) — no command/request-id indirection needed the
  way `rigidbody_component::set_linear_velocity()` needs, since unlike
  Box2D, `nav_manager` isn't a single-threaded native simulation this field
  would race with; it is simply read once per `nav_manager::tick()`.

`nav_manager` owns a per-cell reference-count overlay derived from every
currently-blocking instance of this component, never stored on the
component itself — two overlapping obstacles covering the same cell must
not have one's removal (or `"blocking"` flip to `false`) unblock a cell the
other still occupies (see `tick()` above).

**`NavTerrainComponent`** — authors a per-cell terrain-cost zone (road vs.
rough terrain) by placing a shaped object over the affected area,
rasterized by `bake()` exactly like `RigidbodyComponent`'s blocking
geometry:
- `"shape"`/`"width"`/`"height"`/`"radius"` — same fields/convention as
  `NavBlockingComponent` above.
- `"cost_multiplier"` (`float`, default `1.0`) — multiplies the traversal
  cost of every grid cell this shape covers (`<1.0` = cheaper/"road",
  `>1.0` = pricier/"rough terrain").

Authored by placing/resizing an object with this component — reusing
genie's existing object-placement/gizmo-resize editor UX wholesale instead
of a dedicated cell-painting tool (a real click-drag paint brush is a
stated follow-up if this proves too coarse in practice). **Baked, not
runtime-live**: changing `"cost_multiplier"` (or moving/resizing the
object) at runtime has no effect until the next `bake()`, since terrain
cost is authored/derived data, not a dynamic obstacle.

## Tilemaps

`bake()` also rasterizes every tilemap's solid tiles (the polygons
`tilemap_chunk_collision()` builds for physics; nav is top-down, so a ramp
blocks like a wall) as static blockers, multiplies cell costs by each
tile's `nav_cost` property, and grows the auto-derived bake bounds by the
tiles' extent. Baked like `NavTerrainComponent`: repainting at run time
needs a re-bake. `set_asset_manager()` lets the bake resolve tilesets. See
[spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 5.3.

## `NavMeshEditorWindow`

Implemented in `src/editor/nav_mesh_editor_window.hpp/.cpp` as this
subsystem's primary tooling entry point — configures bake parameters,
triggers `bake()`, and lets the user query/visualize a test path. Full
editor UI patterns and conventions (undo/redo command queue, event-dispatch
rules, `wish::form` widget wiring) are documented in
[../09_editor/DESIGN.md](../09_editor/DESIGN.md); only the navigation-specific
behavior is described here.

**Bake**: calls `nav_manager::bake()` with
`nav_bake_params_from_scene()`. The scene's `"nav_*"` fields are the only
settings (per scene, edited in the Inspector); the panel duplicates none.

**Find Path**: start/end are object references (`object_ref_field`) filled by
dragging objects from the Hierarchy; the path runs between their pivots. A
found path's waypoints go to `editor_manager::set_nav_test_path()`.

`editor_manager` carries `set_show_nav_overlay()`/`show_nav_overlay()` (the
same independent-toggle contract as `set_show_grid()` — not undo-tracked,
no event published, since the Viewport re-derives everything from it every
render frame regardless) and `set_nav_test_path()`/`nav_test_path()`. Kept
independent of `show_grid()`/`current_debug_view()` (not folded into
either) rather than becoming a new `viewport_debug_view` value, so the
reference grid and the nav mesh overlay can be shown together, e.g. to
sanity-check the nav grid's cell size against the reference grid.

`render_nav_overlay()` (`src/imgui/genie_ui_renderer.cpp`, same call-site
shape as `render_grid_overlay()`/`render_wireframe_overlay()`, right after
each render mode's own composite) tints every visible baked cell (green
walkable, amber a non-neutral terrain cost, red static-blocked, magenta
dynamically-blocked) via `nav_manager::for_each_cell_in_view()`, and draws
the last test path as a polyline.

## Testing

`genie_navigation_tests` (header-only, wired in directly like
`src/math/tests`, no bison dependency): `nav_grid`'s algorithm in
isolation — 4-way/8-way/corner-cutting neighbor correctness, nearest-
walkable snapping, cost-aware string-pulling (including the "a purely
geometric string-pull would undo cost-weighted routing" case), Sideview
walk/fall/jump edge generation (including jump-distance/-height rejection),
and flight bypassing standable-ness.

`genie_nav_manager_tests` (full-engine, like `genie_physics_tests`): bake
rasterization correctness (`Static` only, never `Dynamic`), routing around
static obstacles, terrain-cost detours, dynamic-obstacle block/unblock
timing (only after `tick()`, never immediately), overlapping-obstacle
correctness, `"nav_grid_changed"` firing only on actual change,
`agent_radius` dilation, and `nav_bake_params_from_scene()` end-to-end
(baking a Sideview scene entirely from scene fields, with a gap only
reachable via a jump edge within the scene's own configured
`jump_height`/`jump_distance`).

`test_nav_mesh_editor_window.cpp` (in `genie_editor_tests`; mirroring
`test_hierarchy_window.cpp`/`test_transform_toolbar.cpp`; built on the
shared `GenieSessionTest` fixture, `src/server/tests/genie_server_test_fixture.hpp`:
a headless `genie::server` driven by a `genie::client`): widget tree construction,
Bake using the
scene's `nav_*` fields, Find Path between dropped objects, and the overlay checkbox tracking `editor_manager`
state.

## Out of scope

- **In-flight path replanning** — `find_path()` is query-only; no
  per-agent tracking or automatic re-route on obstacle change.
- **Arbitrary-polygon collider support** — rasterization only understands
  `RigidbodyComponent`'s existing Box/Circle shapes.
- **A literal click-drag cell-cost paint brush** — terrain cost is
  authored via placed `NavTerrainComponent` objects instead.
- **Physically accurate jump arcs** — Sideview jump edges use a simplified
  straight-line reachability rule, not a Box2D-gravity-derived parabola.
- **Click-to-pick test-path points in the Viewport** — endpoints are scene
  objects instead.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — the `component` base pattern
  `NavBlockingComponent`/`NavTerrainComponent` follow.
- [../11_physics/DESIGN.md](../11_physics/DESIGN.md) — `RigidbodyComponent`
  geometry, baked into the grid by `nav_manager::bake()`.
- [../09_editor/DESIGN.md](../09_editor/DESIGN.md) — editor UI patterns/
  conventions `NavMeshEditorWindow` follows.

## Vertical-plane scenes

A volume scene played in the vertical plane bakes one `Sideview` grid per depth
row: [../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) section 3.5.

## Levels and ramps

Volume scenes played on the floor plane path across levels joined by ramps:
[../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md) section 3.5
and its "Ramps and level navigation, built ahead" section. The grid is one
navigation volume (`nav_grid::set_volume()`), not a grid per floor linked at
ramps: drops and flight cross levels anywhere, not only at ramps, and one A*
search covers them all.
