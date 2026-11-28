# 14_animation — texture-atlas sprite animation playback (`src/animation`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## Motivation & scope

The texture-atlas toolchain (`spec/13_asset_toolchains/DESIGN.md`) records a
`<base>_<channel>[_<anim>_<frame>]` naming convention and per-image
`"anim"`/`"frame"` metadata in the `.atlas` manifest. `animated_mesh_component`
plus `animation_manager` is what actually plays one of those animations back:
selects an atlas image's animation, steps through its frames at an authored
rate (looping or for a fixed number of iterations), and notifies both the
owning object and `event_manager` when playback starts and ends.

## Atlas animation queries

`atlas_asset` (`spec/03_assets/DESIGN.md`) exposes two read-only queries built on
top of each `atlas_image_entry`'s `anim`/`frame` fields:
`animation_names(base_name)` (every distinct animation suffix found for a base
image, e.g. `{"attack", "walk"}`) and `animation_frame_names(base_name,
animation_name)` (that animation's frames, sorted by frame number ascending).
These are the exact sequence `animation_manager` plays back and the Inspector's
dropdown lists (`spec/09_editor/DESIGN.md`) — this directory does not re-derive
the naming convention, only consumes it.

## `animated_mesh_component`

`animated_mesh_component` (`src/scene/animated_mesh_component.hpp/.cpp`)
follows the standard `component` pattern (`spec/04_scene_graph/DESIGN.md`): it attaches
alongside a plain `mesh_component`, which still supplies the quad/grid
geometry (`"grid_cols"`/`"grid_rows"`/`"width"`/`"height"`), the same way
`material_component` does. It is otherwise self-contained:

- `"image"` (`std::string`) — a `"<atlas path>#<base name>"` reference
  (`atlas_asset.hpp`'s `split_atlas_reference()`), e.g.
  `"textures/demo.atlas#enemy"`.
- `"animation"` (`std::string`) — the selected animation's name (e.g.
  `"attack"`), a subset of `animation_names(base_name())`. Empty means
  nothing plays. Changing it restarts playback from frame 0 and re-fires the
  start notification.
- `"frame_rate"` (`float`, default `5.0`) — playback speed in frames per
  second; values `<= 0` fall back to the default.
- `"loop"` (`bool`, default `true`) — `true` repeats indefinitely; `false`
  plays `"iterations"` times, then holds the last frame and fires the end
  notification.
- `"iterations"` (`int32_t`, default `1`) — full play-throughs before
  stopping when not looping; ignored while looping.
- `"playing"` (`bool`, default `true`) — pauses on the current frame when
  `false`.
- `color4 color` (a single vector field, default `{1, 1, 1, 1}`) — tint
  applied over the current frame's texture, mirroring `material_asset`'s
  own tint field (`spec/03_assets/DESIGN.md`).
- `"emissive"` (`float`, 0..1, default 0) — 0 lit, 1 drawn at full albedo
  regardless of lighting (flames, glowing creatures), mirroring
  `material_asset`'s own field.

It resolves its own `atlas_asset` (`resolved_atlas()`, mirroring
`material_asset::resolved_atlas()`) rather than going through a shared,
name-cached `material_asset`: per-object animation playback state can't be a
property of an `asset_manager`-cached asset that two unrelated objects might
legitimately share.

## `animation_manager`

Following `physics_manager`/`trigger_component`'s "component holds zero live
engine state" convention, `animated_mesh_component` stores no current frame
index or elapsed time. `animation_manager` (`animation_manager.hpp/.cpp`, a
per-session singleton registered `"__GenieAnimationManager"`, reachable as
`genie::context::animation_manager`) owns that live state instead, in a flat
id-keyed map — object ids are session-global (not scoped to one scene), so
there is no per-scene bucketing to do the way `physics_manager`'s
`world_state` map needs.

`tick(scene&)` walks every `AnimatedMeshComponent` in the scene once per
`Viewport` render (`sc.for_each_layer_ordered()`, skipping invisible layers)
and, for each tracked object:

- Detects an `"animation"` field change (or a freshly-tracked object) and
  restarts from frame 0, firing the start notification.
- If `"playing"` and not finished, advances an elapsed-time accumulator by
  wall-clock dt (clamped to `kMaxDtSeconds = 0.25s` so a debugger pause or
  slow frame doesn't fast-forward playback) and steps the frame index by
  however many `1 / "frame_rate"` periods elapsed, wrapping when looping or
  counting towards `"iterations"` when not.
- A non-looping animation that completes its iterations holds its last frame
  (`finished`) and stops advancing until `"animation"` changes again, firing
  the end notification exactly once.
- Anything tracked from a previous tick that this tick's walk didn't revisit
  (object removed from the scene, or its component detached) is evicted —
  the same self-healing eviction `audio_manager::tick()` uses.

`debug_step(scene&, float dt_seconds)` bypasses the wall-clock accumulator for
deterministic tests, mirroring `physics_manager::debug_step()`. A handful of
`debug_*` accessors (current frame index, iterations completed, finished
flag) exist purely as test introspection hooks.

**Notifications.** On both a (re)start and a non-looping finish,
`animation_manager` calls `on_animation_start`/`on_animation_end` directly on
the owning object (`params["animation"]`, plain `bison::dynamic::call()` — an
object "registers" purely by having a method of that name reachable through
`findMethod()`) *and* publishes `"animation_start"`/`"animation_end"` through
`event_manager` (`source_id` = the object's id, same `params["animation"]`),
mirroring `trigger_component`'s `on_enter`/`on_exit` +
`"trigger_enter"`/`"trigger_exit"` dual-notification shape exactly. See
`spec/08_events/DESIGN.md` for the generic pub/sub mechanism.

**Tick ordering.** `animation_manager::tick()` is called once per loaded
scene per frame by `update_session()` (`src/imgui/genie_ui_renderer.cpp`),
*before* any `Viewport` draws that frame: the current frame
(`current_frame_image_name()`) is read back the very same frame it's
computed, so it must already be current by the time
`render_viewport_forward()`/`render_viewport_deferred()`'s quad-drawing walk
runs, not one frame later. `current_frame_image_name()` is also exposed as a
bison method (spec/18_architecture_migration/PLAN.md step 7's public-API-surface audit).

## Editor integration

The Inspector special-cases `animated_mesh_component::"animation"`: instead
of the plain `InputText` every other `std::string` field gets, it renders a
`Combo` populated from `resolved_atlas()->animation_names(base_name())`. A
`Combo`'s `"changed"` event payload shape (`{value: index, text: string}`)
doesn't match what `on_field_changed()` expects, so it's routed through a
dedicated `animation_combo_widgets_`/`on_animation_combo_changed()` pair
instead — see `spec/09_editor/DESIGN.md` for the full mechanism.

## Rendering integration & scope

Both render paths' per-cell texture resolution check for an
`AnimatedMeshComponent` (after any higher-precedence image-producing
component — see each render-order note in `spec/07_rendering/DESIGN.md`) before
falling back to the `MaterialComponent` path: if present, the quad's albedo
texture/UV comes from `resolve_animated_mesh_image()` (mirrors
`resolve_material_image()`'s shape — resolves the component's own atlas,
looks up `animation_manager::current_frame_image_name()`'s frame by name)
instead, and forward-path tint comes from the component's own
`"color"` field. Click-to-select picking gets the identical
resolution-order change, so picking always samples whatever frame is
actually on screen.

An animated mesh has **no material/shader-system integration**: the deferred
path's per-cell shader resolution only ever runs when a `MaterialComponent`
resolved the quad's image — an `AnimatedMeshComponent` always renders through
the fixed 3-texture geometry pipeline, with placeholder flat-normal/zero-depth
channels (an atlas image has no per-frame normal/depth channel of its own).
This also means, like every other non-materialed object, an animated mesh's
tint isn't applied in the deferred path's fixed pipeline — only the forward
path's per-vertex tint uses it.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — the `component` base pattern and
  scene-graph core `animated_mesh_component` attaches into.
- [../03_assets/DESIGN.md](../03_assets/DESIGN.md) — `atlas_asset` data model and
  page/channel resolution.
- [../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md) — the atlas naming
  convention and manifest generation this subsystem consumes.
- [../08_events/DESIGN.md](../08_events/DESIGN.md) — the generic `event_manager`
  pub/sub mechanism used for `"animation_start"`/`"animation_end"`.
