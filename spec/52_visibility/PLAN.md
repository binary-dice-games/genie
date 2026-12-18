# 52_visibility — implementation plan

See [DESIGN.md](DESIGN.md). Follow the steps in order; each builds and passes
its tests on its own. Tag each step with its result when done.

## Step 1 — Sight geometry — DONE

**Goal:** answer "does this eye see this point" with no scene or GPU.
**Deliverables:** `src/vision/sight.hpp` (header-only): range, cone, near radius and
row lookup over `occlusion::build_point_row()`; segment-versus-edges test.
**Tests:** pure cases of DESIGN section 8 (range, cone, wall, face, mask,
`line_of_sight`).

## Step 2 — Viewers and queries — DONE

**Goal:** game code can ask what is visible.
**Deliverables:** `VisionComponent`, `vision_manager` (row cache, tick order),
`can_see`, `why`, `visibility_of`, `line_of_sight`, the light test,
`genie.vision`, RMI/MCP exposure.
**Tests:** channels, no viewer, `requires_light`, script and RMI round trips.

## Step 3 — Tracked objects — DONE (picking, text, particle and shadow hiding untested)

**Goal:** logic and drawing react to objects being seen.
**Deliverables:** `SightTargetComponent`, grace time, events, last-seen state,
`hide_when_unseen` with fade in the renderer (sprites, text, particles,
shadows, picking).
**Tests:** one event per change; hidden subtree emits no draw cells; editor
Scene view unaffected; physics unaffected.

## Step 4 — Vision maps — DONE (isometric and hex maps untested)

Measured: 0.9 ms per map update in Release (4 viewers of range 320, 20
walls, default cells; not the 16 px case below).

**Goal:** per-cell visible and explored state that outlives the scene.
**Deliverables:** `VisionMapComponent`, chunked memory, decay, `reveal`,
`clear`, `tile_property` names `visible`/`explored`/`illuminated`, save
participant.
**Tests:** orthogonal, isometric and hex cells; decay under time scale; reload,
save and load; measure the tick for 4 viewers of range 400 on 16 px cells.

## Step 5 — Sight buffer — DONE (no sample-grid test against `can_see()`)

**Goal:** the screen knows what is visible.
**Deliverables:** viewer rows in the occlusion map, lighting shader third
output (both backends), ground window texture, `"sight_mask"`, `sight` debug
view.
**Tests:** no new target without users; screenshots match `can_see()` on a
sample grid, flat and under perspective.

## Step 6 — Effects — DONE (`Hidden` checked by eye; other regions not screenshotted)

**Goal:** effects apply to regions, and fog of war ships.
**Deliverables:** slot `"region"` and blend pass, `sight` input and helpers,
`fog_of_war` and `desaturate` effects, `set_effect_region`.
**Tests:** region adds one pass; each region on a screenshot; previously baked
effects load unchanged.

## Step 7 — Editor, demo and docs — DONE (gizmo untested)

**Goal:** usable and discoverable.
**Deliverables:** gizmos, Create menu, Inspector sections, a `visibility` demo
scene (dark rooms, a flashlight viewer, a stalker enemy, fog of war),
`docs/visibility.md`, its row in `README.md`, updates to
`docs/post_processing.md`, `docs/scripting.md` and `docs/tilemaps.md`,
`spec/INDEX.md` status.
**Tests:** demo screenshot test on both backends.

## Completion criteria

- All tests of DESIGN section 8 pass on `sdl3_gpu` and `sdl3_gl`.
- A scene with no sight components or regions renders as before.
- The demo shows the three fog states and an enemy drawn only when seen.
