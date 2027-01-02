# 34_post_processing — camera post-processing stack

## 1. Purpose / Scope

Replace the camera's tint-only post-process (`"gamma"`, `"exposure"`,
`"color_filter"` folded into the composite's `ImageWithBg()` tint,
spec/07_rendering/DESIGN.md "Composite, debug views, post-process and frame
events") with a full post-processing stack:

- **Post effects are assets** (`post_effect_asset`, `.postfx`): one or more
  full-screen fragment passes, declared parameters with defaults, extra
  textures (LUTs, noise, bezels), and the frame inputs they need.
- **A camera holds an ordered list of effect slots.** Each slot names an
  effect, has an enabled flag and a blend weight, and can override that
  effect's parameters and textures. The Game view (and `GameShell`) runs the
  active camera's stack every frame.
- **Effects see the whole frame.** They get the lit scene, the G-buffer
  (albedo, normals, emissive, coverage), optional motion vectors, a
  per-pixel distance from the camera, user mask channels, earlier frames
  (history), their own previous output (feedback), lights, camera, time and
  pointer state.
- **HDR, tone mapping and internal resolution** on the camera, so bloom has
  values above 1 to work with and retro effects can render at a fixed low
  resolution.
- **A built-in effect library** (section 9) shipped with the engine, plus a
  `postfx` toolchain so projects author their own.
- **Text joins the scene.** `text_component`s stop being an ImGui overlay
  drawn after the composite: their glyphs are drawn in the geometry pass at
  their object's place in the layer order and sort order, with a font
  shader over a genie-owned glyph atlas (section 3.8). Everything in the
  frame goes through the same chain, unless it is on a screen-space layer
  flagged to draw after post-processing.
- **HUD layers can opt out.** A `"screen_space"` layer with
  `"after_post_processing"` set is drawn, lit, over the finished chain
  output, so a HUD stays crisp over a bloomed, blurred or CRT-curved world
  (section 3.9).

Not in scope: post-processing the editor's own wish widgets (they are not
part of the game frame); volumes that
blend effects by camera position (section 11); post-processing in the editor
Scene view beyond an opt-in preview (section 5.6); sprite
shaders on `sdl3_gl` (unchanged; section 6.3 makes it possible later).

Source directories this project owns or changes:

| Path | Change |
|---|---|
| `src/assets/post_effect_asset.*` | New: `"PostEffectAsset"`, `"PostPassDesc"`, `"PostTextureDesc"`. |
| `src/assets/shader_asset.*` | `shader_param_desc` gains optional editor metadata (section 5.2). |
| `src/scene/camera_component.*` | Effect slots, HDR, tonemapper, internal resolution, distance range, methods. |
| `src/scene/layer.*` | `"after_post_processing"` flag (screen-space layers). |
| `src/scene/sprite_component.*`, `src/particle/particle_emitter_component.*` | `"post_mask"` field. |
| `src/render/post_chain.*` | New: the pure chain planner and the per-viewport post state (targets, history, pipelines). |
| `src/render/post_shader_prelude.*` | New: the generated shader prelude (both dialects). |
| `src/render/deferred_renderer.hpp`, `sdl3_gpu_renderer.*`, `sdl3_gl_renderer.*` | Persistent targets, target formats, per-sampler filter/wrap. |
| `src/imgui/genie_ui_renderer.cpp`, `src/imgui/shaders/aux.*.glsl`, `src/render/gl_gbuffer_shaders.hpp` | Aux pass, post chain, composite. |
| `src/toolchains/postfx_toolchain.*` | New `"postfx"` toolchain. |
| `src/scene/text_component.*`, `src/scene/sort_order.*` | Text fields (lit, outline, shadow); `kTextCell` sort entry. |
| `src/assets/font_asset.*`, `src/render/glyph_atlas.*`, `src/render/text_layout.*` | New: glyph atlas (SDF or bitmap) and text layout; `font_asset` drops its `ImFont*`. |
| `src/imgui/shaders/geometry.frag.glsl` | Text branch with geometry-pass outputs (section 3.8). `render_text_overlay()` is removed. |
| `projects/demo/assets/postfx/` | New: built-in effect library (sources; baked at build time). |
| `src/editor/` | Inspector effect-slot editor, library picker, Scene-view preview toggle, solo-slot debug view. |
| `src/mcp/tools_postfx.cpp` | New: list effects, describe one. |
| `docs/post_processing.md` | New: authoring guide. |

## 2. Design Goals

1. **One implementation, both backends.** Every effect, built-in or
   project-authored, runs identically on `sdl3_gpu`, `sdl3_gl` and the
   browser's GLES 3.0 profile (spec/01_core_architecture/DESIGN.md "One
   render path"). No effect is SPIR-V-only.
2. **Effects are data.** Adding an effect, a preset or a parameter is an
   asset change; no engine code knows any effect by name. The engine only
   knows frame inputs.
3. **Pay for what is used.** A camera with no effect slots, `hdr` off and no
   internal resolution renders exactly as today (same passes, same pixels).
   Optional frame inputs (motion vectors, distance, masks, history, lights)
   cost nothing unless an enabled effect declares them.
4. **Everything public is a bison field or method.** Slots, overrides and
   camera settings are fields; editing operations are methods reachable by
   RMI, scripts and MCP.
5. **A broken effect never breaks the frame.** A missing asset, a failed
   pipeline or an unsupported input makes that slot a pass-through, logged
   once.

## 3. Key Abstractions

### 3.1 `post_effect_asset` (`"PostEffectAsset"`, parent `"Asset"`)

A self-contained effect: its passes, its parameter and texture declarations,
and their default values. Loaded from the binary `<name>.postfx` manifest the
`postfx` toolchain writes (section 5.3). Fields:

