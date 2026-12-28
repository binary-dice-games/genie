# Performance and cleanup review

A review of genie's code and architecture at commit `2b9df95`: what limits it
when scenes grow, what can be simplified, what is dead, and where documents and
code disagree. No engine code was changed.

It is written for the agents that will implement it. Every finding has a stable
ID, the code it is about, the evidence, the change proposed, its risks and its
tests. Section 11 groups them into work packages in the order to do them;
section 12 records the decisions taken: do not ask about them again.

Line numbers are those of `2b9df95`. Search for the symbol when they have moved.

| Prefix | Area | Section |
|---|---|---|
| BUG | Defects found on the way | 4 |
| REN | Draw list, batching, geometry | 5 |
| GPU | Render backends, shaders, passes | 6 |
| CPU | Per-frame work and the object model | 7 |
| LGT, AST | Lights and shadows; assets and memory | 8 |
| CLN | Dead code, simplification | 9 |
| DOC | Documentation | 10 |

Priorities: **P0** fix now, **P1** limits scenes of about 1,000 visible or
10,000 total objects, **P2** worth doing, **P3** when the file is open anyway.
Effort: **S** under a day, **M** a few days, **L** more than a week, for a
person who knows the code.

## Status

As of 2026-12-27: 47 findings are done, 1 is discarded (REN-6, D7) and 5 are
left, all P3 and only worth doing if a game needs them. Each finding's heading is tagged `[DONE]`, `[DISCARDED]` or `[TODO]`, and
a `[TODO]` one starts with what is left of it.

| Priority | Left to do |
|---|---|
| P0, P1, P2 | none |
| P3 | REN-8, CPU-9, LGT-5, AST-5, CLN-2 |

## 1. Summary

The deferred pipeline is sound and small demo scenes run well. Three things
stop it from scaling, and each has a prototype that shows the gain.

1. **On `sdl3_gpu`, the default renderer, every draw call submits two command
   buffers of its own** (BUG-1). This costs about 30 us of CPU per draw, and
   the driver's descriptor memory grows without limit. A scene of 1,000 sprites
   from 4 atlases crashes after 4 seconds in this container. A one-file fix
   removes the crash, the growth and the cost.
2. **A run of quads breaks whenever the texture page or the shader changes**
   (REN-2). Four atlases mixed in a y-sorted scene give 752 draw calls for
   1,000 sprites; 500 sprites with a name label give 1,001. Binding up to 16
   textures at once and drawing text with the sprite shader gives **2** draw
   calls in both (the whole scene in one, plus the lighting quad).
3. **Work proportional to all objects in the scene, not to what changed or is
   visible, runs every frame** (CPU-1 to CPU-4): the id index is rebuilt three
   times, every sprite's pivot is synchronized, and the tree is walked for
   scripts. With 20,000 idle objects it takes about 80 to 100 ms per frame.

### Measured effect of the prototypes

Median frame work in ms (CPU time, plus software rasterizing, see section 2).
The prototypes draw the same image as today's build, except for 29 glyph-edge
pixels in the label scene (section 2.3).

| Scene | Today | Prototype | Draw calls | What changed |
|---|---|---|---|---|
| 20,000 objects, 1,000 visible, YSort | 102.8 | 25.1 | 2 | CPU-1 to CPU-3 |
| Same, Index sort | 125.6 | 25.1 | 2 | CPU-1 to CPU-4 |
| 1,000 sprites, 4 atlases, `sdl3_gpu` | 24.2, then crash | 8.3, stable | 752 | BUG-1, CPU-1 to CPU-3 |
| 1,000 sprites, 4 atlases, `sdl3_gl` | 30.5 | 21.8 | 752 -> 2 | plus REN-2 |
| 4,000 sprites, 4 atlases, `sdl3_gl` | 87.3 | 75.3 | 3,038 -> 2 | plus REN-2 |
| 500 sprites with labels, `sdl3_gl` | 99.8 | 36.9 | 1,001 -> 2 | plus REN-2 |
| Demo `hub`, `sdl3_gl` | 27.3 | 24.1 | 39 -> 2 | plus REN-2 |
| Demo `ui`, `sdl3_gl` | 21.5 | 22.0 | 19 -> 2 | plus REN-2: no gain, few draws |

The 24.2 ms were read at 1 frame per second (BUG-4 made that possible): at full
speed the scene crashes. About 16 ms of every `sdl3_gl` row is the software
rasterizer shading 1280x720 pixels, which a real GPU does far faster.

After these fixes the next limit is building and sorting the draw list: 6 to
7 us per visible sprite, most of it hash lookups of components and fields (REN-3,
CPU-5).

### All findings by priority

| Priority | Findings |
|---|---|
| P0 | BUG-1 |
| P1 | BUG-2, BUG-3, REN-1, REN-2, REN-3, GPU-1, GPU-2, CPU-1, CPU-2, CPU-3, CPU-4, CPU-5, LGT-1, LGT-2, CLN-4, DOC-1 |
| P2 | BUG-4, BUG-5, REN-4, REN-5, REN-6, REN-9, GPU-3, GPU-4, GPU-5, CPU-6, CPU-7, CPU-8, LGT-3, LGT-4, AST-1, AST-2, AST-3, AST-4, CLN-1, CLN-3, CLN-5, CLN-6, DOC-2, DOC-3, DOC-4, DOC-7 |
| P3 | REN-7, REN-8, CPU-9, LGT-5, AST-5, CLN-2, CLN-7, DOC-5, DOC-6, DOC-8 |

## 2. How this was measured

### 2.1 Setup and its limits

A Linux container with 4 cores and **no GPU**: `sdl3_gl` ran on Mesa's llvmpipe
and `sdl3_gpu` on lavapipe, both software rasterizers. RelWithDebInfo build,
1280x720, game mode, uncapped, medians over up to 120 frames read through the
MCP tool `get_performance_stats`.

- CPU timings of genie's own systems (`cull_sort`, `geometry_build`, `scripts`,
  `other`, `ui_widgets`) are real and carry over to other machines in
  proportion.
- `lighting`, `ui_submit`, `geometry_pass` and `present` contain pixel work
  here. Compare totals, not these columns: llvmpipe defers rasterizing, so
  work can move from one column to another.
- Driver cost per draw differs on real GPUs. The *count* of draws, submits,
  uploads and allocations does not.
- Runs vary by about 10 to 15% (`st_1k_4atlas` on `sdl3_gl` read 26.3 and
  30.5 ms in two sessions).

**Not verified:** any real GPU, Windows, the browser build. Repeat the
`sdl3_gpu` numbers on a real GPU before and after WP1.

### 2.2 Stress scenes, today's build, `sdl3_gl`

`tools/stress_scenes.py` in this folder generates them; `tools/measure.py`
runs them. Times are median ms.

| Scene | Work | Largest systems | Draws |
|---|---|---|---|
| `st_1k_1atlas` | 19.9 | geometry_build 2.2, other 1.2, cull_sort 1.0 | 2 |
| `st_1k_4atlas` | 26.3 | geometry_pass 5.1, geometry_build 2.8, other 1.3, cull_sort 1.3 | 752 |
| `st_4k_1atlas` | 70.2 | geometry_build 14.0, other 8.1, cull_sort 6.9, scripts 4.6 | 2 |
| `st_4k_4atlas` | 82.8 | geometry_pass 26.4, geometry_build 16.6, other 8.2, cull_sort 7.6 | 3,038 |
| `st_20k_ysort` | 102.8 | other 36.7, scripts 18.0, ui_widgets 11.8, overlays 11.4 | 2 |
| `st_20k_index` | 125.6 | other 38.1, cull_sort 22.2, scripts 18.8, ui_widgets 13.1, overlays 11.2 | 2 |
| `st_500_labels` | 88.4 | geometry_pass 68.2, geometry_build 5.9 | 1,001 |
| `st_lights0` / `16` / `64` | 17.0 / 42.4 / 47.2 | ui_submit 8.2 / 30.9 / 36.7 (light loop) | 2 |
| `st_shadow4` | 71.9 | shadows 46.2 | see LGT-2 |
| `st_particles` (4,923 live) | 22.0 | geometry_build 2.1, particles 0.26 | 2 |

None of these scenes has a script or a UI canvas: `scripts` and part of
`ui_widgets`, `overlays` and `other` are the cost of finding that out.

Heap allocations per frame on the render thread, driver included, counted with
a preloaded `malloc` at a 5 fps cap: `st_1k_1atlas` 7,400 (3 MB),
`st_particles` 6,200 (10 MB), `st_500_labels` 38,000 (76 MB), `st_20k_index`
104,000 (7.5 MB).

### 2.3 The prototypes

Two patches against `2b9df95` in `prototypes/`. **They are evidence, not code to
merge**: they use function statics and globals, and their invalidation is
incomplete, as noted in CPU-1 to CPU-4.

| Patch | Contains | Checked on |
|---|---|---|
| `01_arena_and_dirty_checks.patch` | BUG-1 in `sdl3_gpu_renderer.cpp`; CPU-1, CPU-3, CPU-4 | both backends |
| `02_multi_texture_gl.patch` | the arena and state cache for `sdl3_gl`; REN-2 with text; CPU-2 | `sdl3_gl` only |

Screenshots compared with today's build: no pixel differs in `st_1k_4atlas`,
`st_4k_4atlas`, `st_20k_index` and the demo `ui`. `st_500_labels` differs in 29
pixels at glyph edges (at most 26 of 255), cause not investigated. `lighting`
and `tilemap_volume` are animated: they differ between two runs of today's
build as much as from the prototype, so they prove nothing either way.

The CPU part of patch 01 was also linked into three test suites. Scripting
passes (82 tests). Four other tests fail, and both causes are traps for the real
implementation:

- `SortOrderTest.IndexModeFollowsObjectsOrder` (1 of 391 scene tests): a write to
  `sibling_order` does not refresh the cached order (CPU-4).
- Three `UiSliderTest`s (of 106 UI tests) fail in a full run and pass alone: the
  cache is keyed by the scene's **address**, and a new scene took the address of a
  destroyed one. Keep such caches as members of the scene or layer, never in a
  map keyed by pointer.

The other suites, and patch 02, were not tested this way.

## 3. What a frame does

`server::render_iteration()` (wish, `src/server/server.cpp:284`) runs up to 60
times a second and holds the session's write lock while the session renders.

1. **`update_session()`** (`genie_ui_renderer.cpp:7623`), once per session: loads
   to finish, input, network, scripts, coroutines, UI bindings, animation,
   particles, video, physics, navigation, audio, vision, late scripts, then
   `sync_scene_image_pivots()` over every sprite of **every loaded scene**.
2. **`render_viewport_deferred()`** (`:8174`), once per viewport:

