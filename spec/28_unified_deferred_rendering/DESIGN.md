# 28_unified_deferred_rendering — one deferred path, painter's order, lit particles

Builds on [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) (the
pipelines and backends this project reshapes),
[../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md) (the draw
order this project makes authoritative) and
[../19_particles/DESIGN.md](../19_particles/DESIGN.md) (particle rendering).
Project-wide decisions are in
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose / Scope

genie draws a scene three ways today: a Forward pipeline nobody runs, a
Deferred pipeline on two SDL3 backends, and the same Deferred pipeline
re-implemented for the browser (`web_deferred_renderer` + `client.js`).
Inside Deferred, overlap is decided by a hardware depth test, but since
spec 27 almost every depth value is synthesized from the CPU sort order
(per-layer depth slices, one flat rank depth per sorted sprite) just so the
depth test can reproduce that order. Per-pixel depth survives only in
`Depth`-mode layers and has proved too hard to author. Particles are a
separate, unlit third pass with its own ordering and occlusion rules.

This project reduces that to **one path**:

- **One pipeline: Deferred**, on the two SDL3 backends
  (`sdl3_gpu_renderer`, `sdl3_gl_renderer`; the latter also serves wasm,
  spec 20). The Forward pipeline, `"render_mode"` and
  `web_deferred_renderer` are removed.
