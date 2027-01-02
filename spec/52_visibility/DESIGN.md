# 52_visibility — what the player can see, for logic and effects

Builds on [../50_light_occlusion/DESIGN.md](../50_light_occlusion/DESIGN.md)
(occluders and visibility rows), [../34_post_processing/DESIGN.md](../34_post_processing/DESIGN.md)
(effect stack), [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (grids),
[../43_persistence/DESIGN.md](../43_persistence/DESIGN.md) (save
participants), [../23_scripting/DESIGN.md](../23_scripting/DESIGN.md) and
[../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md) (ground
plane). Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose / Scope

Spec 50 stops *light* at walls. It answers nothing about what the player sees:
the result lives inside the lighting shader, per light, and game code cannot
read it. This project adds **sight**:

- **Viewers** (`VisionComponent`): eyes that see along the ground until an
  occluder, a range or a field of view stops them.
- **Queries** for game logic: is this point, object or cell visible now, was
  it, when was it last seen.
- **Objects that are drawn only while seen** (survival-horror enemies).
- **Vision maps** (`VisionMapComponent`): per-cell *visible now* and
  *explored* state, saved with the game.
- A screen-space **sight buffer** for post effects, a per-slot effect
  **region** (all, visible, hidden, ...) and a built-in fog of war.

Out of scope (section 9): occlusion by sprite pixels (a canopy drawn over a
character), occluder height, GPU readback, network relevancy filtering,
drawing remembered (stale) content.

This implements the line-of-sight queries of spec 50 section 9.

## 2. Design goals

1. **Logic never depends on the renderer.** Queries are geometric, run on the
   CPU, work headless and on a host with no camera, and give the same answer
   on every backend.
2. **The picture agrees with the logic.** Both use the same occluders, the
   same `build_point_row()` and the same light test (3.3).
3. **Pay for what is used.** No sight component: no work, no new target, the
   frame is bit-identical. No occluders in play: no gathering, no rows, no
   map upload (3.9).
4. **Existing effects work on a region unchanged**, with no rebake.

## 3. Key Abstractions

### 3.1 Viewers: `VisionComponent`

A viewer is separate from a light: a player sees in daylight with no light of
their own, and a lamp across the room is not an eye. The eye is at the
object's floor point and looks along its local up (as a spot light does).

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"enabled"` | bool | true | Closed eyes see nothing. |
| `"range"` | float | 400 | Reach in world units. |
| `"fov"` | float | 360 | Field of view in degrees; 360 = all around. |
| `"near_radius"` | float | 0 | Sensed within this distance whatever the facing (occluders still apply). |
| `"softness"` | float | 0 | Soft edge of the drawn mask (spec 50 3.5). Queries are hard-edged. |
| `"occlusion_mask"` | int | 1 | Which occluders block this eye. |
| `"channel"` | int (bit mask) | 1 | Who this eye belongs to (team, player). |
| `"requires_light"` | bool | false | Also needs light at the point (3.3). |
| `"light_threshold"` | float | 0.1 | Minimum light for `requires_light`. |

A point `P` is **seen** by a viewer when it is within `"range"`, within half
the `"fov"` of the facing (or within `"near_radius"`), and no nearer than the
exit distance of the occluder row toward `P` (spec 50 3.3, plus
`render.occlusion_bias`). The interior rule of spec 50 3.1 applies, so a
wall's own face is seen. A point is **visible on channel `c`** when any
enabled viewer with a shared bit sees it. With no such viewer, nothing is
visible (logged once).

`"occlusion_mask"` reuses the occluders' `"light_mask"`: give a fence or a
window a bit that lights test and eyes do not, or the reverse. An eye is
blocked by the occluders of **its own layer**; what it looks at may be on any
layer (points are compared as world positions, ignoring parallax).

`render.occlusion_quality = "off"` only disables light occlusion; sight keeps
its rows.

### 3.2 `vision_manager`

Per session (`genie::context`), C++ plus the bison class `"__GenieVisionManager"`
(friendly name `vision`). It owns the viewer rows, the seen state of tracked
objects and the vision-map memory. Rows are cached by the same key as light
rows (pose, range, mask, edge hash), so a still scene costs a hash per viewer.

It ticks **after** scripts, animation and physics, **before** rendering:

```
input, scripts, coroutines, animation, physics
vision_manager.tick(scene)   rows -> vision maps -> tracked objects
  -> on_became_visible / on_became_hidden
late scripts
render
```

So `on_tick` reads the state of the last drawn frame, `on_late_tick` this
frame's, and `can_see()` computes from current positions on demand.

### 3.3 The light test

**Light at P** (the *illumination level*) decides `requires_light` viewers
and the `illuminated` channel. It is the sum over lights of
`luma(color) * intensity * attenuation * cone * occlusion`, ambient included.
It deliberately omits surface normals and spec 33 height shadows, which exist
only on the GPU; the sight shader uses the same reduced sum, not the lit
colour, so mask and queries agree.

### 3.4 Object visibility: `SightTargetComponent`

Queries work on any object. This opt-in component adds tracking, events and
hiding:

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"channel"` | int | 1 | Which viewers count. |
| `"hide_when_unseen"` | bool | false | Draw the object and its children only while seen. |
| `"fade_time"` | float | 0.15 | Seconds to fade in or out. |
| `"grace_time"` | float | 0.1 | Stays "visible" this long after the last sample was lost; stops flicker at edges. |
| `"visible_threshold"` | float | 0 | Fraction of the samples that must be seen; 0: any. |

**Samples.** The floor point and four points of the footprint (the object's
`OccluderComponent` footprint, else the sprite width by 8 units). The object
is visible when any sample is, or `"visible_threshold"` of them; `visibility` is the
fraction seen. Hiding is all or nothing, so with the default an enemy at the edge
of sight is drawn whole, most of it over remembered ground.

Runtime state, not serialized, read through methods: `is_visible()`,
`visibility()`, `was_seen()`, `last_seen_time()`, `last_seen_position()`. The
last is what an AI or a "ghost marker" needs.

**Hiding is drawing only.** The renderer multiplies the subtree's alpha by the
fade and skips its sprites, text, particles, shadows and click picking at 0. Its
shadow fades along (67 DESIGN D6). Cull volumes (67) multiply theirs into the
same alpha.
Physics, scripts, audio, navigation and lights keep running. The editor Scene
view never hides.

### 3.5 Vision maps: `VisionMapComponent`

Per-cell memory. On a tilemap object it uses that map's grid
and transform; on any other object it uses its own
`"cell_size"`, so games without tilemaps get fog of war too. It is one grid
for the ground, not one per tile layer: stacked floor and wall maps need one.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"cell_size"` | vec2 | (16, 16) | Used without a sibling tilemap. |
| `"channel"` | int | 1 | Which viewers reveal it. |
| `"memory_time"` | float | 30 | Seconds for `recency` to fall from 1 to 0. |
| `"explore_threshold"` | float | 0.2 | Fraction of a cell that must be seen to explore it. |
| `"persist"` | bool | true | Include in save games. |
| `"light_threshold"` | float | 0.1 | Illumination level from which `is_illuminated()` is true. |

**Cell state**, four bytes, in sparse 16 x 16 chunks like tiles:

| Channel | Name | Meaning |
|---|---|---|
| R | `visible` | Fraction of the cell seen now (centre and four inset corners). |
| G | `explored` | Ever seen this session. Only grows, unless the game resets it. |
| B | `recency` | 255 while visible, then decays over `"memory_time"`. |
| A | `illuminated` | Light level (3.3) at the cell, clamped to 0-1, seen or not. |

`visible` and `illuminated` are independent, so logic can tell a lit tile
that is out of view from a seen tile that is dark. Only cells within reach of
a viewer or a point light, or visible or lit last tick, are updated;
`is_illuminated()` computes on demand and is right everywhere.

**Lifetime.** The memory lives in `vision_manager`, keyed by scene path and
object id, not in a component field. It therefore survives leaving a level and
coming back, and `vision_manager` is a `save_participant` (spec 43 6.5), so it
is in save games. `reset_globals()`, a new editor Play and `clear()` erase it.

**As tile properties.** `tilemap_component.tile_property(x, y, name)` answers
the runtime names `visible`, `explored` and `illuminated` (bools) from the
sibling vision map, so logic that reads tile properties needs nothing new. They are
reserved in the tileset property schema and are per cell, not per tile id.
Empty cells answer too.

### 3.6 The sight buffer

A screen-sized `RGBA8` target, written as a third output of the lighting pass
(which already reconstructs each pixel's ground position, upright sprites
included). Allocated only when the post plan or a debug view needs it. Viewer
rows are appended to the occlusion map after the 16 light rows; up to 4
viewers matching the camera's `"sight_mask"` (new int field, default 1) feed
the picture, nearest the camera first.

| Channel | Name | Meaning | Source |
|---|---|---|---|
| R | `visible` | 0-1, soft edged. Max over viewers. | rows, per pixel |
| G | `explored` | 0-1, bilinear between cells. | vision map |
| B | `recency` | 1 = visible now, fading afterwards. | vision map |
| A | `illuminated` | Light level (3.3), 0-1. | lights, per pixel |

`G` and `B` are at least `R`. Without a vision map, `G = B = R`; `A` needs no
map.

The map values reach the shader as a small **ground window texture**: the CPU
resamples the vision map over the view's ground bounds on a world-aligned
grid (spacing half a cell, at most 512 x 512), so the shader needs no
grid math. It is uploaded only when the map or the window's
origin changes. A viewer's edges are gathered only when its row is out of date,
as a light's (spec/50 section 3.6).

Overlay (HUD) layers are never part of it.

### 3.7 Effect regions

Each camera effect slot (spec 34 3.2) gains:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `"region"` | enum | `All` | `All`, `Visible` (R), `Hidden` (1 - R), `Remembered` (G (1 - R)), `Unexplored` (1 - G). |

For a region other than `All`, the chain adds one built-in pass after the
slot: `mix(slot input, slot output, region)`. No effect, prelude or bake
changes. "Gray and blur what I cannot see" is two slots with `region =
Hidden`.

An effect with a spatial kernel still *reads* across the boundary, so a
`Hidden` blur picks up some visible colour along the edge. That is acceptable;
effects that must not can read the `sight` input themselves.

### 3.8 The `sight` input and built-in effects

`sight` is a new pass input (spec 34 3.3), with helpers `genie_visible(uv)`,
`genie_explored(uv)`, `genie_recency(uv)` and `genie_illumination(uv)`, emitted only
when bound.

New library effects:

- `fog_of_war` (Scene stage): unexplored pixels become `"fog_color"`;
  remembered pixels are desaturated, blurred and dimmed (`"saturation"`,
  `"blur"`, `"dim"`), more so as `recency` falls (`"age_amount"`); visible
  pixels pass through. `"memory_light"` blends the remembered picture from the
  lit one (0, default) to the albedo (1): where the only light is carried or
  out of reach, the lit one is black and there would be nothing to remember. The
  albedo is G-buffer 0, so binding it costs nothing.
- `desaturate`: plain grayscale by `"amount"`, for use with a region.

Fog of war shows the *live* scene in remembered areas. Things the player must
not track there need `"hide_when_unseen"`.

### 3.9 Fast path without occluders

`layer_has_occluders()` is a cheap test: an enabled `OccluderComponent`, or a
tilemap with `"occlusion"` on whose tileset has occluder tiles (cached per
tileset revision). When it is false, or a gather returns no edges, the eye or
light gets **no row**: nothing is gathered, built, hashed or uploaded, the
query is a range and cone test, and the shader skips the map lookup. This
applies to light occlusion (spec 50) as well as sight.

## 4. Channels: what else is worth carrying

The occlusion map of spec 50 has **no free channel** (`rg` = enter, `ba` =
exit, 16 bits each), and neither do the G-buffers or the aux targets. The free
channels are those of the two new buffers, assigned above. Choices:

| Attribute | Verdict |
|---|---|
| Recency (time since seen) | **Taken** (B): fading memory, stale minimaps, "they were here". |
| Illumination | **Taken** (A): games treat a *lit* tile and a *seen* tile differently (safe light, light-shy enemies, stealth). The `light` input has screen colour only, and the vision map had nothing. |
| Game mark (blood, gas, scent) | Rejected for now: a second vision map or the game's own data covers it. |
| Proximity to the viewer | Rejected: an effect can derive it from `pp_lights`-style viewer data later if needed; it has no per-cell meaning. |
| Behind a wall versus out of range or view | Not stored: queries report it (`why()`), and the effects above need only one "hidden" look. Candidate if a game wants a different one. |
| Room or zone id | Rejected: an id cannot be filtered bilinearly, and belongs to spec 48's rooms. |
| Noise or heat level | Game data; not an engine channel. |

## 5. Public API Contract

### 5.1 `vision_manager` (RMI, MCP, scripts)

| Method | Result |
|---|---|
| `can_see(x, y, channel=1)` | bool, computed now. |
| `why(x, y, channel=1)` | `"visible"`, `"out_of_range"`, `"out_of_view"`, `"blocked"` or `"dark"`: the closest any viewer came. |
| `visibility_of(object, channel=1)` | Fraction of the samples seen, computed now. |
| `line_of_sight(x0, y0, x1, y1, mask=1, level=0)` | True when no occluder edge on that level crosses the segment. No viewer needed (AI vision, gunfire). Occluders containing either end are ignored. |
| `light_level(x, y)` | The illumination level (3.3), computed now. |
| `reveal(map, cells)`, `clear(map=None)` | Write the memory (cells are flat `[x0, y0, ...]`). |

`VisionMapComponent`: `is_visible(x, y)`, `is_explored(x, y)`,
`is_illuminated(x, y)`, `cell_state(x, y) -> [visible, explored, recency,
illuminated]`, `visible_cells()`, `illuminated_cells()`, `explored_count()`,
`reveal(cells)`, `clear()`. Cell coordinates match `tilemap_component.world_to_cell()`.

`SightTargetComponent`: `is_visible()`, `visibility()`, `was_seen()`,
`last_seen_time()`, `last_seen_position()`.

### 5.2 Scripts

```python
class Stalker(Behaviour):
    def on_became_visible(self):
        self.object.audio.play()

    def on_tick(self, dt):
        if not self.object.sight_target.is_visible():
            self.creep(dt)  # moves only while nobody looks
```

`genie.vision` exposes 5.1. `on_became_visible` / `on_became_hidden` are sent
to the scripts of an object with a `SightTargetComponent`, after `grace_time`.

### 5.3 Rendering and config

| Surface | Change |
|---|---|
| Lighting shader (both backends) | Viewer uniforms, ground window sampler, third output. |
| `post_chain` | `sight` input, `needs_sight`, region blend pass. |
| `camera_component` | `"sight_mask"`; slot `"region"`; `set_effect_region(index, region)`. |
| `viewport_debug_view` | `sight`: red = visible, green = explored, blue = illuminated. |
| Config | `vision.max_viewers` (16, CPU), `vision.map_update_hz` (30). |

### 5.4 Editor

Scene view gizmo for range, field of view and near radius; a preview of the
selected viewer's visible area; Create > Gameplay > Viewer; component
sections in the Inspector; effect slot **Region** dropdown; a "Reset
exploration" button in the Vision Map Component section (it clears the
session's cells, so it has no undo entry).

## 6. Design decisions

- **CPU geometry, not GPU readback.** Readback is a frame or more late, needs a
  camera, differs between backends and cannot run on a headless host. A query
  against a built row is a lookup, so point queries ("pixel level") are cheap.
  What it cannot see is art drawn over other art; that is out of scope.
- **A viewer component, not "lights that reveal".** Sight and light are
  different questions; `requires_light` combines them when a game wants it.
- **Memory owned by the manager.** Exploration is play-session data: it must
  not be edited into scene files, and must survive a scene reload. A component
  only holds a pointer to its cells, so its methods need no session lookup.
- **Regions as an engine blend**, not a shader parameter: every effect gets
  them, including project effects already baked.
- **One vision map per ground**, not per tile layer: duplicated state would
  disagree.

## 7. Constraints and invariants

- No `VisionComponent`, `VisionMapComponent` or `SightTargetComponent` and no
  slot using a region or `sight`: identical passes and pixels as before.
- Queries and the sight buffer agree within one angular sample at hard edges
  (`softness` 0).
- Sight never changes lighting, physics or navigation.
- Networking: each peer computes sight from its replicated world; hiding is
  cosmetic, so it does not stop a modified client from seeing enemies.
- `recency` advances with scaled game time; a paused game forgets nothing.

## 8. Testing strategy

- **Pure** (`src/vision/tests`): range, cone and near radius; behind and beside
  a wall; wall face seen; mask mismatch; `line_of_sight`; cell updates; recency decay; explored never shrinks.
- **Manager and component:** channels; no viewer; grace time and one event per
  change; `requires_light` in a dark and a lit spot; memory across scene
  reload, save and load; `clear()`.
- **Recording renderer:** no new targets without sight users; one upload for a
  still scene; region adds exactly one pass.
- **Screenshots** (both backends): hidden enemy absent and visible enemy
  drawn; `desaturate` with `Hidden` grays only behind the wall; fog of war's
  three states; the same under `perspective = 0.3`; a sample grid where
  `can_see()` matches the buffer's R.

## 9. Future work

- Occluder height, so eyes look over low cover. Whole levels are done: an eye
  is blocked by the occluders of the level it stands on
  ([../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md) section 3.6).
- Per-sprite cover (canopy, tall grass) reducing visibility.
- Remembered content drawn as it was last seen (ghost sprites, stale doors).
- Server-side relevancy (spec 39): do not replicate what a player cannot see.
- A second sight target if effects need behind-wall or proximity channels.