| Step | Where | Scales with |
|---|---|---|
| UI layout and input | `ui_manager::layout()`, `process_input()` | all objects (CPU-1) |
| Collect lights, first 16 | 8537 | all lights |
| Per layer: cull (quad tree) | 9081 | visible cells |
| add emitters and texts | 9084-9086 | all emitters, all texts |
| `sort_cells()` | 9091 | visible; all top-level objects in Index mode (CPU-4) |
| Walk the cells, append quads to runs | 9110-9390 | visible cells |
| **Pass 1** G-buffer: albedo, normal, facing (3 x RGBA8) | 9401-9406 | one draw per run |
| **Pass 2** aux: motion, depth, mask (only if an effect needs it) | 9409-9437 | the same runs again |
| **Pass 3** shadow mask, half resolution, 4 lights, then blur | 9443-9461 | casters x lights x receivers (LGT-2) |
| **Pass 4** lighting: one full-screen quad, 16 lights, occlusion map, sight | 9464-9493 | pixels x lights |
| **Pass 5, 6** layers after post-processing: own G-buffer and lighting | 9501-9524 | their runs, pixels x lights |
| **Pass 7...** post-processing chain | 9529-9595 | pixels x effects |
| ImGui: the result as an image, plus overlays | 9620- | |

3. **`end_frame()`** draws ImGui to the swapchain and presents.

Draw order is the only thing that decides overlap: there is no depth buffer. So
quads cannot be sorted by texture, and **batching can only come from making
neighbours in draw order compatible**. That is why REN-2 (more textures per
batch) is the fix, and sorting by state is not.

A *run* is a sequence of quads with an equal `geometry_batch_key`
(`:5980`): pipeline, texture list, uniform bytes, scissor. Each run is one
`draw_gpu()`.

## 4. Defects

### BUG-1 `sdl3_gpu` submits two command buffers per draw; memory grows until it crashes [DONE]

**Priority:** P0 **Effort:** S **Risk:** low

**Where:** `src/render/sdl3_gpu_renderer.cpp`: `upload_scratch_buffer()`
(904-945), called twice by `draw_gpu()` (947-992) for vertices and indices.

**What happens:** each call maps a transfer buffer with `cycle = true`, acquires
a command buffer, records one copy pass and submits it. With a debugger's
breakpoint counts, 20 frames of `st_500_labels` made 19,860 draws and 39,713
submits.

- **CPU:** about 30 us per draw. A microbenchmark with the same shaders,
  vertex size and targets, CPU ms per frame:

| Draws | Today | One upload, N draws | One upload, one draw |
|---|---|---|---|
| 10 | 0.09 | 0.02 | 0.02 |
| 100 | 2.83 | 0.03 | 0.02 |
| 300 | 8.51 | 0.08 | 0.03 |
| 1,000 | 30.6 | 0.16 | 0.08 |

- **Memory:** SDL's Vulkan backend gives each command buffer a descriptor-set
  cache from a pool (`AcquireDescriptorSetCache`,
  `SDL_gpu_vulkan.c:5095`), last in, first out. The upload command buffers
  create as many caches as there are uploads, the frame's main command buffer
  gets a different one each time, and each grows to hold one set per draw.
  They are never freed. Cycling also keeps one copy of the largest upload per
  cycle: one 5,000-quad run among 300 draws added 100 MB in 8 frames.

| Scene on `sdl3_gpu` | Memory maps | Result |
|---|---|---|
| `st_1k_4atlas` today | 9,550 -> 62,990 in 3.6 s | **segfault at 4.1 s** |
| `st_500_labels` today | 7,317 -> 63,482 in 8.9 s | **segfault at 9.4 s** |
| demo `hub` today | 5,196 -> 16,245 from 4 to 12 s | still growing |
| `st_1k_4atlas` prototype | 7,729 -> 7,729 | flat, 12 s |
| `st_500_labels` prototype | varies from 6,500 to 11,300 | no trend, 12 s |
| demo `hub`, `ui` prototype | 2,443; 2,396 | flat, 12 s |

The crash is lavapipe reaching Linux's limit of 65,530 memory maps, inside
`vkAllocateDescriptorSets`. On a real driver the same growth uses memory and
time instead; whether it crashes there was not tested.

**Change (as in prototype 01, only this file):**
1. `draw_gpu()` copies vertices and indices into a mapped staging chunk and
   binds the matching GPU buffer at that offset. Nothing is submitted.
2. Before every submit of `cmd_` (`end_frame()`, both the capture and the plain
   path, and `read_gpu_target()`), record one copy pass for all chunks in one
   command buffer and submit it first. SDL_GPU runs submits in order, so the
   frame's draws see the data.
3. Keep the chunks in a ring. The prototype uses 4 frames of 8 MB chunks and no
   fence. **Production code needs either `cycle = true` once per chunk per
   frame, or a fence per frame** (`read_gpu_target()` can submit several times a
   frame).
4. Handle an upload larger than a chunk, release the chunks in the destructor,
   and report them in `publish_backend_memory()` in place of the scratch
   buffers.

`upload_pixels_to_texture()` (513-551) has the same pattern for dynamic textures
(glyph pages, occlusion map, sight window, video): batch these into the same
copy pass.

**Tests:** in `test_sdl3_gpu_renderer.cpp`, draw 500 quads in 500 calls for 30
frames, read the target back, and check the pixels and that a new counter
`gpu_submits` stays at or below 3 per frame. Add that counter to the performance
panel: it would have shown this at once.

### BUG-2 Raised objects are culled at their floor position [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `layer::insert_object_cells()` (`src/scene/layer.cpp:133`) inserts the
sprite's box on the floor. The walk draws it raised by its height
(`lv.lift += placed_height(*obj)`, `genie_ui_renderer.cpp:9118`), but the query
rect (9075-9081) has no margin for height when the view looks north.

**Evidence:** a sprite standing 40 units below the bottom edge at height 100
should show 60 units above that edge, and is not drawn. The same sprite with its
floor point inside the view is (scene `pr_height`). In a game: a flying or
jumping object, or a tall stack, vanishes when its shadow point leaves the
bottom of the screen.

The same omission is in `add_text_cells()` (339), the shadow casters' query
(8970) and picking (2206).

**Change:** let `layer` keep the range of `placed_height()` over its indexed
objects, and extend the query rect by it: `max.y += highest`,
`min.y += min(lowest, 0)`, divided by `ground_squash()` as the turned-view margin
is. Put it in one function that all four callers use. `pose_component::set_z()`
(about line 128) does not mark its object dirty and must do so now.

**Tests:** a layer test for the range, and a render test like the scene above, in
the top-down, isometric and turned views.

### BUG-3 Only 16 lights are used, and which 16 ignores the view [DONE]

**Priority:** P1 **Effort:** S. See LGT-1 for the change.

**Where:** `genie_ui_renderer.cpp:8552`, `if (uniforms.light_count >= kMaxLights)
return;`. The code just above works out whether the light is in view, but only
for a counter.

**Evidence:** a row of barrels under one light. Adding 40 lights 5,000 units away
turns the barrels black: the near light lost its place to lights that light
nothing. The order is that of the object map's keys, not of the Hierarchy: with
16 far lights the near one happened to survive, with 40 it did not. Nothing is logged:
`st_lights64` drops 49 lights silently.

### BUG-4 `--max_fps=0` runs at 1 frame per second [DONE]

**Priority:** P2 **Effort:** S

**Where:** the help text (`app/app_options.cpp:136`) and
`performance_manager.hpp:61` say 0 is uncapped. `genie_server.cpp:50` passes it to
wish's `set_max_fps()` (`server.hpp:118-123`), which raises anything below 1 to 1.

**Change:** in genie, pass a very large value for 0, or let wish accept 0.
**Test:** the effective cap for 0, 1 and 60.

### BUG-5 Thumbnails give up after 240 frames, however short the frames are [DONE]

**Priority:** P2 **Effort:** S

