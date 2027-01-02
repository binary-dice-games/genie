# 07_rendering — the render pipeline (`src/render`, `src/imgui`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for
the overall architecture, its one-render-path policy, and the decision that
genie targets only its own renderer backends, `sdl3_gpu_renderer` and
`sdl3_gl_renderer` (both in `src/render`; the browser build runs the latter's
GLES profile). wish's own `sdl3_renderer`/`web_renderer` are not a supported
genie configuration. Every `Viewport` (`spec/06_viewport/DESIGN.md`) renders
through `render_viewport()` (`src/imgui/genie_ui_renderer.cpp`, linked into
`genie_core`), which runs the one pipeline below.

[../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
reduced rendering to this single path: it removed the Forward pipeline, the
`web_deferred_renderer` backend, the depth buffer, depth maps and the
separate particle pass. Read it for the reasons; this document describes
the result.

## Pipeline (`render_viewport_deferred()`)

```
update_session()        managers tick once per frame (see "Renderer backends")
render_viewport()       -> render_viewport_deferred()
  camera + post plan    game view: active camera, its post-processing plan
  lights -> uniforms    every LightComponent, projected into the base view;
                        occlusion rows built on the CPU (spec/50)
  [sight]               what the viewers see (spec/57)
  geometry pass         3 blended targets; quads (sprites, tiles, particles,
                        text glyphs) in sort order, uploaded once, as runs
  [aux pass]            the same runs: motion/depth/mask, if an effect asks
  [shadow pass]         half-resolution mask, plus 2 blur passes
  lighting pass         full-screen quad -> 1 lit target (+ light output)
  [overlay layers]      their own geometry + lighting (after post-processing)
  [post chain]          compose, effects, resolve, present (spec/34)
  composite             ImageWithBg(final, lit or debug target, gamma tint)
  overlays              grid, wireframe, nav, icons, selection, gizmo
```

The code: `render_viewport_deferred()` (`src/imgui/genie_ui_renderer.cpp`)
fills in a `viewport_frame` (see "One frame"). `frame_builder`
(`src/render/geometry_batch.*`) collects a frame's
quads, `quad_emitters.hpp` with `text_quads.cpp`, `particle_quads.cpp` and
`tile_quads.cpp` produce them, `viewport_pipelines.*` describes the
pipelines, and `shadow_pass`, `occlusion_pass`, `sight_pass` and
`post_processing` (`src/imgui`) run their passes. The editor's part of a
Viewport is in `src/imgui/scene_overlays.cpp`, `scene_gizmos.cpp`,
`viewport_interact.cpp`, `tile_tools.cpp`, `viewport_picking.cpp` and
their neighbours.

### One frame

`viewport_frame` (`src/imgui/viewport_frame.hpp`) holds what the steps of one
view share: the view, settings, render size, post plan, lights, geometry and
statistics. Each step reads what the earlier ones filled in:

| Step | File | Gives |
|---|---|---|
| Camera, chain, game UI layout, view | `genie_ui_renderer.cpp` | the view and the plan |
| `collect_frame_lights()` | `frame_lights.cpp` | `frame_lights`: the uniform block, shadow lights, occlusion lights |
| `build_scene_geometry()` | `scene_geometry.cpp` | the layers' quads, shadow casters and receivers |
| `run_viewport_passes()` | `viewport_passes.cpp` | the GPU passes; `viewport_images` to composite |
| Composite, overlays | `genie_ui_renderer.cpp` | the ImGui draw list |

No GPU pass is open while the geometry is built. The post plan is kept per view
and made again only when its slots, size, camera values or a shader changed.

Overlap is decided **only by draw order**: layers back to front by
`"order"`, and inside a layer by `sort_cells()` (spec/27_sprite_sorting,
section 4). There is no depth buffer or depth
test anywhere; later quads blend over earlier ones.

### `deferred_capable_renderer` — a genie-owned interface

`src/render/deferred_renderer.hpp` defines a small, pure-abstract interface
implemented by both backends alongside `wish::imgui_renderer`. It is
genie-owned, not a wish change: `wish::renderer` is already a fully
public-virtual abstract base, so a backend is an ordinary subclass.

```cpp
using gpu_target_group = void*;   // opaque: a bound set of color attachments
using gpu_pipeline_id  = void*;   // opaque: a compiled graphics pipeline

struct gpu_pass_desc {
  int width, height, color_count;
  gpu_target_format format;   // RGBA8 or RGBA16F, all targets of the group
  uint64_t target_id;         // 0: shared by shape; else persistent, this id's
  int slot;                   // same shape, must not share targets
};
struct gpu_pipeline_desc {
  gpu_shader_desc vertex_shader, fragment_shader;   // SPIR-V and/or GLSL 3.30
  std::vector<gpu_vertex_attr> vertex_layout;       // stream 0 or 1
  uint32_t vertex_stride, second_stride;
  int color_target_count, written_color_targets;
  gpu_blend_mode blend_mode;  // None, Over (colour by src_alpha, alpha by (1, 1 - src_alpha)), Max, Erase
  gpu_target_format target_format;
};
struct quad_batch {           // four vertices per quad, one shared index buffer
  gpu_pipeline_id pipeline;
  geometry_buffer vertices, second;
  uint32_t first_quad, quad_count;
  std::span<const ImTextureID> textures;
  std::span<const uint8_t> uniforms;
};

class deferred_capable_renderer {
 public:
  virtual gpu_target_group begin_gpu_pass(const gpu_pass_desc&) = 0;
  virtual void end_gpu_pass() = 0;
  virtual void set_gpu_scissor(const std::optional<rect>&);
  virtual gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc&) = 0;
  virtual geometry_buffer upload_geometry(std::span<const std::byte> vertices) = 0;
  virtual void draw_quads(const quad_batch&) = 0;
  virtual void draw_gpu(gpu_pipeline_id, const void* vertex_data, int vertex_count,   // full-screen passes
      const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures,
      const void* uniform_data = nullptr, size_t uniform_bytes = 0) = 0;
  virtual ImTextureID gpu_target_texture(gpu_target_group, int color_index) = 0;
  virtual bool read_gpu_target(gpu_target_group, int color_index, std::vector<uint8_t>& rgba);
  virtual void release_gpu_targets(uint64_t target_id) = 0;
  virtual ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) = 0;
  // + set_texture_filter()/filter_of(), dynamic textures (video),
  //   state<T>(): per-renderer caches that go away with the renderer
};
```

An uploaded `geometry_buffer` is valid until the frame ends. State that
belongs to one renderer (compiled pipelines, post-processing targets,
occlusion and sight windows, glyph pages) lives in `state<T>()`, not in
process-wide maps.

`blend_mode` applies the same state to every colour target because GLES
3.0 (the browser profile) has no per-target blend functions. Every pass
clears its targets to `(0, 0, 0, 0)`. A small dynamic-texture extension
(`create_dynamic_texture()`/`update_dynamic_texture()`/
`dynamic_texture_handle()`/`destroy_dynamic_texture()`) serves video
playback; see [../16_video/DESIGN.md](../16_video/DESIGN.md).

The interface knows nothing about albedo, normals or lights. All scene
meaning lives in `render_viewport_deferred()`, which `dynamic_cast`s the
active renderer to it; a renderer without it (the headless base) reserves
the Viewport's space and draws nothing.

### Scene-graph inputs

**Per-layer views (camera parallax).** Every world-to-screen conversion goes
through `view_2d` (`src/math/view_2d.hpp`): one base view from the camera,
and `layer_view(base, layer)` per layer for culling, vertex positions,
particles, text and the editor overlays. Lights are projected into the
reference plane on the CPU (position `camera + (p - camera) * s`, range
`range * s`) so the lighting shader reconstructs pixels with the base
camera. See [../25_camera_parallax/DESIGN.md](../25_camera_parallax/DESIGN.md).

- **`light_component`** (`spec/04_scene_graph/DESIGN.md`) — position and
  direction come from the owning object's pose; a Point light's height
  above the floor it lights is its `"floor_pivot"` (spec/33_2d_shadows
  section 3.7; spec/56_scene_grid section 3.7 places it in its slice).
  Collected every frame via
  `scene::for_each_component()` (lights have no mesh cell), capped at 16.
- **`sprite_component::"image"`** (`spec/04_scene_graph/DESIGN.md`,
  [../42_sprite_surface/DESIGN.md](../42_sprite_surface/DESIGN.md)) — an
  atlas image, or the animation frame override when one is set: an albedo
  page and, when the atlas has one, a normal page; a missing normal page
  gets the shared flat-normal placeholder
  (`create_solid_texture(128, 128, 255, 255)`), so shaders never branch.
  The mesh's `"color"` is the quad's tint and `"emissive"` its emissive.
- **`layer::"sort_mode"`**, pose `"sort_order"`/`"sort_offset"` —
  the draw order ([../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)).
- **`particle_emitter_component`** — joins `sort_cells()` as a
  `kEmitterCell` entry right after its object's own cells; its live
  particles are drawn there ([../19_particles/DESIGN.md](../19_particles/DESIGN.md),
  "Rendering integration & scope").

### Geometry pass

`begin_gpu_pass({width, height, color_count=3})`. For each visible layer, in
order: query the quad tree for visible mesh cells, add one `kEmitterCell`
per particle emitter, `sort_cells()`, then walk the cells. In a game view, what
the scene's cull volumes hide is dropped before sorting, and what they fade
gets their alpha in its tint (spec/67_cull_volumes/DESIGN.md section 4). A mesh cell
resolves its image (see "Per-cell image resolution order"), builds four
vertices and appends them to the frame's **draw list**; an emitter cell
appends one quad per live particle, oldest first. A tile of a map with ambient
occlusion appends up to eight more quads, black parts of its own quad with the
same textures, right after it: `spec/60_tilemap_ambient_occlusion/DESIGN.md`
section 3.5. The list is uploaded once and drawn run by run (see "Draw-call
batching").

**Vertex.** Callers fill a `geometry_vertex` (14 floats): clip-space position
and clip w (`view_2d::to_clip()`), `u`/`v` within the atlas image's sub-rect,
emissive (the mesh's `"emissive"` or the emitter's; video 0), tint (the mesh's
`"color"`, a particle's sampled colour, video white), height above the
ground (a sprite's above its base, plus its object's), the upright code and the
normal signs. `pack_vertex()` stores it in 28
bytes (spec/66 REN-4):

| Bytes | Field |
|---|---|
| 0 | x, y, w as floats |
| 12 | u, v in steps of 1/32768, so a power-of-two page's texel boundaries are exact |
| 16 | tint RGBA8, times 1, 2, 4 or 8 (a flash tints above 1) |
| 20 | height in 1/16 units (16 bits), emissive (8), albedo slot (4), normal slot (4) |
| 24 | upright kind, text, flat normal, normal signs and turn, text style, tint scale, card offset |

**G-buffer** (`RGBA8`, every target blended "over" the cleared target):

| Target | R | G | B | A |
|---|---|---|---|---|
| 0 albedo | tint × texel | | | coverage |
| 1 normal | normal.x | normal.y | emissive | coverage |
| 2 facing | height, coarse | upright code | height, remainder | coverage |

Normal x/y are stored as in the normal map (`[0, 1]` encoding); z is rebuilt
by the lighting pass. The upright code, of 255: 0 flat on the ground, 32 flat
above it (spec/54), 64-191 a block's face (spec/71), 252 and 253 an isometric
wall (spec/61), 254 a card judged at its occluder (spec/50), 255 upright. A quad without a normal map is flagged flat: the shader
writes (128, 128) without a texture. Texels with alpha below 0.001 are
discarded. Because the targets are blended over a cleared target, their colour
channels hold coverage-weighted values: the lighting pass divides by coverage.

**Conventions** (verified on `sdl3_gpu`, spec/26_genie_app_and_demos/DESIGN.md
section 5.2): world +y points down the screen; normals use image axes (+x
right, +y down, +z toward the lights).

### Lighting pass

(Light occlusion, [spec/50_light_occlusion/DESIGN.md](../50_light_occlusion/DESIGN.md):
per-light visibility rows built on the CPU, uploaded to one RGBA8 dynamic
texture and sampled as a fifth sampler at each pixel's ground position;
`gpu_light_uniform` is 112 bytes.)

`begin_gpu_pass({width, height, color_count=1})`. Collected lights are
packed into `gpu_lighting_uniforms` with the camera position/zoom and
viewport size (so the shader reconstructs each pixel's world XY from its
UV), and a full-screen quad samples the three G-buffer targets (plus the
shadow mask, occlusion rows and sight). Per pixel:
`albedo = albedo.rgb / coverage`, `normal.xy = normal.rg / coverage * 2 - 1`,
`normal.z = sqrt(1 - x² - y²)`, `emissive = normal.b / coverage`. The scene
is the plane z = 0 and a point light sits at its height (its floor pivot,
spec/33 section 3.7) above it, so
`light_dir = normalize(light.pos - (world_xy, 0))`, attenuated linearly from
full brightness at its inner radius (`dir.z`) to 0 at its range (outer
radius). A spot cone (`outer_angle` < 360, Unity 2D point light model)
multiplies that by a linear fade in `cos` of the angle between `dir.xy` (the
object's up) and the direction to the pixel, between `cone.y = 1 +
cos(inner / 2)` and `cone.x = 1 + cos(outer / 2)`; `cone.x = 0` means no cone,
so a zeroed light struct is a round light. A directional light's `dir.xy` is its direction times
`cos(elevation)` and `dir.z = sin(elevation)`; an ambient light adds
`color * intensity`. Output: `(mix(albedo * lit, albedo, emissive),
coverage)`.

**Skipped work (spec/66 GPU-4).** A point light is skipped for a pixel when
both the pixel's surface point and its ground point (they differ on an upright
sprite) are out of its range, before any shadow or occlusion lookup. When the
pass writes a single target (no `light` or `sight` output) and no debug view is
on, a pixel with nothing drawn or a fully emissive one skips the lights.

**Variants.** The lighting shader is compiled three times, chosen by
`lighting_variant_for()`: *full* (debug views, light and sight outputs), *lit*
(one target, no debug view) and *ambient* (as *lit*, with ambient lights only:
no loop, no light lookups). A view of a menu or a plainly lit scene pays for
none of what it does not use.

**Texture filtering.** A component, its layer, the project or the atlas chooses
nearest, linear or antialiased pixel-art sampling: a sampler per texture of a
draw, and a bit of the vertex for pixel art. Textures loaded from files have
mipmaps. See
`spec/73_texture_filtering/DESIGN.md`.

**Rebaked pages.** Both the atlas asset and the renderer cache page textures,
the renderer by path. A reload clears the asset's handles, and
`resolve_atlas_page_texture()` calls `release_stale_texture()`, which drops
the renderer's texture if its file was written since it was read. Without
both, new rects would be drawn from the old page image.

### Shadow pass

Between the geometry and lighting passes, a light with `"cast_shadows"` makes
`render_viewport_deferred()` run a half-resolution shadow pass into an
`RGBA8` mask (one channel per shadow light, at most 4), plus two blur passes
when a light has `"shadow_softness"`; the lighting pass samples the mask
(third sampler) and scales each shadow light's contribution by
`1 - strength * mask[channel]`. Without a shadow light nothing is added. See
[../33_2d_shadows/DESIGN.md](../33_2d_shadows/DESIGN.md).

### Composite, debug views, post-process and frame events

**Post-processing.** When the game view's active camera (or, with the
editor's "Preview Post-Processing", the Scene view's) has enabled effect
slots, HDR or an internal resolution, the lit target feeds the camera's
chain and the composite shows its result with a white tint; the camera's
gamma/exposure/colour filter move into the chain's resolve. The chain, its
inputs (G-buffer, aux pass, light output, history, feedback) and the
renderer primitives it added (persistent and RGBA16F targets, per-binding
sampler state) are in
[../34_post_processing/DESIGN.md](../34_post_processing/DESIGN.md). Without
a chain, the rest of this section applies unchanged.

The lit target is composited with `ImGui::ImageWithBg(lit, ..., bg,
tint)`; its alpha is coverage, so the game camera's background shows where
nothing was drawn. `"gamma"` is the composite's tint
(`ImVec4(gamma, gamma, gamma, 1)`): a flat per-channel brightness multiply,
not true gamma correction, which keeps `render_viewport()` backend-agnostic.
A game view uses its camera's tint instead.

Editor debug views (`editor_manager::viewport_debug_view`): `color_buffer`
composites G-buffer target 0; `normal_buffer` runs the lighting pass with
`gpu_lighting_uniforms::debug_view = 1`, which outputs the decoded normals;
`lighting` runs it with `debug_view = 2` (white albedo, no emissive), showing
illumination only; `wireframe` is an overlay (below).

`"scene_will_render"_key` is dispatched right after the geometry pass
begins and `"scene_rendered"_key` after the lighting pass ends (see
`spec/08_events/DESIGN.md`). A session with more than one `Viewport` fires
both once per `Viewport` per frame.

### Shaders

One source per shader (`src/imgui/shaders/*.glsl`, spec/66 CLN-6), written
without `#version`. `dialect.glsl` supplies what differs between the dialects
(`VARYING`, `SAMPLER`, `UNIFORM_BLOCK`, `CLIP_Y`), and
`cmake/compose_shader.cmake` composes each source twice at build time: with
`#version 450` for `glslc` (SPIR-V embedded as byte arrays,
`genie_shaders.hpp/.cpp`) and with `#version 330 core` as C++ string constants
(`gl_gbuffer_shaders.hpp`, `post_builtin_shaders.hpp`). `builtin_shaders.hpp`
names them and builds their pipeline descriptions. Uniform structs
(`gpu_light_uniform`, etc.) are packed to each shader's `std140` layout by
construction (`static_assert` on size).

**Pipelines** (`src/imgui/pipeline_library.hpp`, spec/66 GPU-2). A renderer
keeps the pipelines it built by key (kind plus the parameters the description
depends on: format, effect definition revision, sprite shader revision), so a
description, which copies shader code, is built only the first time. A failure
is remembered and reported once. The backends' own caches hash a description
and compare it whole on a hit.

### Clip-space orientation

genie's world is Y-down, like screen space: a light at world y=-220 sits
toward the top of the viewport and lights the quads above the origin.
`view_2d::to_clip()` maps screen Y straight through to NDC, so NDC y=-1 is
the screen's top row. **Contract:** each backend's vertex shaders must turn
that into "render-target row `v=0` is the screen's top". The lighting pass
reconstructs each pixel's world position from `v_uv * viewport_size`, and
the composite's `ImageWithBg()` uses plain `(0,0)-(1,1)` UVs, so both assume
this orientation.

| Backend | NDC / texture origin | Vertex shader Y |
|---|---|---|
| `sdl3_gl_renderer` | Y-up / bottom-left (GL, WebGL2) | as-is |
| `sdl3_gpu_renderer` | Y-up / top-left (SDL_GPU) | negated (`CLIP_Y`, `dialect.glsl`) |

Getting this wrong does not show up in the composited quads: the lighting
pass's full-screen quad flips the image a second time, so the quads look
upright but each pixel is lit as if it sat at its vertical mirror position.
Regression test: `tests/test_demo_lighting.cpp` (`sdl3_gl`/`sdl3_gpu`).

## Renderer backends

**Per-frame manager tick.** Both backends override
`wish::renderer::render_server_frame()` (called once per frame by
`wish::standalone::render_loop()`, before any session's UI tree renders) to
call `genie::update_session()` (`src/server/session_tick.cpp`) once per
session, under that session's write lock. This is what ticks every
session-scoped manager exactly once per frame -- `render_viewport_deferred()`
only draws whatever state `update_session()` left the scene in, so a scene
shown by zero, one, or several `Viewport`s is simulated exactly once either
way. See `update_session()`'s own doc comment for the tick order.

### Window icon (`window_icon.hpp/.cpp`)

Both SDL3 renderers below put genie's icon on their window. The PNG
(`resources/embedded/app/`) is embedded at build time; on Windows
`app/genie.rc` also gives the executable the same icon. Both files are
made from the logo by `tools/icons/make_app_icon.py`.

### `sdl3_gpu_renderer` (`sdl3_gpu_renderer.hpp/.cpp`)

`class sdl3_gpu_renderer : public wish::imgui_renderer, public
deferred_capable_renderer` — a fully generic `wish::renderer` built on
`SDL_GPU` (SDL3's explicit graphics API: `SDL_GPUDevice`, MRT color
attachments; no depth attachment). Implements the ordinary
`renderer`/`imgui_renderer` contract (`setup()`/`teardown()`,
`should_quit()`/`poll_events()`, `begin_frame()`/`end_frame()`,
`get_or_load_texture()`, `get_or_load_font()`) plus the five
`deferred_capable_renderer` methods against
`SDL_CreateGPUShader`/`SDL_CreateGPUGraphicsPipeline`/
`SDL_BeginGPURenderPass`/`SDL_DrawGPUIndexedPrimitives`, with pipeline/pass
creation keyed by an FNV-1a content hash so repeated per-frame calls reuse
cached objects instead of recreating them. G-buffer color targets use
`R8G8B8A8_UNORM`. `begin_render_target()`/`end_render_target()`/
`flush_draw_list()` (wish's forward-only virtuals) are left at the base
no-op. Gated behind `GENIE_ENABLE_SDL3_GPU` (default `ON`).

**Geometry upload** (spec/66 BUG-1, GPU-1). `upload_geometry()` (and
`draw_gpu()`, for its vertices and indices) appends to CPU-side 4 MB chunks.
All chunks of a submission are copied to the GPU in one copy pass, in a command
buffer submitted just before the drawing one, whose fence is kept with the set
of chunks ("slot"). A slot is reused once its fence has signalled; with 8 slots
in flight the renderer waits. So the memory is bounded and a frame needs at
most three submits, however many draws it has. `draw_quads()` draws from a
shared 32-bit quad index buffer, grown when a longer run appears, and binds
pipeline and buffers only when they change. Texture uploads are recorded into
the open drawing command buffer where possible; they are not deferred to the
geometry's copy pass, because a cycling upload would change the backing of
draws already recorded.

**Automation.** Implements `wish::automation::automation_backend` (same
`#ifdef WISH_AUTOMATION_ENABLED`-gated interface `wish::sdl3_renderer`
implements) so the `genie` app (`--screenshot`) and in-process C++ tests can
introspect/drive it directly through `as_automation_backend()`, rather than
through a client's automation RMI service. `capture_screenshot()` is
`capture_png()` below.

**Frame capture** (`frame_capture.hpp`, both backends, every build).
`request_frame_capture()` (any thread) hands the next finished window frame to
a callback on the render thread as top-down RGBA, with the alpha made opaque;
`capture_png()` wraps it. The Viewport calls `mark_view_region()` where it
draws the Scene or Game view, and a capture reports the regions marked in
that same frame only. The MCP `get_screenshot` tool
([../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md) 5.3a) is built on
this. The SDL_GPU readback has no wish precedent (`wish::sdl3_renderer`
targets the older `SDL_Renderer` 2D API): it downloads the swapchain texture
to a transfer buffer in a GPU copy pass, submits with a fence, waits on it,
and swizzles B/R if the swapchain is `B8G8R8A8` (common on Linux/Vulkan).

### `sdl3_gl_renderer` (`sdl3_gl_renderer.hpp/.cpp`)

`class sdl3_gl_renderer : public wish::imgui_renderer, public
deferred_capable_renderer` — a desktop OpenGL 3.3 core sibling to
`sdl3_gpu_renderer`, for environments with a working OpenGL stack but no
Vulkan driver (`SDL_GPU` has no OpenGL driver on Linux at all — Vulkan-only
there — so this backend goes through a plain `SDL_GL_CreateContext()`
instead). Same structural shape as `sdl3_gpu_renderer`: an FNV-1a
content-hash-cached `target_groups_` (one GL FBO + N `RGBA8` color textures
per shape) and
`pipeline_cache_` (one linked GL program + VAO/VBO/EBO per compiled
`gpu_pipeline_desc`, cache-keyed by GLSL source text instead of bytecode).

**Geometry and state** (spec/66 GPU-1, GPU-3). `upload_geometry()` respecifies
one of a ring of streamed buffers, so the driver keeps the old storage for
pending draws; `draw_quads()` uses one VAO, re-described only when pipeline or
buffers change, and a static 32-bit index buffer. Program, VAO, textures and
blend are set only when they differ from the last draw, which
`begin_gpu_pass()` and every function that binds a texture reset. Filtering
and wrapping come from four sampler objects, unbound again at
`end_gpu_pass()`; sampler uniforms are set once after linking. A
small self-contained set of GL 3.3-core function pointers
(`sdl3_gl_renderer::gl_functions`), loaded once via `SDL_GL_GetProcAddress()`
in `setup()`, covers everything beyond what a system GL 1.1 header declares
directly (FBO/VAO/VBO/shader/UBO calls) — deliberately *not* reusing
`imgui_impl_opengl3`'s own bundled loader (`imgui_impl_opengl3_loader.h`),
whose own header comment says not to include it a second time elsewhere.

**Shaders.** The same sources as `sdl3_gpu_renderer`, composed for GLSL 3.30
(see "Shaders") and compiled at runtime via
`glCompileShader()`/`glLinkProgram()`; `gpu_shader_desc` carries both forms.
`gpu_light_uniform::light_type` is written as a raw `int32_t`, so the
`LightingUniforms` block declares `range`/`light_type` as separate
`float`/`int` scalars, not a `vec4`.

**Sprite shaders** run here from `shader_asset::fragment_glsl()`; see "Sprite
shaders" below.

`begin_render_target()`/`end_render_target()`/`flush_draw_list()` are left
at the base no-op, mirroring `sdl3_gpu_renderer`'s identical choice. Gated
behind `GENIE_ENABLE_SDL3_GL` (default `ON`); needs only OpenGL dev
headers/libs (`find_package(OpenGL)`), no shader compiler.

**GLES 3.0 / WebGL2 profile (`GENIE_GL_ES`).** The same class also runs on
an OpenGL ES 3.0 context -- always in the browser build (`__EMSCRIPTEN__`,
spec/20_webassembly/DESIGN.md), and natively with `-DGENIE_SDL3_GL_ES=ON`.
The profile changes four things: `render/imgui_gles_backend.cpp` wraps
ImGui's GL backend and answers its `glGetIntegerv()`/`glIsEnabled()` questions
itself (in a browser each waits for the GPU process; genie sets its own state
before every use, so nothing has to be put back), ES 3.0 context attributes,
`ImGui_ImplOpenGL3_Init("#version 300 es")`, and every shader passing through
`gl_gbuffer_shaders::to_gles300()`, which swaps the `#version 330 core` line
for `#version 300 es` plus default precisions. The sources are kept in the
common subset of GLSL 3.30 core and GLSL ES 3.00 (explicit float literals, no
implicit int-to-float conversions), which
`src/render/tests/test_gl_gbuffer_shaders.cpp` checks with
`glslangValidator`. Everything else this backend uses -- MRT FBOs, `RGBA8`
textures, VAOs, UBOs, sampler objects, `glReadPixels` -- is already in WebGL2
(one blend function for all draw buffers, which is why the G-buffer blend is
the same on every target). In the browser the swap interval is 1, which makes
Emscripten pace the main loop with `requestAnimationFrame`.

**Automation.** Same `automation::automation_backend` implementation as
`sdl3_gpu_renderer` (see that section) — the only real difference is the
frame capture's readback, a plain `glReadPixels()` against the
default framebuffer right after `ImGui_ImplOpenGL3_RenderDrawData()`, with a
manual row flip (GL's bottom-left origin vs. PNG's top-down), no GPU
copy-pass/fence round trip needed.

**Raised objects** (spec/66 BUG-2). The index holds floor boxes, but an object
with a height is drawn that far up the screen. `layer::cull_rect()` grows a
query rectangle by the range of `placed_height()` over the layer's indexed
objects (`view_2d::raised_reach()`, correct in turned and isometric views);
drawing, shadow casters and picking query through it, and text checks its own
height. The range only grows until the index is rebuilt. Code that changes a
height must mark the object dirty (`pose_component::set_z()` does).

**Light limit** (spec/66 BUG-3, LGT-1). The lighting pass takes 16 lights.
While the scene's visible lights fit, all are used. Above that, Point lights
whose range misses the view are left out; if still too many, the ambient lights
are summed into one slot, then Directional lights come first and Point lights
by intensity x luminance x covered view area, the ones used last frame favoured
by 10% so the choice does not flicker (`light_selection.hpp`). Occlusion and
shadows are prepared for the chosen lights only; the rest are counted
(`lights_dropped`) and reported by the performance panel.

## Per-cell image resolution order

The geometry pass resolves a mesh cell's albedo/normal textures and tint
through a fixed precedence chain, highest first: `video_component` (see
[../16_video/DESIGN.md](../16_video/DESIGN.md); untinted) → the mesh's
current image (its frame override, set by animation playback per
[../14_animation/DESIGN.md](../14_animation/DESIGN.md), else its
`"image"`; tinted by the mesh's `"color"`). A mesh with neither draws
nothing. Click-to-select picking uses the identical order so
it always samples whatever image is actually on screen, and tries objects
front to back in the same draw order.

## Quad-tree culling (`src/spatial/quad_tree.hpp`)

`template <typename T> class quad_tree` — a generic, reusable AABB-keyed
spatial index (not mesh-cell-specific; also usable for future collision
broad-phase). A loose quadtree of heap-allocated nodes, created on demand: a node's
loose bounds are its bounds grown by half its size on every side, and an
entry descends into the child holding its centre while it fits that child's
loose bounds, so its depth follows its size and nothing straddling a split
line sticks at the root; depth is capped at 13 (about 244-unit leaves under
`layer`'s ±1,000,000 root, the measured optimum,
spec/59_main_loop_performance/DESIGN.md section 3.2); each inserted entry
is identified by an opaque monotonically-increasing `uint64_t` id (not a
raw pointer, which would dangle if a node were freed/reallocated) — a side
`unordered_map<id, node*>` makes `remove(id)` an id lookup rather than a
tree walk.

**`layer`'s render-culling instantiation** (`spec/04_scene_graph/DESIGN.md`) is a
`quad_tree<mesh_cell_ref>` (`{object*, cell_index}`) indexing one entry per
**mesh cell** (not per object — an object with a >1x1 `sprite_component` grid
gets one AABB per cell), keyed by world-space AABB.

Rebuild is lazy and **incremental**:
- **Dirty unit is a mesh cell, not a layer** — a stale cell's id is removed
  and reinserted at its new AABB; everything else is untouched.
- **Dirty propagates down the subtree** — since `pose_component` transforms
  compose down the tree, moving a parent invalidates every descendant's
  mesh-cell AABBs too. Marking dirty means: the changed object's own cells,
  plus a walk down its `"children"` subtree marking every descendant's
  cells dirty as well. A leaf object touches only its own cells (the common
  case — most moving objects are leaves); an object near the scene root
  degrades toward a full rebuild in the worst case, but never worse than an
  always-rebuild baseline.
  A component finds its object (and that object its layer) through
  `component_owner`/`object_parent` userdata, which `link_parents()` sets
  for every object and component of a subtree -- also for components
  deserialized with a scene, which `object::set_component()` never saw.
- **Texts** have a second tree (`layer::query_texts()`, one box per text,
  spec/66 REN-5), kept current by the same dirty objects. A writer that
  sets a component's field without its setter calls
  `component::note_field_write()`, as scripts and replication do.
- **Rebuild pass** runs lazily on next query: walk the dirty set, remove-
  and-reinsert each cell at its current AABB, then clear the dirty set. A
  layer with no dirty cells since its last query is a no-op.

Because the quad tree is a plain `layer` member (not `userdata`),
`clone_into()` never touches it — a cloned `layer`'s quad tree starts
empty/dirty like any freshly-constructed one and rebuilds from the clone's
own (already deep-cloned) objects on first query, with no aliasing hazard
and no custom `clone_ptr()` override needed.

## Kept sprites (`src/scene/sprite_item.hpp`)

A layer keeps what drawing needs of each sprite (spec/66 REN-3), and a sprite's
quad-tree entries name it (`mesh_cell_ref::item`). Sorting, shadow
casters and the draw loop read it instead of the object's fields: a sprite that
did not change costs a transform and four vertices.

- **Placement** (transform, floor point, height, the sort key's parts) is read
  when the object is indexed, so after every `layer::mark_dirty()`.
- **Surface** (shown image, tint, emissive, piece, shadow flags) is read when
  the sprite is next drawn after `layer::queue_sprite_sync()`, which
  `mark_dirty()` includes, after any atlas (re)load, and when a view looks from
  another side at a direction set. Only sprites that were drawn have one: it is
  184 bytes, the placement 72.

**Contract:** whoever writes a drawn field of a component tells the layer: by a
setter, `mark_owner_dirty()`, or `component::note_field_write(key)` after a
plain write. Scripts, animation, replication, remote sets and editor commands
do. A plain C++ write such as `(*sprite)["color"_key] = ...` on a sprite
already drawn is not seen until something else marks it. An object's
`"visible"` and `"sibling_order"` are read live and need no notice.

With `GENIE_CHECK_SPRITE_ITEMS=1` (set for the tests by CTest) every kept
item is compared with one read anew as it is drawn, and a difference throws,
naming the object and the field. Use it when a sprite does not follow a change.
Differences are ignored while an atlas load is being published: the next draw
reads the surface again.

## Text

`text_component`s are geometry since spec/34: each visible one adds a
`kTextCell` cell after its object's own cells in `sort_cells()`, and its
glyph quads (genie's own SDF or bitmap glyph atlas, `src/render/
text_layout.*`) are drawn into the G-buffer by the geometry shader's text
branch, chosen per vertex. Outline colour, SDF flag and outline width are a
table of up to 64 styles per run, so differently styled labels and the sprites
between them share a draw. So text sorts, blends, lights (when `"lit"`) and post-processes
like sprites. See
[../34_post_processing/DESIGN.md](../34_post_processing/DESIGN.md) section
3.8. The former post-composite ImGui overlay and its "unlit, unsorted"
trade-off are gone.

## Sprite shaders — rendering side

See [../03_assets/DESIGN.md](../03_assets/DESIGN.md) for `shader_asset`/
`sprite_component::"shader_name"`'s data model. On the rendering side, per
mesh cell in the geometry pass: `sprite_component::resolved_shader()`
resolves the mesh's shader (`nullptr` keeps the built-in pipeline). If
present, `surface_geometry_pipeline_desc()` swaps the geometry pipeline's
fragment stage for the shader's, once per loaded revision of the shader
(`shader_asset::revision()`). A shaded sprite starts its own run. Texture bindings are albedo
and normal first (0-1, always, identical to the no-shader path), then one
entry per declared shader texture (2+). Declared params are packed into a
std140 uniform buffer — `Custom` reads the mesh's `"shader_params"`;
every other usage is computed fresh from camera/viewport/the scene's
primary light.

**Output contract** (spec/28_unified_deferred_rendering/DESIGN.md section
3.7, spec/63_shader_thumbnails/DESIGN.md section 3): the generated prelude
declares the vertex shader's varyings and the three G-buffer outputs, and
`genie_finish()` writes them; no `gl_FragDepth`. `projects/demo/assets/shaders/
demo_tint.frag.glsl` is the reference shader.

A sprite shader is user content, so its pipeline is made through
`try_create_pipeline()` (`src/imgui/pipeline_guard.hpp`), like a post effect's
passes: one that does not compile is reported once and its sprites are drawn
with the built-in pipeline. The same happens on `sdl3_gl` to a complete shader
of the older form, which has no GLSL.

## Draw-call batching

The geometry pass appends every quad, in draw order, to a `geometry_list` of
**runs** (`frame_builder`, `src/render/geometry_batch.hpp`), each one
`draw_quads()` call over the frame's single upload. A run holds a table of up
to 16 textures (the built-in shader's samplers); a quad names its albedo and
normal slots in its vertices and adds what is not in the table yet (spec/66
REN-2). GLSL 3.30 and ES 3.00 cannot index samplers by a varying, so the
shader switches on the slot and samples level 0. A new run starts when

- the table is full,
- the pipeline changes (a sprite shader), or its textures or uniform block,
- the UI scissor changes,
- or a run already has 64 text styles.

Nothing is reordered. The aux pass draws the same runs with the same slots
and a second vertex stream (velocity, depth, mask). The setting
`render.batch_textures` (default 16) limits the table; 1 gives one draw per
change of texture pair, which is what the pixel tests compare against
(`src/render/tests/test_batching_backends.cpp`). The performance panel counts
why runs broke (`breaks_shader`, `breaks_texture`, `breaks_params`).