| Key | Type | Meaning |
|---|---|---|
| `"display_name"`, `"description"`, `"category"` | `string` | Library picker / Inspector text. |
| `"stage"` | `int32_t` enum `Scene` / `Final` | Where the effect runs (section 3.4). |
| `"passes"` | array of `"PostPassDesc"` | In order; the last pass's output is the effect's output. |
| `"params"` | array of `"ShaderParamDesc"` | Uniform parameters shared by all passes, in block order. |
| `"textures"` | array of `"PostTextureDesc"` | Extra textures with default asset paths. |
| `"history"` | `int32_t` 0-4 | Earlier final frames the effect samples. |
| `"feedback"` | `bool` | The effect samples its own previous output. |
| `"base"` | `string` | Preset only: path of the effect this one derives from. |
| `"param_values"`, `"texture_values"` | nested `dynamic` | Preset only: overridden defaults. |

`"PostPassDesc"`: `"name"`, `"scale"` (`float`, output size relative to the
effect's input, e.g. 0.5 for a bloom downsample), `"viewport_scale"`
(`bool`), `"format"` (`Auto` / `LDR` / `HDR`; `Auto` = the stage's format),
`"inputs"` (the samplers in binding order, section 3.3, comma-joined since
bison has no string-vector field), and the loaded fragment code
(C++ members, not fields: `fragment_spv` and `fragment_glsl`, like
`shader_asset`'s `fragment_spv`).

`"PostTextureDesc"`: `"name"`, `"default"` (asset path), `"filter"`
(`Linear`/`Nearest`), `"wrap"` (`Clamp`/`Repeat`).

**Presets.** A `.postfx` with `"base"` has no passes of its own: it inherits
the base effect's passes and declarations and replaces default values
(`"crt_amber"` = `"crt"` with an amber phosphor colour). One level of `base`
only. `resolved()` returns the effective declaration (base passes, preset
defaults); the editor and the renderer only ever read that.

Invariants: every name in a pass's `"inputs"` is a known frame input
(section 3.3), a declared texture, or `pass:<name>` of an *earlier* pass;
parameter and texture names are unique; at most 8 passes and 16 samplers per
pass. Violations fail `load_contents()` with a logged reason.

### 3.2 Camera effect slots

`camera_component::"post_effects"` follows `script_component::"slots"`
(spec/23_scripting/DESIGN.md section 6.2): a `dynamic_ptr` whose consecutive
non-null children `"0"`, `"1"`, ... are slots. A slot holds:

| Key | Type | Meaning |
|---|---|---|
| `"effect"` | `string` | Effect asset path: the baked manifest (`postfx/crt.postfx`, or a built-in `postfx/crt.postfx`). |
| `"enabled"` | `bool` | Disabled slots are skipped and allocate nothing. |
| `"weight"` | `float` 0-1 | Output = `mix(input, effect output, weight)`, applied by the engine. |
| `"params"` | nested `dynamic` | Overrides: a key present here replaces the effect's value. |
| `"textures"` | nested `dynamic` | Texture overrides by slot name (asset paths). |

A slot's effective parameter value is: slot override, else preset default,
else base default. Removing an override replaces `"params"` wholesale (bison
has no named-field erase), the way `script_component::clone_slots()` edits
work, so one edit is one undo step.

### 3.3 Frame inputs

A pass names the samplers it reads in `"inputs"`. The engine binds them in
that order and the prelude (section 5.4) declares them under these names.

| Input | Content | Cost when used |
|---|---|---|
| `source` | The previous slot's output (the first slot: the scene). | none |
| `scene` | The scene as it entered the chain (lit, background applied). | none |
| `albedo` | G-buffer target 0 (coverage-weighted; decode helpers). | none |
| `normal` | G-buffer target 1: normal xy, emissive, coverage. | none |
| `light` | Illumination only (lighting pass's second output: `lit` before albedo). | 1 extra lighting target |
| `motion` | Aux target 0: RG screen velocity, B distance, A coverage (section 3.5). | aux pass + previous-position tracking |
| `depth` | The same aux target 0, for effects that only read distance; velocity reads 0 unless another slot needs `motion`. (Not `distance`: GLSL ES 3.00 rejects a sampler named after the built-in `distance()`.) | aux pass |
| `mask` | Aux target 1: RGB user mask channels, A coverage. | aux pass |
| `history0`..`history3` | The camera's final chain output 1-4 frames ago. | ring of persistent targets |
| `feedback` | This slot's own output from the previous frame. | 1 persistent target per slot |
| `pass:<name>` | An earlier pass of the same effect. | its target |
| `<texture name>` | A declared texture (`"textures"`), overridable per slot. | none |

Uniform values every pass receives (std140 block, fixed layout, section 5.4):
output/source/scene/viewport sizes and texel sizes; game time, real time,
delta time, frame index, a per-frame random seed; camera position, zoom,
orthographic size and their previous-frame values; pointer position in
output UV, buttons, inside flag; slot weight; history-valid flag; whether
the chain is HDR; the distance range; up to 16 lights projected to output UV
(position, radius, colour times intensity, type). Then the effect's own
`"params"`.

### 3.4 Stages, HDR, tone mapping and the resolve

The chain has two stages separated by the built-in **resolve** pass:

```
scene (lit over background) -> Scene-stage slots -> resolve -> Final-stage slots -> composite
```

- **Scene stage**: linear colour, HDR when the camera's `"hdr"` is on
  (`RGBA16F`). Physical-ish effects belong here: bloom, depth of field,
  motion blur, fog, distortion, god rays, outlines.
- **Resolve**: exposure, tonemapper (`None` / `Reinhard` / `ACES` / `AgX`),
  then the existing `"color_filter"` and `"gamma"` with today's math (a
  multiply, spec/07 "Composite..."), clamped to `RGBA8`.
- **Final stage**: display-referred `RGBA8`. Stylization belongs here:
  colour grading LUTs, CRT, VHS, dithering, palettes, vignette, grain,
  transitions.

Slots run in slot order within their stage: the planner stable-partitions
the slot list by stage, so a Final effect listed before a Scene effect still
runs after it (the Inspector shows the two groups; section 5.6).

When the chain runs at all (section 4, step 4), `"gamma"`/`"exposure"`/
`"color_filter"` move from the composite tint into the resolve and the
composite tint is white. With no chain, today's tint path is unchanged
(goal 3).

**HDR availability.** `RGBA16F` colour targets exist on SDL_GPU and GL 3.3;
GLES 3.0 needs `EXT_color_buffer_float` (WebGL2: `EXT_color_buffer_float`).
Without it the chain falls back to `RGBA8` for the Scene stage, logged once,
and `"pp_hdr"` reads 0 so effects can adapt (bloom thresholds below 1).

### 3.5 The aux pass (motion and mask targets)

When an enabled slot needs `motion`, `depth` or `mask`, the renderer re-submits the
geometry pass's draw runs (spec/07 "Draw-call batching") into a second
two-target pass with a built-in aux pipeline:

| Target | R | G | B | A |
|---|---|---|---|---|
| 0 `motion` | velocity.x | velocity.y | distance | coverage |
| 1 `mask` | mask.r | mask.g | mask.b | coverage |

- Coverage is the albedo texel's alpha times the tint alpha, blended
  "over" like the G-buffer, so edges match it.
- **Velocity** is current minus previous screen position in pixels per
  frame, encoded `0.5 + v / 128` (±64 px, 0.5 px steps). Previous positions
  come from the chain state's map of each object's last world transform
  (keyed by object id) and last frame's camera view; particles and tiles get the
  camera's motion only; an object seen for the first time has zero
  velocity. The previous camera view is
  part of it, so camera motion produces velocity on static geometry.
- **Distance** is the layer's `"camera_distance"` (spec/25_camera_parallax)
  mapped linearly from the camera's `"distance_range"` to [0, 1].
- **Mask** is the object's `sprite_component`'s (or
  `particle_emitter_component`'s) `"post_mask"` (`color3`, default black). Gameplay marks objects for effects: outline
  the player in red channel, distort fire sprites in green.

### 3.6 History and feedback

Per `(Viewport, camera)` the renderer keeps a ring of up to 4 persistent
targets holding the chain's final output (the max `"history"` of enabled
slots); each frame writes the next ring entry and `historyN` binds the entry
N+1 frames back. A slot with `"feedback"` gets a pair of persistent targets
it ping-pongs. All are invalidated (and `pp_history_valid` reads 0 for one
frame, with the history bound to the current scene) when: the viewport
resizes, the active camera changes, the scene loads, the slot list changes
shape, or `camera_component::reset_history()` is called (a cut).

### 3.7 Internal resolution

`camera_component::"internal_resolution"` (`vec2`, `(0, 0)` = the Viewport's
size) renders geometry, lighting and the Scene stage at a fixed size; the
resolve and Final stage also run at that size, and the composite upscales
with `"upscale_filter"` (`Nearest`/`Linear`). Combined with `"pixel_snap"`,
pixel art keeps whole texels at the internal size. `pp_viewport_size` lets
Final effects (CRT) draw per-screen-pixel detail when the composite is
larger: they can opt into running at viewport size with the pass `"scale"`
semantics `"viewport"` (section 5.3).

`render.max_resolution` uses the same path for a camera without an internal
resolution: it limits the shorter side of a game view (phones have
far more pixels than their GPUs can light), keeps the view's shape and frame,
and scales up with `Linear`.

### 3.8 Text in the frame

`text_component` glyphs become geometry: they are drawn into the G-buffer
in painter's order like sprites, so a sprite in front of a label covers it,
a label on a HUD panel sits on it, and the chain sees both.

- **Sort position.** Each visible text component adds one
  `{object, kTextCell}` cell (`kTextCell = 0xFFFE`) to its layer's cells
  before `sort_cells()`, the way particle emitters add `kEmitterCell`
  (spec/19_particles, spec/27_sprite_sorting section 4). It sorts with its
  object's sort point, right after that object's own mesh cells, so a label
  on a sprite draws over it. Text cells are culled by the text box against
  the layer view (no quad-tree entry, as today).
- **Glyph atlas** (`glyph_atlas`, one per `(font_asset, mode)` per
  renderer). Glyphs are rasterized on the render thread with
  `stb_truetype` (already in-tree: `sketch_raster.cpp`, `thumbnail.cpp`)
  on first use and packed into a 1024x1024 `RGBA8` page held as a
  `create_dynamic_texture()` texture (spec/16_video's extension), new
  pages added when full. Two modes from `font_asset::"rendering"`:
  - `Sdf` (default): signed-distance glyphs rasterized once at 48 px with an
    8 px spread (`stbtt_GetCodepointSDF`), sharp at any camera zoom, and
    outline/shadow are cheap.
  - `Bitmap`: coverage glyphs rasterized at the exact on-screen pixel size
    (quantized to whole pixels), sampled `Nearest`; for pixel-art fonts,
    which SDF would blur.
- **Layout** (`text_layout`, pure, CPU): UTF-8 decoding, advances and
  kerning from `stb_truetype`, `'\n'` breaks, word wrap at the box width,
  lines beyond the box height dropped, glyph quads in the component's local
  space (box-centred, as today). Cached per component
  (`text_component::layout_cache()`, spec/66 REN-5): kept while the shown
  string, the font face and the layout options (size, box, alignment,
  overflow, spacing, pixel size) are the same, a few per text so that two
  views at different zooms and the UI's measuring do not undo each other.
  Glyph atlases only grow, so a kept layout stays good. Glyph corners go
  through the object's
  world transform and `layer_view()` like mesh-cell corners, so rotation
  and scale need no special case.
- **Text branch** of the geometry fragment shader (spec/07_rendering
  "Geometry pass"), chosen per vertex: coverage from the SDF with `fwidth()`
  anti-aliasing (`Sdf`) or the texel (`Bitmap`), then optional outline and
  drop shadow from the same sample. Outputs follow the G-buffer contract:
  `out_albedo = (color.rgb, color.a * coverage)`, `out_normal = (0.5, 0.5,
  emissive, color.a * coverage)` (flat normal). `emissive` is 1 unless the
  component is `"lit"`, which keeps today's unlit look by default through
  the existing emissive path instead of a separate overlay.
- **Batching**: text quads join the sprites' draw runs (spec/07 "Draw-call
  batching"): the glyph page takes a texture slot, and outline settings go to
  the run's style table, so differently styled labels share a draw.
- **Aux pass**: glyph quads are drawn like sprites, with the glyph page's
  alpha as coverage.
- **Picking**: click-to-select keeps using the text box (`object_local_bounds()`),
  now tried in the same front-to-back order as the drawing.

### 3.9 Layers drawn after post-processing

`layer::"after_post_processing"` (`bool`, default `false`) takes effect only
on a `"screen_space"` layer (spec/25_camera_parallax section 3.4); on a
world layer it is ignored and the Inspector hides it. Such a layer
(an **overlay layer**) skips the whole chain, including the resolve's
exposure, tone mapping, colour filter and gamma, and is not in the aux
targets, history or feedback, so motion blur and afterimages never smear
the HUD.

- **Drawing.** Overlay layers, in their `"order"`, go through their own
  geometry pass (text cells included) and lighting pass, with the same
  lights and internal resolution as the main pass, into a separate
  G-buffer and `overlay_lit` target. Only allocated when an overlay layer
  is visible.
- **Unlit HUD (spec/66 GPU-5).** When every quad of the overlay layers is
  drawn by the built-in shader and fully emissive, there is no lighting pass:
  the present pass takes the overlay G-buffer's albedo, whose colours are
  coverage-weighted, in place of `overlay_lit`.
- **Present pass.** One more target, `present`: a copy of the chain output,
  then `overlay_lit` blended "over" it. It is what the composite shows and
  what the offscreen capture reads, so screenshots contain the HUD. The
  history ring keeps the chain output without the HUD.
- **Order.** Overlay layers always draw above every post-processed layer,
  whatever their `"order"`. The Inspector shows a warning on an overlay
  layer that has a post-processed layer above it, since the visible order
  then differs from the Hierarchy. Click-to-select tries overlay layers
  first, matching what is on screen.
- **No chain, no split.** When the camera runs no chain (section 4, step
  1), overlay layers draw in the main pass at their normal order, as today.
  The one exception: a camera with non-identity `"gamma"`/`"exposure"`/
  `"color_filter"` and a visible overlay layer runs a resolve-only chain,
  so the overlay layer is never tinted.

## 4. Data Flow

Per `Viewport` frame in `render_viewport_deferred()` (spec/07 "Pipeline"),
for a game view whose active camera has a non-empty plan:

1. `resolve_game_camera()` also returns the camera's slots. `plan_post_chain()`
   (pure, `src/render/post_chain.hpp`) resolves each enabled slot's effect
   through `asset_manager` (skipping unloaded or invalid ones), partitions by
   stage and returns a **post plan**: ordered passes with their input
   bindings and output sizes/formats, plus the frame inputs required
   (`light`, `motion`/`depth`, `mask`, history depth,
   feedback slots, HDR). An empty plan with `hdr` off and no internal
   resolution means "no chain" (but see section 3.9's tint exception). With
   a chain, visible overlay layers (section 3.9) are split off the layer
   list.
2. Geometry pass at the internal size over the remaining layers; text cells
   draw with the font shader at their sort position (section 3.8).
3. Aux pass if the plan needs `motion`, `depth` or `mask` (section 3.5).
4. Lighting pass; it writes the extra `light` target when required.
   `"scene_rendered"` fires as today.
5. **Chain** (`post_state::run()`, per `(Viewport, camera)` state owning the
   targets): a scene pass draws `lit` over the camera background (or keeps
   coverage alpha for `DontClear`) into the first chain target; then each
   planned pass is one `begin_gpu_pass()` on its persistent target, one
   full-screen `draw_gpu()` with the bound inputs and the uniform block, and
   `end_gpu_pass()`; a slot's weight is applied in its last pass by the
   prelude's `pp_finish()`; the resolve pass runs between the stages; the
   final output is written into the history ring entry.
6. `"post_processed"` fires (new event, `spec/08_events`).
7. If overlay layers were split off: their geometry and lighting passes,
   then the present pass (section 3.9).
8. Composite: `ImageWithBg(present or chain output, ..., bg = transparent
   when the chain applied the background, tint = white)`; editor overlays as
   today (there is no text overlay any more). The offscreen capture
   (`render_scene_offscreen()`) reads the same image instead of `lit`, so
   screenshots and MCP previews include post effects and the HUD.

Editor Scene view: no chain unless the preview toggle is on (section 5.6).
Debug views (`color_buffer`, `normal_buffer`, `lighting`) never run it.

## 5. Public API Contract

### 5.1 `camera_component` (`"CameraComponent"`)

New fields (category "Post-processing" unless noted):

| Key | Type | Default | Meaning |
|---|---|---|---|
| `"post_effects"` | `dynamic_ptr` slots | empty | Section 3.2. |
| `"hdr"` | `bool` | `false` | `RGBA16F` lit target and Scene stage. |
| `"tonemapper"` | enum `None`/`Reinhard`/`ACES`/`AgX` | `None` | Resolve tone curve. |
| `"internal_resolution"` | `vec2` | `(0, 0)` | Section 3.7. Category "Camera". |
| `"upscale_filter"` | enum `Nearest`/`Linear` | `Nearest` | Composite upscale. Category "Camera". |
| `"distance_range"` | `vec2` | `(0.5, 4)` | `camera_distance` mapped to the distance channel. |

`"gamma"`, `"exposure"`, `"color_filter"` keep their keys, defaults and
math.

Methods (bison methods; RMI, scripts):

| Method | Effect / failure |
|---|---|
| `effect_count() -> int32` | Slot count. |
| `add_effect(path) -> int32` | Appends an enabled slot, weight 1, no overrides; returns its index. Does not validate the path (it may load later). |
| `insert_effect(index, path) -> int32` | Same, at `index` (clamped). |
| `remove_effect(index)` / `move_effect(from, to)` | No-op if out of range. |
| `find_effect(path) -> int32` | First slot with that effect, or -1. |
| `set_effect_enabled(index, bool)` / `set_effect_weight(index, float)` | Weight clamped to [0, 1]. |
| `set_effect_param(index, name, value)` | Adds/replaces an override. Value shape must match the declaration once resolved; a mismatch is ignored at render time and logged once. |
| `clear_effect_param(index, name)` | Removes one override (wholesale rebuild). |
| `set_effect_texture(index, name, path)` / `clear_effect_texture(index, name)` | Texture overrides. |
| `reset_history()` | Invalidates history and feedback next frame (camera cuts). |

Script access follows spec/23_scripting's reflection (`Scriptable`
methods), e.g. `cam.set_effect_param(cam.find_effect("postfx/hit_flash.postfx"), "amount", 0.8)`.

### 5.1.1 `text_component` and `font_asset` additions

`text_component` (`"TextComponent"`), existing fields unchanged:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `"lit"` | `bool` | `false` | Lit by scene lights; `false` writes emissive 1 (today's unlit look). |
| `"outline_width"` | `float` | `0` | Outline in glyph-size fractions (0-0.4). `Sdf` only. |
| `"outline_color"` | `color4` | black | |
| `"shadow_offset"` | `vec2` | `(0, 0)` | Drop shadow offset in world units; zero disables. |
| `"shadow_color"` | `color4` | `(0, 0, 0, 0.5)` | |
| `"align"` | enum `Left`/`Center`/`Right` | `Left` | Horizontal alignment per line. |

`font_asset` (`"FontAsset"`): new `"rendering"` enum `Sdf`/`Bitmap`
(default `Sdf`). `"size"` stays the default glyph size. The C++-only
`ImFont*` member and `set_font()`/`font()` are removed; the renderer owns
the glyph atlas. Text output changes slightly from today's ImGui
rasterization (own layout and AA); the demo screenshots are re-baselined.

### 5.1.2 `layer` addition

| Key | Type | Default | Meaning |
|---|---|---|---|
| `"after_post_processing"` | `bool` | `false` | Screen-space layers only: drawn over the finished post-processing (section 3.9). Category "Rendering". |

### 5.2 `ShaderParamDesc` additions (spec/03_assets)

Optional, additive, also usable by sprite shaders: `"display_name"`,
`"description"`, `"min"`/`"max"` (`float`), `"kind"` (`Float`, `Color`,
`Bool`, `Int`, `Enum`, `Direction`, `WorldPosition`) and `"options"`
(`vector<string>`, for `Enum`). `kind` only changes the Inspector widget;
the uniform is always 1-4 floats. Post effects use `usage = Custom` only;
the computed usages are covered by the built-in block.

### 5.3 Authoring format: the `postfx` toolchain

A source effect is a folder (or files) under a project's `assets/` with a
`.meta` naming toolchain `"postfx"`:

```json
{
  "toolchain": "postfx",
  "sources": [{"role": "glow", "path": "crt_glow.post.glsl"},
              {"role": "main", "path": "crt.post.glsl"}],
  "display_name": "CRT Monitor", "category": "Retro", "stage": "Final",
  "description": "Curved CRT: scanlines, aperture mask, phosphor glow and persistence.",
  "feedback": true,
  "params": [
    {"name": "curvature", "component_count": 1, "default_value": [0.08], "min": 0, "max": 0.3},
    {"name": "mask_type", "component_count": 1, "default_value": [1], "kind": "Enum",
     "options": ["None", "Aperture grille", "Slot mask", "Shadow mask"]},
    {"name": "persistence", "component_count": 1, "default_value": [0.35], "min": 0, "max": 0.95}
  ],
  "textures": [{"name": "bezel", "default": "postfx/textures/bezel.png"}],
  "passes": [
    {"name": "glow", "scale": 0.5, "inputs": ["source"]},
    {"name": "main", "scale": "viewport",
     "inputs": ["source", "pass:glow", "feedback", "bezel"]}
  ]
}
```

Each pass's GLSL body is the `.meta` source whose `"role"` is the pass
name. `"scale"` is a number (relative to the effect's input size) or
`"viewport"` (the Viewport's pixel size, for Final effects under an
internal resolution). A preset is a `.meta` with `"toolchain": "postfx"`
and one `"preset"`-role source: a JSON file with `"base"` (the base
effect's manifest path), optional display text and
`"param_values"`/`"texture_values"`.

The toolchain, per pass: wraps the author's source in the generated prelude
twice (section 5.4), compiles the `#version 450` unit with `glslc` to
`<effect>.<pass>.frag.spv`, writes the `#version 330 core` unit as
`<effect>.<pass>.frag.glsl`, validates it with `glslangValidator` when
found (as `test_gl_gbuffer_shaders.cpp` does) including its GLSL ES 3.00
rewrite, and writes the binary `<effect>.postfx` (spec/40_binary_baked_assets) for `load_contents()`. A
compile error fails the toolchain with the author's line numbers (the
prelude is inserted under a `#line` reset).

### 5.4 Shader authoring contract

An author's `.post.glsl` contains no `#version`, no declarations of the
engine's inputs, and a `void main()` that calls `pp_finish(color)`. The
prelude provides, in both dialects (the common GLSL 3.30 / ES 3.00 subset,
as for the built-in shaders):

- `in vec2 v_uv;` (top row at `v = 0`, spec/07 "Clip-space orientation") and
  the output; `pp_finish(vec4 c)` writes `mix(texture(source, v_uv), c,
  pp_weight)` on the slot's last pass and `c` otherwise.
- The uniform block (SDL_GPU: set 3 binding 0; GL: one named block):
  `pp_output_size`, `pp_source_size`, `pp_scene_size`, `pp_viewport_size`
  (each `vec4(w, h, 1/w, 1/h)`), `pp_time` (`game, real, delta, frame`),
  `pp_camera` / `pp_prev_camera` (`pos.xy, zoom, ortho_size`), `pp_pointer`
  (`uv.xy, buttons, inside`), `pp_misc` (`weight, history_valid, seed, hdr`),
  `pp_distance_range`, `pp_light_count`, `pp_lights[16]` (two `vec4`:
  `uv.xy, radius_uv, type` and `rgb * intensity, 0`), then the effect's
  params under their declared names.
- One `sampler2D` per pass input, under the input's name (`pass:glow`
  becomes `pass_glow`), at SDL_GPU set 2 bindings 0.., GL units 0.. .
- Helpers, emitted only when their input is bound: `genie_albedo(uv)`,
  `genie_normal(uv)` (decoded, z rebuilt), `genie_emissive(uv)`,
  `genie_coverage(uv)`, `genie_light(uv)`, `genie_velocity(uv)` (pixels;
  `motion`), `genie_distance(uv)` (`motion` or `depth`), `genie_mask(uv)`; always: `genie_uv_to_world(uv)`,
  `genie_world_to_uv(p)`, `genie_luma(rgb)`, `genie_hash(vec2)`,
  `genie_noise(vec2)`.

The prelude's block layout is versioned (`PP_PRELUDE_VERSION`); the
manifest records it and `load_contents()` rejects a mismatch, so a stale
bake fails loudly instead of reading shifted uniforms.

### 5.5 Renderer interface additions (`deferred_renderer.hpp`)

Additive, genie-owned (no wish change):

- A shape-keyed group no pass used for `kIdleTargetFrames` frames is freed
  (`src/render/target_cache.hpp`): without that, every size a viewport was
  resized to stays allocated.
- `gpu_pass_desc::target_id` (`uint64_t`, 0 = today's shape-keyed cache).
  Non-zero ids name persistent target groups that survive across frames and
  are never shared with another id; `release_gpu_targets(id)` frees one.
- `gpu_pass_desc::format` (`RGBA8` / `RGBA16F`) and
  `supports_target_format(format) -> bool`.
- `gpu_shader_desc::samplers` (`vector<{filter, wrap}>`, per binding);
  empty keeps today's behaviour. Post samplers default to linear, clamp.
- `gpu_pipeline_desc::target_format` (must match the passes it draws in),
  and for `sdl3_gl_renderer`, which binds by name,
  `gpu_shader_desc::glsl_sampler_names`/`glsl_uniform_block`.
- `create_gpu_pipeline()` returns null on a failed compile on
  `sdl3_gpu_renderer` (`sdl3_gl_renderer` throws); the chain treats both as
  "pass this slot through".
- Every per-viewport cache (chain states, occlusion and sight maps, glyph
  atlases) is owned by the renderer (`deferred_capable_renderer::state<T>()`),
  so no cached target or texture handle outlives it.
- `force_rgba8_targets()`: a test hook for the HDR fallback.

### 5.6 Editor and MCP

- **Inspector, camera**: the slots in order, each an effect drop slot with
  Enabled, Up, Down and Remove; the component menu has Solo Up To. Every edit
  is one undoable `set_field_command` on `"post_effects"`. Slot weight and
  parameter/texture overrides are script/RMI only, on purpose: an effect's
  look is edited on the asset.
- **Inspector, effect asset**: selecting an effect shows its declared
  parameters (typed from `kind`) and texture slots. An edit rewrites the
  parameter's default in the `.meta` (a preset's `param_values` in its
  `.preset.json`) and in the baked manifest (decoded, changed and
  re-encoded: the bytes a rebake would write), then reloads the asset -- no
  shader recompile (`src/editor/asset_settings_commands.*`).
- **Assets window**: `.postfx` files get the shader icon and the
  `PostEffectAsset` drag class; compiled pass shaders are hidden.
  Effects and presets have rendered thumbnails.
- **Preview**: the Inspector plays the selected effect on a built-in scene;
  see [../63_shader_thumbnails/DESIGN.md](../63_shader_thumbnails/DESIGN.md).
- **Scene view**: View > Preview Post-Processing (and a toolbar button)
  runs the active camera's chain over the editor's view at the Viewport's
  size; off by default.
- **"Solo up to"**: `editor_manager::post_solo_slot()`, toggled per slot
  from the Inspector menu, makes cameras run only slots `0..N` (in every
  view) instead of being a separate `viewport_debug_view`.
- **MCP** (`tools_postfx.cpp`): `list_post_effects` (path, name, category,
  stage, description, params) and `describe_post_effect`; slots are edited
  with the existing undoable property/method tools.

## 6. Design Decisions

### 6.1 Effects are self-contained assets, not a shader plus its parameters

Chosen: one `post_effect_asset` holds passes, declarations and defaults;
presets derive by `"base"`. Rejected: a parameter asset over a
`shader_asset` (as materials were, before spec/42_sprite_surface). A post
effect is often several passes sharing one parameter set (bloom, CRT), which
a single shader cannot express, and the sprite geometry pass's albedo/normal
bindings and output contract do not apply. Presets give the benefit of
separating parameters from the shader (many looks, one shader) without a
second asset type.

### 6.2 Overrides live on the camera slot

Chosen: per-slot sparse overrides. Rejected: editing the shared asset at
runtime. A hit flash animated by a script must not change every other
camera using the same effect, and overrides persist with the scene like
script slot params.

### 6.3 Generated prelude, two dialects, compiled offline

Chosen: authors write the body; the toolchain generates the declarations
for `#version 450` (SPIR-V via `glslc`) and `#version 330 core` (runtime GL
compile, rewritten to ES 3.00 by the existing `to_gles300()`). Rejected:
SPIR-V only (breaks goal 1: sprite shaders already have this gap on
`sdl3_gl`), SPIRV-Cross at build time (a new dependency for what a fixed
prelude solves), runtime compilation on SDL_GPU (genie never runs a shader
compiler at runtime, spec/03 "Sprite shaders"). The same scheme can later
give sprite shaders GL support.

### 6.4 One fixed built-in uniform block

Chosen: every pass gets the same block, built once per frame, plus its
params. Rejected: Unity-style per-param `usage` declarations. The block is
under 1 KB, removes a whole class of "forgot to declare it" bugs, and keeps
pipelines identical in layout so the cache key is the shader alone.

### 6.5 Motion and mask through a separate aux pass

Chosen: re-submit the draw runs with a built-in pipeline into two extra
targets, only when needed. Rejected: two more G-buffer targets on the
geometry pass. That would reach GLES 3.0's minimum of 4 draw buffers,
widen the geometry vertex layout for every frame, and break every
sprite shader (which writes exactly two outputs, spec/28 section 3.7).
The aux pass costs one more geometry submission only for cameras that use
these inputs.

### 6.6 Velocity from cached previous clip positions

Chosen: per-viewport cache of last frame's cell corners; particles from
their own velocity. Rejected: previous world transforms stored on objects
(engine state the scene graph should not carry) and camera-only motion blur
(misses moving sprites). Teleports produce one frame of large velocity,
clamped by the encoding; `reset_history()` also clears the cache.

### 6.7 Two stages around a built-in resolve

Chosen: Scene (linear/HDR) and Final (display) stages, resolve between.
Rejected: a free-form ordering where each effect is responsible for tone
mapping. Bloom before tone mapping and CRT/dithering after it are the
common correct order; fixing it in the planner means a user cannot get it
wrong by slot order, and the existing gamma/exposure/filter fields have a
single home.

### 6.8 Background folded into the chain input

Chosen: the first chain pass composes `lit` over the camera background.
Rejected: keeping the background in `ImageWithBg()`. Vignettes, CRT
curvature, grading and transitions must affect empty areas of the screen
too.

### 6.9 Screen-space layers opt out; everything else is post-processed

The game HUD is an ordinary `"screen_space"` layer (spec/25_camera_parallax
section 3.4) drawn in the same geometry pass as the world, and the camera
has no notion of "UI". Chosen: by default every layer goes through every
effect (a CRT curves the HUD with the world); a screen-space layer can set
`"after_post_processing"` to be drawn over the finished image instead
(section 3.9). Rejected:

- Masking the HUD per effect (mark it in a mask channel, every effect
  skips masked pixels): every effect would have to implement it, and
  effects that move pixels (curvature, distortion, blur) cannot skip a
  region cleanly.
- A per-layer stage choice (`All`/`FinalOnly`/`None`) open to world
  layers: more passes and more ordering surprises for a case no one asked
  for. Restricting the flag to screen-space layers keeps the ordering rule
  intuitive, since a HUD sits on top anyway.

Either way text must be in the frame: drawn by ImGui after the
composite, a label on a post-processed layer would stay flat while its
panel curves, and it
ignored sort order anyway (a sprite could never cover a label). Text
therefore moves into the geometry pass (section 3.8) with a genie-owned
glyph atlas. Rejected: sampling ImGui's font atlas from `draw_gpu()`
pipelines. Its texture handle and contents belong to the ImGui backend,
glyphs are baked at one pixel size per `ImFont`, and the atlas can be
rebuilt during the ImGui frame; owning the atlas also gives SDF scaling,
outlines and shadows.

### 6.10 History is the final chain output

Chosen: one ring of final outputs per camera, plus opt-in per-slot
feedback. Rejected: history of the raw lit scene. Frame-blend motion blur,
afterimages and temporal smoothing want what the player saw; an effect that
needs its own intermediate (CRT phosphor persistence) uses feedback.

## 7. Constraints and Invariants

- **Overlay layers** are screen-space only, never enter the chain, aux
  targets, history or feedback, and draw above every post-processed layer.
- **Goal 3 is tested**: a camera without slots, `hdr` off and no internal
  resolution issues exactly today's passes; a slot whose effect is the
  built-in `passthrough` produces pixel-identical output on both backends.
- **Locking**: the planner reads the camera and assets under the session's
  render-time read access already held by `render_viewport_deferred()`;
  asset resolution never blocks on loading (an unloaded effect is skipped
  this frame).
- **Ownership**: persistent targets and pipelines belong to the renderer,
  keyed by `(Viewport node id, camera object id)`; state not used for 120
  consecutive frames is released.
  Components hold only data.
- **Limits**: 16 slots per camera, 8 passes per effect, 16 samplers per
  pass, 4 history frames, 16 lights in the block. Over-limit slots are
  skipped with a log.
- **Orientation**: every chain pass keeps `v = 0` at the screen's top
  (spec/07 "Clip-space orientation"); the full-screen quad is the lighting
  pass's.
- **Clamp at stage boundaries**: the resolve clamps to [0, 1]; Final-stage
  targets are `RGBA8`.
- **Determinism for tests**: `pp_seed` derives from the frame index;
  `--exit_after_frames` screenshots are reproducible. `pp_time` game and
  real time are the same clock until genie has a pausable game clock.
- **Chain state keys**: a Viewport's node address plus the camera's object
  id; an offscreen render (a transient node per call) uses the scene name
  and size instead, so history and feedback work there too.
- **Text is geometry**: nothing scene-related is drawn on the ImGui draw
  list after the composite; text has exactly one implementation, in the
  geometry pass, identical on both backends (`fwidth()` is core in GLSL
  3.30 and ES 3.00).
- **Platforms**: no new third-party runtime dependency; the toolchain needs
  `glslc` (already required) and optionally `glslangValidator`; MSVC/MSYS2
  builds unchanged.

## 8. Integration Boundaries

Depends on:
- spec/07_rendering, spec/28_unified_deferred_rendering: pipeline, G-buffer
  encoding, draw runs, backends. spec/07's "Composite..." section must be
  updated to describe the chain when this is implemented.
- spec/03_assets: asset loading, `shader_param_desc` (extended, section 5.2).
- spec/13_asset_toolchains: new `postfx` toolchain registered with the
  others.
- spec/21_editor_ux: `camera_component`, Game view, Inspector.
- spec/25_camera_parallax: `camera_distance` feeds the distance channel.
- spec/23_scripting, spec/22_mcp_server, spec/29_undo_history: method
  exposure, tools, undoable commands.
- spec/20_webassembly: GLES 3.0 limits (HDR extension, draw buffers).
- spec/08_events: new `"post_processed"_key` event.
- spec/04_scene_graph, spec/03_assets, spec/27_sprite_sorting,
  spec/19_particles: `text_component`/`font_asset` fields, `kTextCell`
  alongside `kEmitterCell`. spec/07's "Text overlay" section (and its
  "deliberate trade-off" of unlit, unsorted text) is replaced by section
  3.8 when this is implemented.

Interacts with spec/33_2d_shadows (designed): its shadow mask could become
a frame input later; nothing here depends on it.

wish/bison: no change expected. The Inspector slot list reuses the widgets
the script-slot editor uses; if a missing widget turns up, it follows the
propose-then-approve process in CLAUDE.md.

## 9. Demo Effect Library

Effects are ordinary project assets; the engine ships none. The demo project
holds a library under `projects/demo/assets/postfx/` (sources and `.meta`),
baked with the rest of its assets and addressed as
`postfx/<name>.postfx`. A project defines its own (copy what it needs).
Descriptions live in each manifest and reach agents through
`list_post_effects`/`describe_post_effect`. Palettes are small PNG strips;
every other texture an effect needs is procedural. `tilt_shift` is its own
effect.

| Effect | Stage | Inputs beyond `source` | Notes |
|---|---|---|---|
| `passthrough` | Final | | Test fixture and template. |
| `bloom` | Scene | `pass:*` | Threshold, 5-level down/up chain, intensity, tint, lens-dirt texture. Best with `hdr`. |
| `depth_of_field` | Scene | `depth` | Focus distance/range on parallax layers; `tilt_shift` preset (screen-band focus). |
| `motion_blur` | Scene | `motion` | Per-pixel velocity, sample count, shutter. |
| `camera_motion_blur` | Scene | | From `pp_prev_camera` only; cheap. |
| `fog` | Scene | `depth` | Colour by layer distance, height gradient, scrolling noise. |
| `heat_haze` | Scene | `mask`, noise texture | Distortion where the mask's green channel is set. |
| `outline` | Scene | `mask`, `normal` | Per-mask-channel colour and width; silhouette from coverage. |
| `god_rays` | Scene | `light` | Radial blur from projected lights. |
| `lens_flare` | Scene | | Ghosts and halo from bright lights in `pp_lights`. |
| `underwater` | Scene | noise texture | Wobble, tint, caustics in world space. |
| `shockwave` | Scene | | Ring distortion at a `WorldPosition` param, animated by `progress`. |
| `color_grading` | Final | `lut` texture (optional) | Lift/gamma/gain, contrast, saturation, temperature, 32³ LUT strip (1024x32). |
| `vignette` | Final | | Colour, intensity, roundness, smoothness. |
| `film_grain` | Final | | Luma-weighted animated grain. |
| `chromatic_aberration` | Final | | Radial RGB split. |
| `crt` | Final | `feedback`, `pass:glow` | Curvature, scanline count, aperture/slot/shadow mask, glow, phosphor persistence, flicker, rolling band, edge darkening, monochrome phosphor; presets `crt_consumer`, `crt_arcade`, `crt_mono_green`, `crt_mono_amber`. |
| `vhs` | Final | `feedback` | Tracking noise, chroma bleed, tape wobble, head-switch line. |
| `old_film` | Final | | Sepia, scratches, dust, gate weave, flicker. |
| `pixelate` | Final | | Block size in screen or world units. |
| `palette` | Final | palette texture | Nearest-colour or ordered (Bayer) dithering to a palette strip; presets `four_shade_green`, `one_bit`, `sixteen_color`. |
| `posterize` | Final | | Levels per channel, optional dither. |
| `halftone` | Final | | Rotated CMYK dot screens. |
| `toon_ink` | Final | `normal` | Edge detection on luma and normals. |
| `sharpen` | Final | | Contrast-adaptive sharpening. |
| `night_vision` | Final | | Green amplification, noise, scope mask. |
| `thermal` | Final | `light` | False-colour by illumination plus emissive. |
| `glitch` | Final | | Block displacement, RGB split, scan tears; `intensity` for script-driven bursts. |
| `afterimage` | Final | `feedback` | Trails with decay. |
| `hit_flash` | Final | | Edge-weighted colour pulse, `amount` driven by scripts. |
| `transition` | Final | mask texture | Fade, wipe, iris (around a `WorldPosition`), dissolve, pixel-dissolve by `progress`. |
| `letterbox` | Final | | Cinematic bars with animated `amount`. |
| `ascii` | Final | | Luma to procedural glyph cells. |
| `kuwahara` | Final | | Painterly filter. |

## 10. Testing Strategy

- **Unit (no GPU)**: `.postfx` parsing and validation errors; preset
  resolution; slot override precedence and wholesale clear;
  `plan_post_chain()` (stage partition, required inputs, history depth,
  feedback, internal resolution sizes, skipping invalid slots, limits);
  camera methods and their bounds behaviour.
- **Toolchain**: a fixture effect produces SPIR-V and GLSL; both dialects
  validate with `glslangValidator`; an author error reports the author's
  line; prelude-version mismatch is rejected.
- **Render, both backends** (headless, as `tests/test_demo_lighting.cpp`):
  `passthrough` equals no chain pixel-for-pixel; an invert fixture inverts;
  weight 0.5 blends; history fixture output at frame N equals the scene at
  N-1; feedback accumulates; aux `mask` and `motion` read expected values on
  a moving sprite; HDR fallback path forced via `supports_target_format`;
  internal resolution with nearest upscale keeps hard texel edges.
- **Library smoke test**: every built-in effect renders a demo scene on both
  backends without errors and differs from its input
  (`GENIE_DEMO_SCREENSHOT_DIR` keeps PNGs for review).
- **Text**: `text_layout` unit tests (wrap, newlines, kerning, alignment,
  height cut-off, UTF-8); render tests on both backends: a sprite later in
  sort order covers a label, a label after its own sprite covers it,
  `"lit"` false matches unlit colour, a HUD layer's text is changed by an
  invert effect, `Bitmap` glyph edges are hard at integer zoom.
- **Overlay layers**: on both backends, an invert effect changes a normal
  HUD layer but not an `"after_post_processing"` one; the flag is ignored on
  a world layer; the history fixture never contains the overlay; a
  screenshot contains it; a camera tint with an overlay layer and no slots
  leaves the overlay untinted.
- **Editor**: slot add/remove/reorder/override commands undo and redo.

## 11. Open Questions and Future Work

1. **Post volumes**: a `post_volume_component` (area + falloff) whose slots
   blend into the camera's by position (Unity Volumes / Godot
   WorldEnvironment areas).
2. **Audio-reactive inputs**: master level and three bands from
   `audio_manager` in the uniform block, for music visualizers.
3. **Shadow mask input** from spec/33_2d_shadows.
4. **GL sprite shaders**: done, `spec/63_shader_thumbnails/DESIGN.md` section 3.