- **No depth buffer.** The G-buffer is albedo + normal only. Overlap is
  decided by **draw order** (painter's algorithm): layers by `"order"`,
  inside a layer by `sort_cells()` (spec 27), back to front.
- **Particles are geometry.** An emitter's particles take their emitter's
  place in the sort order, draw oldest to newest, go through the G-buffer
  with the sprites and are lit like them. The particle pass is removed.

In scope: the geometry/lighting passes and their shaders on both
backends; `gpu_pass_desc`/`gpu_pipeline_desc`; the custom material shader
contract; `sort_cells()` for `Depth` layers; the depth channel in
materials, atlases, the atlas toolchain and the demo content; the editor's
render-mode and depth debug views; docs and `CLAUDE.md` automation notes.

Out of scope (section 9): additive particle blending, per-particle sort
keys, per-pixel height for lighting, generating GL shaders from SPIR-V.

## 2. Design Goals

1. **Order is decided once, on the CPU.** `sort_cells()` is the single
   source of overlap for drawing and picking; nothing on the GPU can
   disagree with it.
2. **Everything visible is lit the same way.** Sprites, video meshes,
   animated spritees and particles share one G-buffer and one lighting pass.
3. **Fewer moving parts per backend.** No depth attachment, no
   cross-pass attachment reuse, one pipeline kind for geometry.
4. **Lighting looks the same** for opaque content (section 6.4), so the
   demo lighting regression tests keep their expectations.
5. **Two backends, one contract.** `sdl3_gpu` and `sdl3_gl` stay
   behaviourally identical; each step lands on both.

## 3. Key Abstractions

### 3.1 Draw list

`render_viewport_deferred()` builds one ordered **draw list** per frame
instead of today's hash map of batches keyed by GPU state:

```
for layer in scene.for_each_layer_ordered():          // back to front
  cells = visible cells of layer (quad tree)
  sort_cells(layer, cells)                            // every mode, incl. Depth
  for cell in cells:
    if cell.index == kEmitterCell: append particles of cell.object (oldest first)
    else:                          append the cell's quad
```

Each appended quad carries its batch key (pipeline, textures, shader
uniforms, sampler filter). A quad whose key equals the previous entry's
extends that run; any other key starts a new run. Runs are submitted in
order. Batching therefore only merges *consecutive* quads with the same
state; atlases keep most neighbours on one texture page, and an emitter's
particles form one run (section 6.3).

### 3.2 G-buffer layout

Two `RGBA8` colour targets, no depth-stencil attachment (spec 33 section 3.6
later added a third, "facing", blended the same way, and
replaced a point light's pose depth by its `floor_pivot`, section 3.7):

| Target | R | G | B | A |
|---|---|---|---|---|
| 0 albedo | albedo.r | albedo.g | albedo.b | coverage |
| 1 normal | normal.x * 0.5 + 0.5 | normal.y * 0.5 + 0.5 | emissive | coverage |

Normal z is rebuilt in the lighting shader as
`sqrt(max(0, 1 - x*x - y*y))` (normals always face the lights' side, +z,
spec 07 "Conventions"). Emissive moves from normal alpha into normal B so
that alpha is free to carry coverage in both targets (section 6.2).

**Geometry vertex.** `(x, y, u, v, emissive, r, g, b, a)`, nine floats:
`base_depth`, `depth_bias` and `depth_scale` go, a per-vertex RGBA tint
(the particle vertex's, today) comes in. Sprites put their mesh's
`"color"` there, particles their sampled colour, so both use one vertex
format and one pipeline; `particle_vertex` is removed.

### 3.3 Blending

The geometry pipeline blends with separate colour/alpha factors, the same
on both targets:

- colour: `src * src_alpha + dst * (1 - src_alpha)`
- alpha: `src_alpha * 1 + dst_alpha * (1 - src_alpha)` (coverage "over")

`gpu_pipeline_desc::blend_enabled` becomes this mode (its only other user,
the particle pipeline, is removed). One blend state for all targets is
required: GLES 3.0 (the wasm profile) has no per-target blend functions.
The fragment shader still `discard`s texels with alpha below 0.001.

### 3.4 Lighting

Unchanged except for its inputs: it samples the two targets, decodes the
normal (section 3.2), and uses `frag_pos = (world_xy, 0)` — the scene is a
plane at z = 0. Lights keep their pose depth as their height above the
plane (the demo authors 35–45). (Spec 33 section 3.7 later replaced it by
the light's `floor_pivot`; spec/56_scene_grid removed pose `"depth"`.) The composite is
`vec4(mix(albedo.rgb * lit, albedo.rgb, emissive), coverage)`.

### 3.5 Sort modes

(Superseded: spec/56_scene_grid section 3.7 removed the `Depth` mode and
pose `"depth"`; former `Depth` layers became `Index` with `"sort_order"`.)
`sort_cells()` now orders `Depth` layers too: by pose `"depth"`
descending (larger is further back, drawn first), ties by object id
(`sort_order` knows nothing about textures). `pose_component::"depth"`
stays as the `Depth` mode's sort key; its doc comment loses the per-pixel
depth-test meaning. (spec/56_scene_grid later removed the `Depth` mode and
the field: such layers load as `Index`.) `rank_depth()`, `depth_slice` and
`layer_depth_slice()` are removed with the depth buffer.

### 3.6 Particles

On every layer mode, an emitter object contributes a `kEmitterCell` entry
right after its own mesh cells (spec 27 6.4 already does this for sorted
layers; `Depth` layers gain it). At that entry the renderer appends the
emitter's live particles **oldest first**, so newer particles draw over
older ones. Particle quads use the geometry vertex format and pipeline:
albedo from the particle image × the particle's colour (alpha included),
the shared flat-normal placeholder (the particle image's own normal page
when its atlas has one), and the emitter's `"emissive"`
(new field on `particle_emitter_component`, default 0, range [0, 1]).

### 3.7 Sprite shaders

Geometry varyings in, the G-buffer targets packed as in section 3.2 out, two
fixed samplers (albedo, normal) at bindings 0-1, then the shader's own textures
and one uniform block of its parameters. No `gl_FragDepth`. A generated prelude
declares all of it for both backends
([../63_shader_thumbnails/DESIGN.md](../63_shader_thumbnails/DESIGN.md) section
3); `projects/demo/assets/shaders/demo_tint.frag.glsl` is the reference shader.

## 4. Data Flow

```
update_session()                      tick managers once per frame (unchanged)
render_viewport()                     -> render_viewport_deferred() (only path)
  build draw list (3.1)               layers ordered, sort_cells(), particles at kEmitterCell
  geometry pass  2 targets, blended   runs submitted in order
  lighting pass  1 target             full-screen quad, lights uniform
  composite      ImageWithBg(lit, gamma tint)
  text overlay, editor overlays       unchanged
```

Picking keeps using `sort_cells()` front to back, now for every layer mode
including `Depth`, so what is drawn on top is what is picked.

## 5. Public API Contract changes

| Surface | Change |
|---|---|
| `Viewport` `"render_mode"` | Removed. Layouts that still set it load; the field is ignored. |
| `render_viewport_forward()`, `forward_quad_draw`, `append_*_forward()` | Removed. |
| `web_deferred_renderer`, `web_gbuffer_protocol`, `web_gbuffer_shaders.hpp`, `web_input_source`, `resources/embedded/web_deferred/`, `GENIE_ENABLE_WEB_DEFERRED`, `--renderer web_deferred`, `--web_port` | Removed. |
| `input_manager::ingest_web_touch_samples()` | Removed; wasm touch input comes from SDL events like desktop. |
| `gpu_pass_desc` | `depth_stencil`, `load_existing_color`, `depth_source` removed. |
| `gpu_pipeline_desc` | `depth_test`, `depth_write` removed; `blend_enabled` means section 3.3. |
| Material `"depth_texture"`, atlas `Depth` channel, `.depth.<n>.png` pages, `*_depth.png` sources | Removed. A material or `.meta` that still names a depth texture loads; the field is ignored with one warning per asset. |
| Editor debug view `depth_buffer`, "Lit" menu's render-mode entries | Removed. `color_buffer`/`normal_buffer` show targets 0/1 (normal view decodes to RGB). |
| `sort_order.hpp` | `rank_depth()`, `depth_slice`, `layer_depth_slice()` removed; `sort_cells()` orders `Depth` layers. |
| `particle_emitter_component` | New `"emissive"` field. |
| `shader_asset` contract | Section 3.7. |

## 6. Design Decisions

### 6.1 Painter's order instead of a depth buffer

Since spec 27, a depth test either reproduces the CPU order (sorted
layers, rank depth) or does per-pixel interleaving that content cannot
author reliably (`Depth` layers with depth maps: trunks showing through
canopies, spec 27 section 1). Drawing in order gives the first for free
and drops the second deliberately. It also removes everything spec 27
added to keep the depth test in line with the order: slices, rank depth,
`depth_bias`/`depth_scale` vertex fields, the particle `gl_FragDepth`.

*Rejected: keep the depth buffer for `Depth` layers only.* Two overlap
mechanisms is the complexity this project removes, and the only content
that used per-pixel depth is the demo pack, which y-sorts since spec 27.

**Cost:** batching across layers is lost (3.1). Measure draw calls on the
demo scenes before and after (PLAN step 3); atlases keep runs long.

### 6.2 Blending into the G-buffer

Without a depth test, edge texels and translucent particles must blend
into what is behind them, in both targets, or they punch holes in the
lighting. Blending albedo is exact. Blending normals and emissive by the
same alpha is an approximation that is right at the extremes (opaque,
transparent) and plausible in between — what a soft particle or
anti-aliased edge needs. Emissive had to leave normal alpha because the
blend alpha must be coverage; normal z is cheap to rebuild and RGBA8 x/y
precision is enough for pixel art.

*Rejected: a third target for emissive.* More bandwidth and another
attachment per backend for one scalar.
*Rejected: per-target blend functions.* Not in GLES 3.0.

### 6.3 Particles at their emitter's sort position, oldest first

A particle needs a place in the order. Its emitter's place is the only
one that is cheap, stable frame to frame and right for the common case
(torch flames, footstep dust, coin sparkles staying near their source).
Oldest-to-newest inside the emitter matches how emitters read visually:
fresh particles appear over the trail. It also keeps an emitter's
particles one contiguous run on one texture, so they batch.

Known limit: a world-space particle that drifts far from its emitter
still sorts at the emitter, so in a `YSort` layer smoke that drifts below
a tree stays behind it. Spec 19 already accepted the same limit (one
depth per emitter); see section 9.

### 6.4 Lighting plane at z = 0

Lighting used `frag_pos.z = pose depth + depth-map offset`, both in
`[0, 1]`, against light heights of 35–45 world units, so the depth term
moved light direction by about 2%. Fixing `frag_pos.z = 0` keeps the lit
result within the existing demo lighting test tolerances while removing
the third target. Fine surface relief comes from normal maps, which stay.

### 6.5 Remove `web_deferred_renderer`

Spec 20 renders the same app in the browser through the GLES 3.0 profile
of `sdl3_gl_renderer`, so the web renderer is a duplicate: its own wire
protocol, its own GLSL ES copy of every shader and its own JS executor,
each a place for the backends to drift (spec 07 "Clip-space orientation"
records one such bug). Agents lose the browser automation path but keep
native SDL3 automation (the renderers' in-process `automation_backend`;
the C ABI and Python `genie.Session` that exposed it were later removed,
spec/05_server), which covers the same queries, screenshots and input.

### 6.6 Keep both SDL3 backends

`sdl3_gl` is required for wasm; `sdl3_gpu` is the Vulkan/Metal/D3D path
on desktop. Both stay. Their shaders stay hand-maintained in parallel
(`src/imgui/shaders/*.glsl` and `gl_gbuffer_shaders.hpp`); this project
shrinks them from six to four and the shared contract makes them easier
to keep equal. Generating one from the other is section 9.

## 7. Constraints and Invariants

- The geometry pass has exactly two colour targets and no depth
  attachment, on both backends.
- Quads are submitted in draw-list order; batching never reorders.
- `sort_cells()` defines the order for every layer mode, for drawing and
  for picking.
- An emitter's particles are drawn immediately after its own mesh cells,
  oldest first.
- Every geometry fragment writes coverage in both targets' alpha.

## 8. Testing strategy

Renderer-level unit tests (`src/imgui/tests/test_genie_ui_renderer_deferred.cpp`,
recording renderer) assert pass shapes, submission order, run splitting,
G-buffer packing and particle placement. Backend tests
(`src/render/tests/test_sdl3_gl_renderer.cpp`, sdl3_gpu where a device is
available) assert pipelines build without depth and with the section 3.3
blend. Screenshot tests (`tests/test_demo_lighting.cpp`, plus a new
overlap test) check real output on both backends: overlap follows sort
order, a translucent particle in front of a lit sprite is lit and blends.

## 9. Future work

- Additive particle blending (fire, magic): an emissive, additive run
  needs either a post-lighting pass or an accumulation target.
- Per-particle sort keys (each particle sorting by its own y in a
  `YSort` layer) for long-lived world-space particles.
- A per-pixel height for lighting. Both targets are full, so it would
  need a third target.
- Generating the GL shader sources from the SPIR-V (spirv-cross) so the
  two backends cannot drift.