**Where:** `kMaxFramesPerJob` (`src/imgui/thumbnail_generator.cpp:51`). A thumbnail
whose assets are not loaded after 240 frames is marked as failed ("it does not
load") and not tried again until its file changes. At a few hundred frames per
second on a busy machine, 240 frames pass before the loading threads are done.

**Evidence:** `AssetPreviewTest.EveryDemoEffectAndShaderHasItsOwnThumbnail/sdl3_gl`
passes alone but failed in 4 of 6 runs started in parallel, with 1 or 2 of 45
thumbnails missing. With the limit at 24,000 it failed in 0 of 12.

**Change:** give up after a time (for example 10 s) without progress, not after a
number of frames. Making frames faster, as this report proposes, makes the defect
more frequent. Search for other limits counted in frames.
**Test:** the test above under load, or an asset whose load is held back for 1,000
quick frames.

## 5. Draw list, batching and geometry

All in `src/imgui/genie_ui_renderer.cpp` unless another file is named. Split the
file first (CLN-4), or every item here conflicts with the others.

### Target design

REN-1 to REN-4 and GPU-1 are steps towards one design. Keep it in mind while
doing any of them:

```
render_item[]  (kept between frames, updated when an object changes)   REN-3
     | cull, sort by key
     v
frame vertex arena: 4 packed vertices per quad                         REN-4, GPU-1
batch[] {state id, first quad, quad count, texture slots, scissor}     REN-1, REN-2
     | one upload, then one draw per batch, one shared index buffer
     v
backend
```

### REN-1 A batch key allocates twice per quad [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `geometry_batch_key` (5980) holds a `std::vector` of textures and one of
uniform bytes. It is built and passed by value for **every quad**
(`append_geometry_quad()`, 6145; 11 call sites), then compared vector by
vector. `geometry_run` (6008) owns one vertex and one index vector, thrown away
every frame.

**Evidence:** 7,400 heap allocations per frame for 1,000 sprites, 38,000 for 500
sprites with labels (driver included).

**Change:**
- Callers resolve their state once per object, not per quad: `batch_state`
  {pipeline, up to 2 textures, uniform offset and size, scissor index}, trivially
  copyable, compared with `==` on integers. Uniform bytes go to a per-frame byte
  arena and equal consecutive blocks share an offset.
- All vertices go to one `std::vector<geometry_vertex>` kept by the frame
  builder between frames. A run is `{state, first_quad, quad_count}`.
- Drop per-run indices: every quad uses 0, 1, 2, 0, 2, 3, so one static index
  buffer serves all (GPU-1).
- Compute the performance counters (`breaks_*`) from the finished runs, not
  inside the append.

**Tests:** unit tests of the new `geometry_batch` file (CLN-4): same state joins;
each kind of difference breaks; order is kept; no allocation in the second of
two equal frames.

### REN-2 Several textures per batch, and text in the sprite batch [DONE]

**Priority:** P1 **Effort:** M **Risk:** medium (shaders on every backend)
**Needs:** GPU-1; better after REN-1 and CLN-6

**Problem:** consecutive quads share a draw only if they use the same atlas page
and pipeline. In a y-sorted scene neighbours are unrelated objects, so the number
of draws approaches the number of sprites. Every text between two sprites costs
two breaks.

**Evidence:** the prototype (`prototypes/02_multi_texture_gl.patch`):

| Scene | Draws today | Draws | Breaks today |
|---|---|---|---|
| `st_1k_4atlas` | 752 | 2 | 750 texture |
| `st_4k_4atlas` | 3,038 | 2 | 3,036 texture |
| `st_500_labels` | 1,001 | 2 | 999 shader |
| demo `ui` | 19 | 2 | 4 texture, 13 shader |
| demo `hub` | 39 | 2 | 4 texture, 33 shader |

On GL, uploading all vertices once did not help the 4-atlas scene by itself (30.5
to 29.2 ms); merging the draws did (21.8 ms). GL drivers validate state per draw,
so there the number of draws matters more than the number of uploads.

**Change:**
1. The built-in geometry shader declares **16** samplers. A run keeps a table of
   up to 16 textures. Each vertex carries two 4-bit slots, albedo and normal; the
   shared flat normal is a flag, not a slot. The prototype uses 8 fixed pairs,
   which is simpler but wastes slots on images without a normal page.
2. The fragment shader picks the sampler with a `switch` on a `flat` integer.
   GLSL 330 and ES 300 do not allow indexing a sampler array with a varying.
   Sample with `textureLod(..., 0.0)`: every texture has one mip level, and
   derivatives are undefined inside a non-uniform branch.
3. A quad whose texture is not in the table adds it; when the table is full a new
   run starts.
4. **Text:** a mode flag in the vertex selects the glyph branch. Its uniforms
   (`outline_color`, SDF flag, outline width) become a small per-run table of,
   say, 64 entries indexed by the vertex, so differently styled labels share a
   draw. The prototype merges only equal uniforms. Call `fwidth()` before the
   branch.
5. **The aux pass** (9409-9437) redraws the same runs with `textures[0]` only. It
   must use the same table and slots, or motion, depth and mask will sample the
   wrong atlas. The prototype does **not** handle this.
6. Sprites with a custom shader keep their own runs, and join when shader,
   parameters and textures are equal, as today.
7. SDL_GPU needs every declared sampler bound: fill free slots with the white
   texture.

**Limits checked:** 16 is SDL_GPU's maximum per stage
(`MAX_TEXTURE_SAMPLERS_PER_STAGE`) and the minimum that OpenGL ES 3.0 and WebGL2
guarantee for fragment shaders. Texture arrays were considered and rejected:
atlas pages have different sizes.

**Risk:** a 16-way branch per pixel on weak mobile GPUs. Add a setting
(`render.batch_textures`, default 16, 1 = today's behaviour) and measure on a
phone before choosing its default there.

**Tests:** both backends: checkerboard of quads from 20 textures, compare pixels
with the setting at 1 and 16, and check the draw counts; sprites and two
differently outlined labels interleaved; a motion-blur camera over two atlases
(the aux pass). `tests/test_demo_lighting.cpp` must not change.

### REN-3 Keep a flat render list; stop reading objects per frame [DONE]

**Priority:** P1 **Effort:** L **Risk:** medium **Needs:** CPU-5 first (cheaper,
gives much of the gain)

**Problem:** after the prototypes, 4,000 visible sprites still cost 17 ms to build
and 9 ms to sort: about 6.5 us per sprite. The walk (9110-9390) resolves every
visible object from its `bison::dynamic` fields each frame, though most did not
change. Per sprite: a `VideoComponent` lookup, a `TilemapComponent` lookup and
transform in `placed_height()`, a `SpriteComponent` lookup with a `dynamic_cast`,
`shown_image()`, the atlas image by path, `draw_transform()` two or three times,
the UI clip lookup, and `facing_north()` for each corner.

**Evidence:** profile of `st_4k_1atlas`, share of the render thread:
`object::find_component()` 36% inclusive, the hash table behind
`dynamic::findField()` 25% by itself, `placed_height()` 12%, `group_key()` 14%.

**Change:** each layer keeps an array of plain structs, one per sprite cell,
parallel to its quad-tree entries:

```
struct render_item {
  vec2 corners[4];      // world space, as sprite_component::cell_piece()
  vec2 feet;            // sort point and ground anchor
  float height;         // placed_height(): culling, lift
  float emissive;
  rect uv; ...          // of the image for each facing the views need
  uint32_t tint;        // RGBA8
  texture_ref albedo, normal;
  uint16_t flags;       // flat, mirrored, casts/receives shadow, custom shader,
                        // video, has UI clip: the last three take the slow path
  object* obj;
};
```

- **Invalidation exists already:** `mark_owner_dirty()` puts an object in the
  layer's `dirty_objects_` for the quad tree. Rebuild its items in the same
  place. Things that change the picture without marking the object today must
  start to: frame changes of animated sprites, tint, emissive, `set_z()`, the
  image or shader, sight alpha, visibility of a parent, an asset finishing or
  reloading (`atlas_asset::generation()` exists; AST-3 gives it to the others).
- The walk becomes: query, copy sort keys, sort, transform four corners by the
  view, write vertices. No lookups.
- The draw loop, the shadow caster collection (8975) and picking then read the
  same items. Today each resolves surfaces itself; with shadows on, the layer is
  queried and resolved twice.
- Heading and pitch only affect the last step and the choice of image per facing.

**Target:** under 0.5 us per visible sprite, nothing for a still, off-screen one.

**Tests:** for each property listed above: change it, draw one frame, and compare
with a build of the list from nothing. Add a debug check that rebuilds all items
and asserts equality, on in tests. `genie_bench_sprites` for the numbers.

### REN-4 Vertices of 56 bytes, 14 floats [DONE]

**Priority:** P2 **Effort:** S **Risk:** low **Needs:** REN-2 (same shaders)

`geometry_vertex` (5950) stores as floats what needs a few bits: `upright`,
`normal_x`, `normal_y`, `emissive`, a tint of four floats. A layout of 28 bytes:
position 2 x f32, clip w f32, uv 2 x unorm16, tint RGBA8, height f16 with emissive
unorm8, flags 16 bits (normal signs and turn, upright code, text mode) and slots
8 bits. Check that unorm16 uvs hold half a texel at the largest page (4096: 16
steps per texel, enough). `gpu_vertex_attr::format` (`deferred_renderer.hpp`)
needs `ushort2_norm`, `ubyte4_norm` and `uint1`; all exist in SDL_GPU and GLES 3.0.

`aux_vertex` (6031) repeats position, uv and alpha: bind the geometry vertices plus
a second stream with only velocity, depth and mask.

### REN-5 Every visible text is laid out every frame [DONE]

**Priority:** P2 **Effort:** M **Risk:** low

`append_text_quads()` (6429) runs `text::layout_text()` for each visible text, with
its allocations, then rebuilds the text pipeline description (GPU-2) and a
uniform vector. `measure_ui_text()` (6531) and `measure_ui_string()` (6557) lay the
same strings out again for the UI.

**Change:** cache `laid_glyph`s in the `text_component`: key = shown string, font
asset and generation, size, box, alignment, overflow, spacing, `pixel_size`. Drop
the result when the font's glyph atlas is rebuilt. Let the UI measure use the same
cache. `add_text_cells()` (339) tests every text of the layer against the view:
insert texts in the quad tree like sprites.

**Tests:** a counter of layouts: zero in the second frame of an unchanged text, one
after changing each key part; glyph atlas rebuild.

### REN-6 Tilemaps rebuild their visible tiles every frame [DISCARDED]

**Priority:** P2 **Effort:** M **Risk:** medium

**Discarded** (2026-12-27, D7): about 1,000 visible tiles cost 0.35 ms of
geometry build, and the cache adds a key that every change to a tile's picture
would have to reach. The finding is kept below.

`visible_tiles()` (`src/scene/tilemap_draw.cpp:242`) collects, places and sorts all
visible tiles of a map each frame, and `append_tile_quads()` turns them into quads
one by one. A full screen of 16-pixel tiles is some 3,600 tiles per layer. The
spatial index already works in chunks.

**Change:** keep finished world-space quads per chunk, with the map's revision and
the heading as the key, and only transform and append them. Animated tiles stay
outside the cache or change only their uvs. Ambient-occlusion bands belong to the
cached quads. Maps on `YSort` layers are drawn tile by tile in sort order: cache
the per-tile result there, not the order.

Not measured with a large map: the demo maps draw at most 83 cells. **Add a stress
scene first** (a 256 x 256 map, zoomed out).

### REN-7 Particles are copied and sorted per emitter per frame [DONE]

**Priority:** P3 **Effort:** S

`append_emitter_particle_quads()` (6590) copies the live particles, `stable_sort`s
them by age and resolves the atlas image for each one. 4,923 particles cost about
2 ms and 10 MB of allocations per frame. Particles are born in order: keep them in
a ring so they are sorted already, resolve each image once per frame number, and
write vertices directly. `add_emitter_cells()` (324) adds every emitter of the layer,
wherever it is: keep a bounds rect per emitter while simulating, and cull with it.

### REN-8 Look back for a compatible run [TODO]

**Left:** all of it, if measurements of a real game ask for it.

**Priority:** P3 **Effort:** S **Needs:** REN-2

When a quad cannot join the last run, it may join an earlier one if it overlaps
none of the quads drawn since. After REN-2 only custom shaders, UI masks and more
than 16 textures still break runs, so do this only if measurements of a real game
ask for it. Bound the search (4 runs, one bounding box each).

### REN-9 Picking tests the whole screen [DONE]

**Priority:** P2 **Effort:** S **Risk:** low

`find_object_at_point()` (2140) queries one point only when `tilted` is false. Since
the scene grid (spec 56), `level_height` is the cell size, 32 by default, so
`tilted` (2179) is **always true**: each pick queries, expands and sorts everything
visible. While a script listens for pointer events, `publish_pointer_events()`
(2372) does this **every frame** the mouse is over the view.

**Change:** expand the query rect from the point by what can reach it: sprite
heights are in the culling boxes already, so the height range of BUG-2 and the
tilt margin are enough. Apply the caller's `accept` before the costly tests.
`sample_texture_alpha()` (1988) keeps a decoded RGBA copy of every image ever
clicked, for ever: keep alpha only, one bit per pixel, and bound the cache.
`hovered_by_view` (2374) is keyed by raw pointers.

**Tests:** the existing picking tests, plus a counter of candidates in a scene of
1,000 sprites.

## 6. Render backends, shaders and passes

### GPU-1 An interface for one upload and many draws [DONE]

**Priority:** P1 **Effort:** M **Risk:** medium **Decided:** D1, yes

BUG-1's fix stays inside `sdl3_gpu_renderer.cpp`, because `draw_gpu()` takes
vertex and index pointers per call. The lasting form belongs in
`deferred_capable_renderer` (`src/render/deferred_renderer.hpp`):

```cpp
/// Uploads this frame's geometry; valid until end_frame(). Before the passes.
virtual geometry_buffer upload_geometry(std::span<const std::byte> vertices,
    uint32_t stride) = 0;
/// Draws whole quads of @p buffer with the shared quad index buffer.
virtual void draw_quads(const quad_batch& batch) = 0;
```

`quad_batch` has the pipeline, a `std::span<const ImTextureID>`, a uniform span, the
first quad and the count. `draw_gpu()` stays for full-screen passes and tests.

- **Index buffer:** one static buffer of 32-bit indices, grown when needed.
  32-bit indices are core in GLES 3.0. This removes `kMaxQuadsPerBatch` (6017)
  and the need for a base vertex, which GLES 3.0 lacks.
- **`sdl3_gpu`:** one transfer buffer and one GPU buffer, both cycled once per
  frame, one copy pass.
- **`sdl3_gl`:** one `glBufferData` (orphan) per frame. Today `draw_gpu()` (873-951)
  respecifies the vertex, index and uniform buffers on every draw.
- Shadow stamps (`shadow_pass.cpp`) and the aux pass use the same calls.

### GPU-2 Pipeline descriptions are rebuilt and hashed byte by byte [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

`create_gpu_pipeline()` (`sdl3_gpu_renderer.cpp:782`, `sdl3_gl_renderer.cpp:776`)
finds its cache entry by an FNV-1a hash over the full SPIR-V or GLSL text. Before
that the caller builds a `gpu_pipeline_desc`, which copies the shader sources into
`std::string`s. This happens every frame for each built-in pass, for **every
visible text** (6480) and for **every sprite with a custom shader** (9285). Once
any shader has failed, `try_create_pipeline()` (`src/imgui/pipeline_guard.cpp`) hashes
it a second time.

The key is also the hash alone: two descriptions with the same 64-bit hash would
share a pipeline. Unlikely, but nothing checks it.

**Change:** a small `pipeline_library` owned by the renderer. Built-in pipelines are
looked up by enum (geometry, text, aux, lighting by format and target count, ...)
and created on first use. A `shader_asset` stores its `gpu_pipeline_id` with its
generation. Descriptions hold `std::string_view`s to static sources. The same
builder replaces about 8 copies of the `#if GPU / GL` block (CLN-5).

**Tests:** `create_gpu_pipeline()` calls per frame are zero after the first frame;
a shader reload makes a new pipeline; a failing one is reported once.

### GPU-3 GL state is set again for every draw [DONE]

**Priority:** P2 **Effort:** S **Risk:** low

`draw_gpu()` calls `glUseProgram`, binds the vertex array, sets four
`glTexParameteri` per texture, `glUniform1i` per sampler, the uniform buffer, and the
blend and depth state on each draw. `filter_of()` is a hash lookup per texture.

**Change:** remember the current program, buffers, textures and blend, and skip
equal ones; invalidate after ImGui draws. Use **sampler objects** (GL 3.3, GLES 3.0)
instead of changing texture parameters. Set sampler uniforms once after linking.
`sdl3_gpu_renderer::draw_gpu()` likewise allocates a vector of sampler bindings and
rebinds pipeline and buffers each time. After REN-2 this matters for few draws,
which is why it is P2.

### GPU-4 The lighting shader does all its work for every pixel [DONE]

**Priority:** P2 **Effort:** M **Risk:** medium **Needs:** CLN-6

`src/imgui/shaders/lighting.frag.glsl` loops over all lights for every pixel of the
screen, also where nothing is drawn, where the surface is unlit, and where the
light does not reach. A soft occluded light costs 5 search samples plus up to 13
filter taps of two fetches each.

**Evidence:** 16 lights add 25 ms to a 17 ms frame here (software; the ratio, not
the time, carries over).

**Change, in this order:**
1. **Out of range:** skip a point light when both its attenuation, from
   `frag_pos`, and its illumination level, from `ground_point`, are zero. The two
   points differ on upright sprites: test both. Do it before the shadow and
   occlusion lookups.
2. **Nothing to light:** when `coverage == 0`, or `emissive == 1`, skip the loop,
   but **only if the pass writes one target**. `out_light` and `out_sight` are used
   for uncovered pixels too. Make it a compile-time variant of the shader, chosen
   by `lit_count`.
3. **Debug views** (4 branches) move to their own variant.
4. **Light tiles** when LGT-5 is wanted.

**Tests:** the lighting demos on both backends must stay pixel-identical; a scene
with one tall sprite at the edge of a light's range for the two-point rule.

### GPU-5 Passes that can shrink or merge [DONE]

**Priority:** P2 **Effort:** M

- **Overlay layers** (9501-9524) get a second full G-buffer and a second lighting
  pass over the whole screen with all 16 lights, usually for a HUD that is unlit.
  When every quad of the overlay runs is emissive, draw them straight into the
  lit target.
- **The aux pass** submits all geometry again. SDL_GPU and GLES 3.0 both allow
  at least 4 colour targets, so motion/depth/mask cannot all join the 3-target
  G-buffer. Pack the third target ("facing": 3 used channels) or accept the pass;
  after REN-2 it is one draw, so this is optional.
- **Only ambient light** or no light at all: the lighting pass still loops. A
  variant without lights would do for menus.
- `begin_gpu_pass()` allocates vectors on each call in both backends (GL: 708).
- `src/imgui/post_processing.cpp` and `src/render/post_chain.cpp` plan the chain and
  rebuild its pipeline descriptions every frame: keep the plan until the effect
  list, the size or a shader changes (`post_generation` exists).

## 7. Per-frame CPU work and the object model

CPU-1 to CPU-4 share one cause: a question about the whole scene ("which objects
have this id?", "which have scripts?") is answered again every frame. The scene
already knows when the answer can change: `scene::component_generation()`
(`src/scene/scene.cpp:217`) changes when an object or component is added, removed or
moved to another layer.

### CPU-1 The id index is rebuilt three times per frame [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `scene::reindex_objects()` (`scene.cpp:228`) clears a map and walks every
object. `ui_manager` calls it in `update_bindings()` (`src/game_ui/ui_manager.cpp:475`)
and `sync_panels()` (583); the latter runs from `process_input()` and from
`layout()`. All of this happens in scenes with no UI at all.

**Evidence:** 43% of the render thread with 20,000 objects.

**Change:**
1. `ui_manager` returns at once when the scene has no canvas, panel or binding.
2. `scene` keeps the index right as objects come and go: `index_subtree()` and
   `unindex_subtree()` exist and cover spawning. Call them wherever an object is
   linked or unlinked, then delete the calls in `ui_manager` and most of those in
   `src/editor` and `src/server`.
3. Until step 2 is done, rebuild only when `component_generation()` changed (the
   prototype does this). Store the last generation in the scene: see the
   `UiSliderTest` failures in section 2.3.

Step 3 needs one check: an object without components that changes its id, or a
`children` collection edited without going through `object`, does not change the
generation.

**Tests:** find by id after spawn, destroy, reparent, layer move, undo and redo,
prefab update, scene reload; a counter shows no rebuild in an idle frame.

### CPU-2 Every sprite of every scene is synchronized each frame [DONE]

**Priority:** P1 **Effort:** M **Risk:** medium

**Where:** `sync_scene_image_pivots()` (`genie_ui_renderer.cpp:7568`) runs
`localize_mesh_images()` and `sync_image_pivots()` (`src/imgui/image_pivot_sync.cpp:21`)
over all sprites of **all loaded scenes**, twice when paused. It resolves the shown
image, and sets pivot, metrics, pieces, occluder polygon and view bounds, almost
always to the values they have. It sits outside every timing scope, so the panel
shows it as "Other".

**Evidence:** 30% of the render thread with 20,000 objects; `other` falls from 29 ms
to 0.2 ms when it is skipped.

**Change:** process a list of changed sprites. A sprite enters it when created or
loaded; when its image, atlas, size mode, facing, animation frame or animated
sibling changes; when its atlas loads or reloads; and when the language changes
(all sprites with a localized image). Give the work its own `perf::scope`.

**The prototype is not a solution here:** it stops 120 frames after the last
structural change and would miss a late atlas load, a new facing or an animation.
It only measures the cost.

**Tests:** one per trigger above, comparing pivot, metrics and occluder with a full
synchronization; an idle scene processes no sprites.

### CPU-3 The scene is walked for scripts every tick [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `script_runtime::reconcile()` (`src/scripting/script_runtime.cpp:1449`) calls
`walk_scenes()` (1420), which rebuilds `objects` and `object_order` for every object of
the active and the global scene. For a script it does `findField` twice and a
`dynamic_cast` per object; without scripts, too.

**Evidence:** 22% of the render thread with 20,000 objects and no script.

**Change:** walk only when `component_generation()` of the two scenes changed (the
prototype), and iterate `for_each_component<script_component>()` instead of the tree.
`objects` and `object_order` serve lookups by id: use the scene's index (CPU-1).
**Not covered by the generation, and not handled in the prototype:** a script slot
added to or changed in an existing `ScriptComponent`, and a script file reload.
Keep comparing the slots of known script components each tick, which costs only
the number of scripts.

`tick()` (1824) also builds a set of 13 channels each call and looks callbacks up by
string per instance: make the set static and store a bit mask of defined callbacks
per instance when the class loads.

**Tests:** the scripting suite, plus: slot added at run time, slot replaced, object
spawned and destroyed inside a callback, scene switch, script reload.

### CPU-4 Index order sorts all top-level objects each frame [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `sort_cells()` (`src/scene/sort_order.cpp:131`) in `Index` mode calls
`ordered_entries()` (27), which collects **all** top-level objects of the layer and
`stable_sort`s them with two `get_as("sibling_order")` lookups per comparison.

**Evidence:** `cull_sort` takes 22.2 ms with 20,000 objects against 2.1 ms in YSort.
Cached: 1.9 ms.

**Change:** keep each top-level object's rank in the layer, rebuilt when the
structure or any `sibling_order` changes. The prototype keys the cache on
`component_generation()` alone and fails a test for it: **writes to
`sibling_order` must refresh the order too**, for example through a setter (the
editor and that test write the field directly today). `sort_cells()` also uses three hash maps and a
`std::unordered_map` per group: with REN-3, sort an array of 64-bit keys.

**Tests:** reorder siblings in the Hierarchy, undo, spawn, and compare with a full
sort; `genie_bench_sprites`.

### CPU-5 `find_component()` is a hash lookup and a cast on the hot path [DONE]

**Priority:** P1 **Effort:** S **Risk:** low

**Where:** `object::find_component()` (`src/scene/object.cpp:103`). When the component is
missing it may also scan all components for an alias. The walk asks up to five
times per sprite, mostly for components that are not there (Video, Tilemap,
Occluder).

**Evidence:** 36% of the render thread with 4,000 visible sprites.

**Change:** `object` caches raw pointers to the components used per frame (pose,
sprite, animated sprite, text, tilemap, emitter, occluder, video), including "not
there". `set_component()` and `remove_component()` already are the only two ways in,
apart from deserialization: clear the cache in all three. Add typed accessors
(`obj.sprite()`), as wish recommends for hot fields (`cached_field_or<T>()` in its
`CLAUDE.md`). Then `placed_height()` (`tilemap_component.cpp:1077`) is two pointer tests
instead of 12% of the frame.

**Tests:** add, replace, remove and load each kind; an alias subclass; a copied object
must not inherit the pointers.

### CPU-6 An object with a pose and a sprite takes about 22 KB [DONE]

**Priority:** P2 **Effort:** L **Risk:** high **Decided:** D3, option 1 only

**Evidence:** 19,000 more objects add 405 MB of anonymous memory: 21.9 KB each.
`sizeof`: `dynamic` 232, `object` 304, `pose_component` 328, `sprite_component` 1,048,
`field` 72. The rest is fields: about 40 declared per such object. Each is a
`std::map` node with a 72-byte field, 24 of them for a vector of attributes that is
normally shared from the prototype, **and** an entry in a second hash map
(`fields_` and `field_lookup_`, `bison_object.hpp:1799-1816`). `position` is a heap-allocated `vector<float>`.

**Options, cheapest first:**
1. genie only: store `position` and `scale` as plain floats behind the field adaptors;
   shrink `sprite_component` (1,048 bytes) by moving pieces, borders and direction
   sets, which most sprites do not use, behind one pointer.
2. bison, **not approved (D3)**: no `field_lookup_` below 16 fields (scan the keys);
   attributes behind one shared pointer (72 to 56 bytes per field).
3. bison, **not approved (D3)**: an instance keeps only fields that differ from its
   class prototype and reads the rest from it. The largest gain, and it changes
   semantics that `findField()` callers rely on.

Any bison change must keep `field*` stable: wish and genie cache these pointers.

**Tests:** a memory check in `tests/bench` (bytes per object for 10,000 sprites), so
the number is tracked.

### CPU-7 Configuration is read by string while rendering [DONE]

**Priority:** P2 **Effort:** S

`genie::config::get_as("render....")` splits the key and allocates a string per part.
`render_viewport_deferred()` does this nine times per viewport per frame (8507, 8520,
8527, 8528, 8530, 8827, 8828, 9447, 9450) and `update_session()` for
`loading.budget_ms`. Read them into a `render_settings` struct, refreshed when the
configuration changes (add a revision counter to `config`).

### CPU-8 Smaller per-frame costs [DONE]

**Priority:** P2 **Effort:** S each

| Where | Problem | Change |
|---|---|---|
| `event_manager::dispatch()` (`src/events/event_manager.cpp:91`) | copies the whole subscriber map, handlers included, whenever one event matched | keep it in a `shared_ptr<const map>`, replaced on subscribe |
| `property_animation_manager` | `asset_manager::load()` by path per playing object per frame | keep the asset pointer |
| `asset_manager::load()` (`asset_manager.cpp:50`) | resolves the path on disk rules and takes the write lock even for a hit | look up by the given path under a read lock first |
| `layer::remove_subtree_components()` (`layer.cpp:251`) | a linear `remove_if` over all components of the kind, per component removed: destroying n objects is O(n^2) | store each component's index, swap with the last |
| `mark_owner_dirty()` | two `dynamic_pointer_cast`s per moved object | keep a raw layer pointer in the object |
| `render_viewport_deferred()` | a stack frame over 12 KB, which also cuts off profilers' call stacks | goes away with CLN-4 |

`remove_subtree_components()` must keep the component order if anything relies on it:
the light order (BUG-3) does today.

### CPU-9 The session is locked while it renders [TODO]

**Left:** all of it; it needs REN-3.

**Priority:** P3 **Effort:** L

The render thread holds the session's write lock for the whole tick and draw, so
RMI and MCP calls wait up to a frame, and simulation and rendering cannot
overlap. With REN-3 the draw needs only the render list: copy what changed under
the lock, release it, then build and submit. Do not start this before REN-3.

## 8. Lights and shadows; assets and memory

### LGT-1 Choose lights by relevance [DONE]

**Priority:** P1 **Effort:** S **Risk:** low **Decided:** D2, drop the weakest

Fixes BUG-3. **Where:** `genie_ui_renderer.cpp:8537-8685`.

**Change:**
1. Collect candidates: visible, and in view. The in-view test at 8543-8550 is there;
   use it for every light. A light that casts shadows or drives sight counts as in
   view by the same range.
2. Above `kMaxLights`, rank them: ambient lights first (better: add all ambient lights
   into one entry, they need no slot each), then directional, then point lights by
   intensity x luminance x covered view area. Break ties by object id, and prefer
   lights chosen in the last frame by a small margin so that lights do not flicker.
3. Prepare occlusion edges and shadow candidates only for chosen lights.
4. Count dropped lights in the performance panel, with an advice entry, as for the
   shadow limit.

**Tests:** the scene of BUG-3 with 100 far lights equals the scene without them, pixel
by pixel; 20 lights in view keep the 16 strongest; the selection is stable while
the camera moves slowly.

### LGT-2 Shadow stamps cost casters x lights x receivers [DONE]

**Priority:** P1 **Effort:** M **Risk:** medium

**Where:** `render_shadow_pass()`, `src/imgui/shadow_pass.cpp:398-660`. For every
upright receiver, light and caster in reach, `emit_caster()` allocates its rows,
projects the caster strip by strip, and only then compares bounds.

**Evidence:** 46 ms for 4 lights and 500 sprites.
`shadow::project_to_card_plane()` alone is 38% of the thread.

**Change:**
1. **Reject before projecting.** Per light, compute each caster's ground shadow bounds
   once and put them in a grid. A receiver asks for the shadows that touch its feet
   line (widened by the caster's width). A caster on the far side of the receiver
   from the light can never fall on it: test the sign first.
2. Reuse one rows buffer and build the texture list once per caster.
3. **Batches:** erase (blend `Erase`) and receive (blend `Max`) alternate, so nearly every
   receiver breaks twice. Stamps only cover their own receiver, so for a group of
   receivers whose bounds do not overlap, all erases can be drawn first and all
   stamps after. Add the texture slots of REN-2.
4. Keep ground stamps between frames for casters and lights that did not move.
5. `shadow_vertex` is 64 bytes with an unused `pad_w`.
6. The counter `draw_calls` adds `stamps + erases` (`genie_ui_renderer.cpp:9455`), not
   draws: 1,580 for `st_shadow4`. Count flushes.

**Target:** under 3 ms of CPU for `st_shadow4`.
**Tests:** pixel-identical shadow demos, `st_shadow4` compared before and after.

### LGT-3 Occluders are scanned per light [DONE]

**Priority:** P2 **Effort:** S

`gather_occluder_edges()` (`src/scene/occluder_index.cpp:107`) turns **every** occluder of
the layer into world edges and then keeps those in reach, once per light;
`gather_slice_occluder_edges()` (119) and the editor overlay do the same, and
`src/vision/vision_manager.cpp` collects eyes, lights and edges again per query, with a
row cache of its own. **Change:** a real index: world edges per occluder, cached until
it moves, in a quad tree or a grid; one instance per layer shared by lights, sight
and overlay.

### LGT-4 The occlusion map and the sight window [DONE]

**Priority:** P2 **Effort:** S

- `build_occlusion_rows()` (`src/imgui/occlusion_pass.cpp:146`) caches a row by its
  **position in the list**. When the first light changes slot or drops out, all rows
  after it are rebuilt. Key the cache by light id. This matters more with LGT-1,
  which reorders lights.
- A change to one row uploads the whole texture: upload rows (`update_dynamic_texture`
  needs a rect).
- Edges are gathered and hashed each frame to find that nothing changed: use the
  revisions of LGT-3.
- `sight_pass.cpp` fills a window of up to 512 x 512 texels on the CPU and uploads it:
  measure in a fog-of-war scene; keep the last result while viewers, map and camera
  stand still.

### LGT-5 More than 16 lights [TODO]

**Left:** all of it, when a game needs it (D2).

**Priority:** P3 **Effort:** L **Decided:** D2, not now

After LGT-1, a level with many visible lights still shows 16. Two known ways: light
quads (one additive quad per light, clipped to its range, cheap where lights are
small) or screen tiles with a list of lights each (keeps one pass). Light quads fit
this renderer: they use the batching of REN-2, and the G-buffer has all they need.
Occlusion and the 4 shadow channels keep their limits. Decide when a game needs it.

### AST-1 Textures are decoded twice when a scene loads [DONE]

**Priority:** P2 **Effort:** S

`texture_asset::load_contents()` (`src/assets/texture_asset.cpp:19-31`) decodes the
image to check it and throws the pixels away; `scene_loader` (`src/loading/scene_loader.cpp:166`)
decodes it again to upload it. Check the header with `stbi_info_from_memory()`
instead. All decoded images of a loading scene also stay in memory until uploaded:
bound the queue between decoding and upload, for example to 64 MB.

The render thread still decodes on first use (`sdl3_gpu_renderer.cpp:474`), for images
set by scripts and spawned prefabs: a hitch. Return the white texture and load in
the background, as `scene_loader` does.

### AST-2 Textures are never released [DONE]

**Priority:** P2 **Effort:** M **Decided:** D6, yes

`texture_cache_` in both backends only grows; an entry goes away when its file changes.
`asset_manager::unload()` (178) drops the asset, not its texture. Over a game with many
scenes, GPU memory becomes the sum of all. **Change:** record the frame of last use per
texture, and release what the active and preloaded scenes do not list and nothing
has used for some seconds, or when over a budget (`perf.texture_budget_mb` exists
for advice). Never within a frame: runs hold texture ids. Add a setting that keeps
all textures (D6).

**Tests:** switch between two scenes with different atlases 10 times and check that
resident texture memory stays bounded and that both draw correctly.

### AST-3 Reading an asset while it reloads [DONE]

**Priority:** P2 **Effort:** M **Risk:** medium

`load_contents()` writes under `asset::write_lock()`, but most readers take no lock.
`atlas_asset` publishes a finished first load through an atomic `generation()`
(spec 64), but a **reload** replaces its image table under readers. `font_asset`,
`sound_asset` and `video_asset` have neither. **Change:** load into a new immutable
content object and swap a `std::shared_ptr<const content>` at the start of a frame,
with a generation on the base class. Readers keep the pointer for the frame. REN-3,
REN-5 and CPU-2 need that generation to know when to refresh.

**Tests:** under ThreadSanitizer: reload an atlas and a font in a loop while drawing.

### AST-4 One thread per asset [DONE]

**Priority:** P2 **Effort:** S

`asset_manager::load()` starts a `std::async` thread for every miss
(`asset_manager.cpp:90`): a scene that names 500 sounds starts 500 threads.
`scene_loader` has bounded workers: share one pool.

### AST-5 Compressed textures and mip levels [TODO]

**Left:** all of it, not before a game runs out of memory.

**Priority:** P3 **Effort:** L

All textures are RGBA8 with one level. Block compression (BC7, ASTC, ETC2) would cut
texture memory to a quarter but hurts pixel art and needs a format per platform;
normal maps in two channels (RG8) halve them without loss, since the lighting shader
rebuilds z. Mip levels matter only for scenes zoomed far out. Not worth starting
before a game runs out of memory. If mip levels are added, revisit the explicit
`textureLod()` of REN-2.

## 9. Dead code and simplification

"No caller" below means: no use in `src`, `app`, `tools`, `projects` or any
test, checked by name and then by hand (declaration and definition only).

### CLN-1 Remove members and functions with no caller [DONE]

**Priority:** P2 **Effort:** S **Risk:** low

| Symbol | Where |
|---|---|
| `asset_window::set_reveal_enabled()` and `reveal_enabled_` (always true) | `src/editor/asset_window.hpp:145,250`, `.cpp:646,667` |
| `inspector_window::set_external_opener()` (a test seam no test uses) | `src/editor/inspector_window.hpp:149`, `.cpp:278` |
| `sketch_tool::keep_tool()`, `set_keep_tool()`, `set_rounded_corners()`; `keep_tool_` is then a constant `true` | `src/editor/sketch_tool.hpp:97-99,170` |
| `occlusion_state_count()`, `post_state_count()` | `src/imgui/occlusion_pass.hpp:84`, `src/imgui/post_processing.hpp:142` |
| `parse_action_map()` (single map), `is_valid_gesture_type()` | `src/input/input_config.hpp:30`, `src/input/input_controls.hpp:49` |
| `localization_manager::set_index_path()` | `src/i18n/localization_manager.hpp:152` |
| `save_manager::add_play_time()` | `src/persistence/save_manager.hpp:240` |
| `package_writer::temp_file()` | `src/packaging/package_archive.hpp:146` |
| `script_vm::set_import_resolver()` | `src/scripting/script_vm.hpp:102` |
| `sketch_symbol_roots()`, `sketch_symbols_clear()` | `src/sketch/sketch_symbols.hpp:30,48` |
| `occluder_component::image_occluder()` | `src/scene/occluder_component.hpp:75` |
| `network_manager::sim_tick()`, `loopback_hub::unreliable_delivered()` | `src/net/network_manager.hpp:201`, `src/net/loopback_driver.hpp:69` |
| `physics_manager::debug_body_position()`, `debug_body_rotation()` | `src/physics/physics_manager.hpp:245,250` |
| `audio_manager::debug_ui_sound_count()` | `src/audio/audio_manager.hpp:200` |
| `atlas_asset::direction_sets()` | `src/assets/atlas_asset.hpp:252` |
| `render_color_thumbnail()` (left from materials, removed by spec 42) | `src/toolchains/thumbnail.hpp:30` |
| `prelude_line_count()` | `src/render/post_shader_prelude.hpp:131` |
| free function `tile_sort_point()` (callers use `tilemap_places::sort_point()`); repoint the comments that name it | `src/scene/tilemap_draw.hpp:174`, `sort_order.hpp:98` |

Unused parameters and leftovers: `(void)owner` in
`src/scene/occluder_index.cpp:101`, `(void)pass` in
`src/render/post_chain.cpp:143`, `(void)listener_count` in
`src/audio/audio_manager.cpp:685`, `(void)bias` and the write-only
`seen_keys` in `src/imgui/occlusion_pass.cpp`, `spv_frag` of
`stamp_pipeline_desc()` and `shadow_vertex::pad_w` in
`src/imgui/shadow_pass.cpp`.

**Tests:** the build and the existing suites. A symbol that looks like a
missing feature (`add_play_time()`, `set_index_path()`) is worth a look at its
spec before deleting: the spec may promise it.

### CLN-2 Functions only tests call [TODO]

**Left:** all of it; the functions are kept for now.

**Priority:** P3 **Effort:** S

Not urgent, and several are legitimate test hooks. These are production API
that production does not use, so either production should use them or they
should move to the test files: `sprite_component::shadow_card_height()`,
`current_image_name()`, `current_atlas_path()`, `set_frame_image()`,
`tile_grid::render_order()`, `occlusion_map.hpp`'s `append_open()`,
`decode_texel()` and `directional_visibility()`,
`shadow_projection.hpp`'s `shadow_bounds()`, `ramp_side()`,
`parse_action_maps_json()` / `_yaml()`, `atlas_from_json()`,
`shader_from_json()`.

### CLN-3 The SIMD batch math API has no production user [DONE]

**Priority:** P2 **Effort:** S **Decided:** D4, delete

`add_batch`, `sub_batch`, `scale_batch`, `dot_batch`, `length_batch`,
`normalize_batch` (`src/math/vec2.hpp:98-190`), `intersects_batch`,
`contains_batch`, `intersect_ray_batch` (`src/math/rect.hpp:78-138`),
`apply_batch`, `apply_vector_batch`, `transform_rect_batch`
(`src/math/transform2d.hpp:84-114`), `simd_config.hpp` and the
`genie_math_tests_scalar_fallback` target exist only for their own tests. A
comment in `genie_ui_renderer.cpp:2116` still says picking uses
`contains_batch()`.

**Change:** delete them and spec 02's "SIMD policy" section. The hot
loops of this engine are dominated by hash lookups, allocations and API calls,
not by arithmetic; once the render list of REN-3 is a flat array, compilers
vectorize it without hand-written intrinsics.

### CLN-4 Split `genie_ui_renderer.cpp` [DONE]

**Priority:** P1 (do it before the REN work) **Effort:** M **Risk:** low if moved verbatim

9,817 lines; `render_viewport_deferred()` alone is about 1,600
(`:8174-9797`). It holds unrelated jobs, and every render change conflicts in
it. Suggested files, moved without behaviour changes, one commit each:

| New file | Content today (lines) |
|---|---|
| `src/server/session_tick.cpp` | `update_session()`, `sync_scene_image_pivots()`, `publish_session_counters()` (7568-7965). It is the main loop, not rendering, and the player needs it without an editor |
| `src/imgui/viewport_picking.cpp` | `sample_texture_alpha()` to the pointer events (1962-2430) |
| `src/imgui/scene_overlays.cpp`, `tile_tools.cpp`, `sketch_overlay.cpp`, `curve_overlay.cpp` | gizmo (340-1945), tile tools (2735-4050), curve editor (4435-), sketch (4907-5290); all editor only, so whole files leave the player build instead of `#ifndef` blocks |
| `src/render/geometry_batch.{hpp,cpp}` | `geometry_vertex`, batch key, runs, `append_geometry_quad()`, `draw_geometry_runs()` (5944-6200). No ImGui dependency, so testable alone |
| `src/render/text_quads.cpp`, `tile_quads.cpp`, `particle_quads.cpp` | the quad emitters (6200-7150) |
| `src/render/frame_lights.cpp` | light collection and packing (8492-8685) |
| `src/render/viewport_passes.cpp` | the pass sequence (9400-9620) |

Replace the mutable draw globals (`g_offscreen`, `g_clip`, `g_sight_alpha`,
`g_aux`, `g_stats`, `g_tile_focus`, `g_tile_edges`) with one `frame_builder`
object passed by reference. They are set and cleared by scope guards today,
which hides the data flow and blocks building layers in parallel.

### CLN-5 One implementation of each repeated helper [DONE]

**Priority:** P2 **Effort:** S

- `inverse_of(transform2d)`, the full-screen quad vertices and struct:
  `genie_ui_renderer.cpp`, `shadow_pass.cpp`, `post_processing.cpp`.
  `transform2d::inverse()` already exists and picking uses it.
- FNV/mix hashes: `sdl3_gpu_renderer.cpp:69`, the GL backend,
  `pipeline_guard.cpp:15`, `occlusion_pass.cpp`, `tilemap_draw.cpp`,
  `scene.cpp`. Make one `src/core/hash.hpp`.
- The `#if GPU / GL` pipeline-description builder: about 8 copies. See GPU-2.
- Per-viewport state kept in process-wide `static` maps with "forget" hooks
  (post, occlusion, sight, `gpu_fonts()`, `hovered_by_view`): make them members
  of one `viewport_render_state` owned by the renderer. Raw-pointer keys then
  disappear with their owner.

### CLN-6 Hand-copied shaders [DONE]

**Priority:** P2 **Effort:** M

Every built-in shader exists twice: GLSL 450 in `src/imgui/shaders/` and a
GLSL 330 / ES 300 copy in `src/render/gl_gbuffer_shaders.hpp` (612 lines) and
`post_builtin_shaders.hpp`. Each lighting fix must be made twice, and nothing
checks that they match. `post_shader_prelude.hpp` already solves this for post
effects. **Change:** one body per shader with a small prelude for bindings and
`in`/`out`, embedded by the build for both dialects. Do it before GPU-4 and
REN-2, which edit these shaders.

**Tests:** `tests/test_demo_lighting.cpp` on both backends, plus a screenshot
comparison between the backends for one scene per shader.

### CLN-7 State kept for several running scenes when one runs [DONE]

**Priority:** P3 **Effort:** S

Since spec 35 only the active scene is ticked, but `particle_manager`,
`animation_manager` and `physics_manager` still key state by scene name.
`particle_manager::step_scene()` also evicts every track it did not see in
*this* scene, while its comment says it mirrors `animation_manager`, which
checks the owning scene. It is harmless today and becomes a bug if a second
scene is ever ticked. Either copy the owner check, or drop the per-scene maps
and reset on scene change.

## 10. Documentation and architecture inconsistencies

PLAN files are history and need no rewriting. DESIGN files, `docs/`,
`README.md`, `CLAUDE.md` and code comments are read as the truth, so these
mislead agents today.

### DOC-1 `spec/07_rendering/DESIGN.md` describes an older renderer [DONE]

**Priority:** P1 **Effort:** S. This is the document an agent reads first
before the REN and GPU work.

| It says | The code |
|---|---|
| `begin_gpu_pass({..., color_count=2})`, "both G-buffer targets" (lines 118, 160) | 3 targets; the third, "facing", came with spec 33 (`gpu_pass_desc{rw, rh, 3}`) |
| Vertex `(x, y, u, v, emissive, r, g, b, a)`: 9 floats | 14 floats: plus height, upright, normal sign x/y, w (`genie_ui_renderer.cpp:5950`) |
| `gpu_pass_desc { int width, height, color_count; }` and a short interface listing | also `format`, `target_id`, `slot`; scissor, target readback, dynamic textures, `blend_mode` |
| `geometry_batch_key` = pipeline + texture ids + uniform bytes | plus the UI scissor |
| No aux, overlay, shadow or occlusion passes in the pass overview | see section 3 of this report for the real sequence |

The same mistakes in comments: `src/render/deferred_renderer.hpp:143` ("both
G-buffer targets") and `:181` ("v1: only `sdl3_gpu_renderer`");
`genie_ui_renderer.cpp:7299` and `src/assets/shader_asset.hpp:132` ("2-color-target"
contract); `lighting.frag.glsl:7` and `gl_gbuffer_shaders.hpp:127` ("two
G-buffers"); `gpu_light_uniform` and its shader copy ("four 16-byte groups":
it is seven, 112 bytes).

### DOC-2 `gpu_pipeline_desc` has two fields for one thing [DONE]

**Priority:** P2 **Effort:** S

`blend_enabled` and `blend_mode` both say how a pipeline blends. Keep
`blend_mode` with a `none` value, delete `blend_enabled`.

### DOC-3 `spec/INDEX.md` statuses [DONE]

**Priority:** P2 **Effort:** S

- `38_performance_panel` is "Proposed" in the index and in its DESIGN header;
  it is implemented (`src/perf`, the panel, `docs/performance.md`, the MCP
  tool). Its PLAN has no status tags.
- `37_animation_system` is "In progress" and its DESIGN says "proposed",
  though nearly every PLAN step is done.
- `49`, `51` and `54` are "In progress"; `49` and `51` have no PLAN, so nothing
  records what is left. Either list the rest or mark them implemented.
- Rows 03, 07 and 13 still name materials (removed by 42), row 06 lists
  `render_mode` (a legacy field the renderer ignores), row 27 lists the
  `Depth` mode (removed by 56).

### DOC-4 `docs/known-issues.md` [DONE]

**Priority:** P2 **Effort:** S

`README.md:199` calls it "Confirmed but unresolved bugs", but its only entry
is marked RESOLVED and is a long investigation log with old `extern/bison`
paths. What is still open is buried at about line 120: reads of asset content
while a load writes it. State today: `atlas_asset` publishes through an atomic
`generation()` since spec 64, so a first load is safe, but a *reload* still
replaces its image table under readers; `font_asset`, `sound_asset` and
`video_asset` have neither a lock nor a generation. **Change:** move the
resolved log into a spec or delete it, and leave one entry for the open race.
Fixing it is AST-3.

### DOC-5 Removed files that living documents still cite [DONE]

**Priority:** P3 **Effort:** S

`app/demo_client.cpp`, `cmake/StageResources.cmake`,
`src/genie_client_c.cpp`, `src/standalone/genie_standalone.*`,
`material_asset.*`, `material_component.*`, `mesh_component.*`,
`animated_mesh_component.hpp`, `web_gbuffer_*`,
`test_web_deferred_renderer.cpp`, `tests/test_demo_occlusion.cpp`,
`tests/test_demo_shadows.cpp`, `transform_toolbar.*`,
`test_tileset_editor_window.cpp`, `tools/demo_content/scenes/*.py` and
`tilesets.py`. The living documents to fix: DESIGN of 05, 26, 27, 28, 30, 33,
39, 42 and 50, and `docs/known-issues.md`.

### DOC-6 Undocumented settings [DONE]

**Priority:** P3 **Effort:** S

Read by the code, absent from `docs/`: `editor.dpi_scaling`,
`script_debug.eval_ms`, `script_debug.max_value_chars`,
`scripting.callback_ms`, `scripting.frame_ms`, `scripting.heap_mb`,
`scripting.max_coroutines`, `scripting.storage_kb`, `vision.max_viewers`.

### DOC-7 `CLAUDE.md` and style rules that do not match the code [DONE]

**Priority:** P2 **Effort:** S **Decided:** D5, 120 columns

- "Whish Coding Style Guide" and "Keep namespace style as `bdg::wish::...`"
  were copied from wish. genie's namespace is `bdg::genie`; only 2 files open
  `bdg::wish`.
- The guide asks for about 80 columns and `.clang-format` has
  `ColumnLimit: 80`, but 19,946 lines of `src` are longer and 1,534 exceed 120.
  Every agent that obeys the rule and runs the formatter makes a noisy diff.
  Set the limit to 120 in both places (D5): it matches most of the code. Do not
  reformat `src`.
- "Use standard primitives (`std::mutex`...)" contradicts wish's and bison's
  guides, which prefer `bison::synchronized<T>`. State that new genie code uses
  `synchronized<T>` (D5); existing code stays as it is.

### DOC-8 Small text errors [DONE]

**Priority:** P3 **Effort:** S

- `docs/building.md:7`: "needs at least one of `WISH_ENABLE_SDL3` (the
  default) on". It should say `WISH_ENABLE_SDL3` must be on.
- `PoseComponent."sort_order"` says "Ignored in Depth mode"
  (`src/scene/pose_component.cpp:217`). That text shows in the Inspector; the
  mode no longer exists.
- The Doxygen block of `append_geometry_quad()` is about 120 lines above the
  function (`genie_ui_renderer.cpp:6019`), detached by code added in between.
- `src/scene/occluder_index.cpp` is not an index: it scans every occluder.
  LGT-3 makes the name true.

## 11. Work packages

In order. Packages in one row of "Parallel with" touch different files. Each
ends with: tests green, the scenes named below measured before and after on the
same idle machine, the DESIGN and `docs/` files of the area updated.

| # | Package | Findings | Needs | Parallel with |
|---|---|---|---|---|
| WP1 | Stop the `sdl3_gpu` growth and crash | BUG-1 | - | WP2, WP3 |
| WP2 | No per-frame work for idle objects | CPU-1, CPU-2, CPU-3, CPU-4 | - | WP1 |
| WP3 | Visible defects | BUG-2, BUG-3 with LGT-1, BUG-4, BUG-5 | - | WP1 |
| WP4 | Split `genie_ui_renderer.cpp` | CLN-4, CLN-5 | WP2, WP3 merged | WP1, WP10 |
| WP5 | One source per shader | CLN-6 | - | WP2, WP3, WP10 |
| WP6 | Batching | REN-1, GPU-1, GPU-2, REN-2, REN-4, GPU-3 | WP1, WP4, WP5 | WP7 |
| WP7 | Fast component access | CPU-5, CPU-7, CPU-8 | WP2 | WP6 |
| WP8 | Render list | REN-3, REN-5, REN-6, REN-7, REN-9 | WP6, WP7 | WP9 |
| WP9 | Lights and shadows | LGT-2, LGT-3, LGT-4, GPU-4, GPU-5 | WP5, WP6 | WP8 |
| WP10 | Assets and memory | AST-1 to AST-4 | - | WP4 to WP7 |
| WP11 | Dead code and documents | CLN-1 to CLN-3, CLN-7, DOC-1 to DOC-8 | - | any |
| Later | Only if a game needs it | REN-8, LGT-5, AST-5, CPU-6 (option 1), CPU-9 | - | |

DOC-1 is worth doing first of WP11, before WP6 starts: agents will read
`spec/07_rendering/DESIGN.md` for that work.

Add to WP1 or WP2, whichever is first: `tools/stress_scenes.py` turned into a
benchmark in `tests/bench` that fails when a *count* grows: draws, submits, heap
allocations, objects visited, layouts, pipeline lookups. Counts are
deterministic, so they can run in CI; times cannot.

### Targets

CPU time of genie's own systems per frame, driver and pixel work excluded, on a
machine like this one. The "after" column is an estimate for judging a package,
not a measurement, except where marked.

| Scene | Today | After WP1, WP2 | After WP6 to WP8 |
|---|---|---|---|
| `st_20k_ysort`, `st_20k_index` | 84, 107 ms | 7 to 8 ms (measured) | under 1 ms |
| `st_4k_4atlas` | 42 ms, 3,038 draws | 27 ms | under 4 ms, 2 draws |
| `st_500_labels` | 1,001 draws | 1,001 draws | 2 draws, no layouts |
| `st_shadow4` | 46 ms of shadows | same | under 3 ms (WP9) |
| Submits per frame on `sdl3_gpu` | 2 per draw | 3 or fewer | same |

## 12. Decisions taken

The project owner accepted every recommendation of this review on 2026-12-26.
Implement these without asking again. Anything that goes further, above all any
change to bison, still needs their approval. D7 was taken on 2026-12-27.

| ID | Question | Decision |
|---|---|---|
| D1 | May `deferred_capable_renderer` gain `upload_geometry()` and `draw_quads()` (GPU-1)? Both backends and the test renderers change. | Yes. Keep `draw_gpu()` for full-screen passes. |
| D2 | With more than 16 lights in view: drop the weakest, or support more (LGT-5)? | Drop the weakest, with a warning in the performance panel. Light quads later if a game needs them. |
| D3 | May bison change to shrink objects (CPU-6)? | Not yet. Do option 1 in genie and measure, then ask about options 2 and 3 with the numbers. |
| D4 | Delete the SIMD batch math (CLN-3)? | Yes. |
| D5 | Column limit and locking primitive (DOC-7)? | 120 columns in `CLAUDE.md` and `.clang-format`, without reformatting `src`. `synchronized<T>` for new code, as in wish and bison. |
| D6 | May textures that no loaded scene lists be released (AST-2)? A script that shows one later gets a hitch or a placeholder. | Yes, after some seconds unused, with a setting to keep all. |
| D7 | Implement the per-chunk quad cache (REN-6)? | No, discarded: the measured cost does not justify it. |

## 13. Reproducing the numbers

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DWISH_ENABLE_AUTOMATION=ON
cmake --build build --target genie genie_asset_processor
R=spec/66_performance_and_cleanup_review
cp -r projects/demo /tmp/stress        # never write into projects/demo
python3 $R/tools/stress_scenes.py /tmp/stress
build/tools/asset_processor/genie_asset_processor \
    --assets_dir=/tmp/stress/assets --output_dir=/tmp/stress/resources
python3 $R/tools/measure.py --binary build/app/genie --project /tmp/stress \
    st_1k_4atlas st_20k_index            # timings: nothing else running
python3 $R/tools/measure.py --binary build/app/genie --project /tmp/stress \
    --renderer sdl3_gpu --grow st_1k_4atlas   # BUG-1
git apply $R/prototypes/01_arena_and_dirty_checks.patch   # then rebuild
```

For a still image add `--exit_after_frames=60 --screenshot=out.png` to genie. Probe
scenes: `pr_height` (BUG-2), `pr_far0` against `pr_far40` (BUG-3).

Profiles were taken with `perf record --call-graph dwarf` on the render thread.
Stacks below `render_viewport_deferred()` are cut off at perf's default stack size
because of its large frame: use `--call-graph dwarf,65528`.

**Tests at `2b9df95` in this container** (`ctest -j4`, unmodified code): of 3,615
tests 3,609 pass, 5 are skipped and 1 failed:
`AssetPreviewTest.EveryDemoEffectAndShaderHasItsOwnThumbnail/sdl3_gl`, which passes
alone and is BUG-5. Skipped: two need `GENIE_POST_SCREENSHOT_DIR`, two would feed
invalid SPIR-V to the Vulkan driver, and `demo_content_generators_are_deterministic`
skipped itself. The run takes about 6 minutes on 4 cores.

## 14. Progress

### WP1, WP2, WP3 (implemented 2026-12-26)

Median frame work in ms on Windows 11, a real GPU, `sdl3_gpu`, Release, same
idle machine, both builds drawing the same number of quads:

| Scene | Before | After |
|---|---|---|
| `st_1k_1atlas` | 3.7 | 2.6 |
| `st_1k_4atlas` | 25.2 | 3.3 |
| `st_4k_1atlas` | 26.9 | 15.7 |
| `st_4k_4atlas` | 137.4 | 18.1 |
| `st_20k_ysort` | 80.8 | 3.1 |
| `st_20k_index` | 104.7 | 3.1 |
| `st_500_labels` | 37.2 | 9.3 |
| `st_lights64` (49 lights dropped, now reported) | 2.1 | 1.7 |

Two submits per frame in every scene. Draw calls are unchanged (WP6).

How it differs from the text above:

- BUG-1: texture uploads are not batched into the geometry's copy pass, since a
  cycling upload there would change the backing of draws already recorded.
- CPU-3: `objects` and `object_order` are kept, rebuilt only when the structure
  changes.
- CPU-4: no cached order; only the visible groups are ranked each frame.
- The count test is `tests/bench/test_frame_counts.cpp` (draws, passes, sprites
  synchronized, index rebuilds, allocations), built from code rather than from
  `stress_scenes.py`. It does not count layouts or pipeline lookups.

Not covered by a test: BUG-2 as a rendered image (the layer query is tested in
the three views), CPU-1 after reparent, undo, prefab update and reload, and CPU-2
after an atlas reload or a language change.

### WP4 to WP11 (implemented 2026-12-27)

Median frame work in ms on Windows 11, a real GPU, `sdl3_gpu`, Release, two
runs each on the same machine. "Before" is the WP1 to WP3 commit (`76a05e7`).

| Scene | Before | After | Draws |
|---|---|---|---|
| `st_1k_1atlas` | 3.2 | 2.3 | 2 |
| `st_1k_4atlas` | 3.9 | 2.5 | 752 to 2 |
| `st_4k_1atlas` | 19.3 | 13.0 | 2 |
| `st_4k_4atlas` | 22.1 | 12.8 | 3,038 to 2 |
| `st_20k_ysort` | 3.7 | 2.7 | 2 |
| `st_20k_index` | 3.9 | 3.0 | 2 |
| `st_500_labels` | 11.1 | 4.2 | 1,001 to 2 |
| `st_lights0`, `16`, `64` | 1.6 | 1.2 | 2 |
| `st_particles` | 2.4 | 1.6 | 2 |
| `st_shadow4` | 52.0 | 5.1 | 1,580 to 204 |
| `st_tiles_index`, about 1,000 tiles | 0.83 | 0.80 | 2 |
| `st_tiles_ysort`, about 1,000 tiles | 1.02 | 1.02 | 2 |

Screenshots of 16 demo scenes on both backends show no rendering change: each
difference from `76a05e7` is animation timing or randomness that `76a05e7` also
shows against itself.

Targets of section 11:

| Scene | Target | Now |
|---|---|---|
| `st_20k_ysort`, `st_20k_index` | under 1 ms | 2.7, 3.0 ms: missed |
| `st_4k_4atlas` | under 4 ms, 2 draws | 12.8 ms, 2 draws: time missed |
| `st_500_labels` | 2 draws, no layouts | met |
| `st_shadow4` | under 3 ms of shadows | 3.8 ms: missed |
| Submits per frame on `sdl3_gpu` | 3 or fewer | 2: met |

Not done at that point (all but CLN-2 done since, see the end of this section):

- REN-3, the persistent render list. A visible sprite still costs about 3.1 us
  (REN-3 aims under 0.5 us), which is why the first two targets are missed.
  Every write that changes a sprite's picture would have to be observed, and a
  missed one draws stale without an error.
- LGT-2: ground stamps are still rebuilt every frame, and the stamp batches
  have no texture slots (step 3).
- LGT-4: the occlusion map is uploaded whole.
- GPU-4: the single-light early return is a uniform flag, not a shader variant,
  and the debug views share the shader.
- GPU-5: no aux-pass packing, no variant without lights, the post chain plan is
  not cached and `sdl3_gpu` still allocates in `begin_gpu_pass()`.
- AST-1: an image first used on the render thread is still decoded there.
- AST-3: asset contents are not swapped as immutable objects (the session write
  lock already keeps a reload from readers); only the content generation was
  added. Not checked under a thread sanitizer.
- AST-4: the scene loader keeps its own threads.
- CLN-2: the functions only tests call are kept.
- CLN-4: `render_viewport_deferred()` is not yet divided into light collection
  and passes. Its stack frame is still 13 KB (CPU-8).

Discarded: REN-6 (D7).

The list above leaves out CPU-6 and the P3 findings. The "Status" section at the
top has them all.

How it differs from the text above:

- WP6: tile quads cost about 80 ns more each, because vertices are now packed on
  the CPU. The tile scenes' frame work did not change.
- CLN-1: the `bias` of the occlusion rows has a caller and stays.

### LGT-3, REN-5 and CPU-8 (implemented 2026-12-27)

Finished after WP4 to WP11, where they were partly done and not listed above.

- LGT-3: `occluder_index` keeps each layer's occluder shapes and rebuilds the
  ones whose inputs changed. There is no quad tree or grid: a query tests the
  bounds of every shape.
- REN-5: texts have their own quad tree, so a frame visits those near the view.
- CPU-8: moved objects are marked without `dynamic_pointer_cast`s, and the
  animation manager keeps the asset between frames. The stack frame row waits
  for CLN-4.

### The rest of P1 and P2 (implemented 2026-12-27)

REN-3, LGT-2, LGT-4, GPU-4, GPU-5, CPU-6 (option 1), CPU-8, AST-1, AST-3, AST-4
and CLN-4. Median milliseconds in the review's container (4 cores, software
rendering, RelWithDebInfo), old and new binary run one after the other.
"Drawing" is `geometry_build` plus `cull_sort`, genie's own work; "frame" also
holds the software rasterizer.

| Scene | Backend | Drawing before | after | Frame before | after |
|---|---|---|---|---|---|
| `st_4k_1atlas` | `sdl3_gl` | 10.0 | 2.6 | 35.6 | 28.5 |
| `st_4k_4atlas` | `sdl3_gl` | 11.6 | 2.6 | 41.1 | 28.7 |
| `st_20k_ysort` | `sdl3_gl` | 2.8 | 0.6 | 16.3 | 11.0 |
| `st_lights16` | `sdl3_gl` | 1.5 | 0.3 | 17.0 | 13.6 |
| `st_shadow4` (median of 3) | `sdl3_gpu` | 1.2 | 0.4 | 5.3 | 4.0 |

`genie_bench_sprites`, 10,000 visible items, ms per frame for the view (median of
3 runs):

| Case | Before | After |
|---|---|---|
| sprites, still | 23.0 | 4.3 |
| sprites, animated | 23.3 | 4.4 |
| sprites, directional | 25.3 | 4.4 |
| sprites, directional and animated | 25.6 | 4.4 |
| animated tiles | 3.1 | 3.2 |
| particles | 2.8 | 3.0 |

That is 0.44 us per visible sprite, within REN-3's target of 0.5. Particles are 6%
slower. A sprite that moves costs 0.11 us more to index again, of about 1 us.

Both builds ran with
`GLIBC_TUNABLES=glibc.malloc.mmap_threshold=1073741824:glibc.malloc.trim_threshold=4294967296:glibc.malloc.top_pad=268435456`.
Without it the benchmark also times glibc returning and fetching the memory of the
mock renderer, which records every vertex: sprites then read 5.6 ms, and tiles seem
to go from 3.2 to 4.4 ms although the engine does not spend more on them.

Nothing was measured on a real GPU, on Windows or in a browser.

Screenshots of 45 scenes on both backends, against the build before this work: 49 of
90 are identical to the pixel. The others show things that move with the clock or by
chance (idle characters, flames, the sun, particles, video, slimes); 15 of those pairs
were looked at by eye, and nothing was missing, misplaced or in another
order.

Tests: 3,507 of 3,509 pass. The two failures also occur without this work:
`SceneGrid.SnapsToTheNearestCellCentreOrCorner`, whose expectation for (16, 3) names
the farther point, and `DemoPackagesRenderTest` on `sdl3_gl`: two runs of the
`tilemap` scene differ in 87,000 pixels (86,000 before), more than it allows. It
compares runs on the real clock and passed once of six.

What was decided or came out differently:

- **REN-3:** each layer keeps a `sprite_item` per sprite (spec/07_rendering, "Kept
  sprites"). `bison` fields do not report writes, so C++ code that writes a drawn
  field without a setter must call `component::note_field_write()`.
  `GENIE_CHECK_SPRITE_ITEMS=1`, set for every test, compares each item with the
  object's fields and throws on a missed report. It found one engine setter that
  reported nothing (`sprite_component::set_shader_name()`).
- **LGT-2:** the stamps have texture slots. With a single atlas, as in
  `st_shadow4`, they save no draws (204) and cost about 8% more on the software GL
  driver; with several atlases one draw replaces many. **Step 4, keeping ground
  stamps between frames, was left out:** the whole pass takes 3.1 ms for 500
  casters and 4 lights on `sdl3_gpu`, driver calls included (3.5 before), and only
  stamps of things that stand still could be kept.
- **LGT-4:** the sight window costs 17 ns per texel, and only when the map, the
  view or a viewer changed: under 0.2 ms for 122 x 72 texels (a 1920 x 1080 view of
  32-unit cells at zoom 1), 4.3 ms at its limit of 512 x 512. Left as it is.
- **GPU-5:** the aux pass is not packed (it was optional: it is one draw).
- **CPU-6:** `sprite_component` went from 1,048 to 576 bytes. With what REN-3
  keeps (72 bytes per sprite, 184 more once it was drawn), an object has 434 bytes
  less on the heap: 264.8 to 256.2 MB in all for `st_20k_ysort`. The process does
  not shrink with it: measured as the review did it stays at 19.8 to 19.9 KB per
  object, since the allocator keeps what loading the scene freed. `position` and
  `scale` could not become plain floats: bison has no adaptor that keeps a field
  outside its field map, so that part needs a bison change (D3).
  A trap found on the way: `findField()` stores a class's default in the
  object the first time a field that was never set is read, about 200 bytes. Do
  not read a field of every object when only the visible ones need it.
  `tests/bench/test_frame_counts.cpp` fails when an object grows past 8,000 bytes
  (7,864 now; the test counts less than a loaded scene has).
- **CPU-8, CLN-4:** `render_viewport_deferred()` is about 110 lines; its stack
  frame went from 13 KB to 5.8 KB.
- **AST-3:** contents are swapped by an atomic pointer (`published<T>`), not at the
  start of a frame; a replaced one lives 5 s longer. Atlases and tilesets use it.
  The reload tests pass under ThreadSanitizer with the asset sources
  instrumented, the libraries below them not.
