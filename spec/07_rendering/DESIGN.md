# 07_rendering — rendering pipelines (`src/render`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture, its
render-mode parity policy, and the "Architectural decisions" establishing
that genie targets only its own renderer backends (`sdl3_gpu_renderer`,
`sdl3_gl_renderer`, `web_deferred_renderer`, all in this directory) with
`Deferred` as the primary render mode — wish's own `sdl3_renderer`/
`web_renderer` are not a supported genie configuration. `Viewport`
(`spec/06_viewport/DESIGN.md`) picks a `"render_mode"`, dispatched by `render_viewport()`
(`src/imgui/genie_ui_renderer.cpp`) to one of the two pipelines below. The
actual per-frame draw logic lives in `src/imgui/genie_ui_renderer.cpp`,
linked into `genie_core`.

## Deferred pipeline (`render_viewport_deferred()`) — primary

Used when `"render_mode"` is `"Deferred"` — genie's primary, default render
mode, run against any of `sdl3_gpu_renderer`/`sdl3_gl_renderer`/
`web_deferred_renderer`. Needs two things the simpler Forward pipeline below
cannot express: dynamic per-scene lighting (a real per-pixel `N·L` shader)
and real depth-based overlap resolution (an actual depth buffer/depth test,
so two quads
overlapping in world XY, e.g. a character partly behind a tree, interleave
correctly regardless of scene-traversal draw order).

### `deferred_capable_renderer` — a genie-owned interface

`src/render/deferred_renderer.hpp` defines a small, pure-abstract interface
implemented by both `sdl3_gpu_renderer` and `web_deferred_renderer`
alongside `wish::imgui_renderer`. It is genie-owned, not a wish change:
`wish::renderer` is already a fully public-virtual abstract base with no
special-casing anywhere in `wish::server`/`wish::standalone` (both accept a
plain `std::unique_ptr<renderer>`), so a new backend is just an ordinary
subclass — no changes to `extern/wish` were needed for either backend.

```cpp
using gpu_target_group = void*;   // opaque: a bound set of color+depth attachments
using gpu_pipeline_id  = void*;   // opaque: a compiled graphics pipeline

class deferred_capable_renderer {
 public:
  virtual ~deferred_capable_renderer() = default;
  virtual gpu_target_group begin_gpu_pass(const gpu_pass_desc&) = 0;
  virtual void end_gpu_pass() = 0;
  virtual gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc&) = 0;
  virtual void draw_gpu(gpu_pipeline_id, const void* vertex_data, int vertex_count,
      const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures,
      const void* uniform_data = nullptr, size_t uniform_bytes = 0) = 0;
  virtual ImTextureID gpu_target_texture(gpu_target_group, int color_index) = 0;
  virtual ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) = 0;
};
```

Also declares a small dynamic-texture extension (`create_dynamic_texture()`/
`update_dynamic_texture()`/`dynamic_texture_handle()`/
`destroy_dynamic_texture()`) used by video playback to upload a per-frame
CPU RGBA buffer each tick — see [../16_video/DESIGN.md](../16_video/DESIGN.md) for
why its handle type is distinct from `ImTextureID` and how it's driven.

It knows nothing about "albedo," "normal," or "light" — only "N color
attachments," "a compiled pipeline for these bytes/layout," "draw this
vertex data." All scene-specific meaning lives in
`render_viewport_deferred()`, which `dynamic_cast`s the active
`wish::imgui_renderer&` to this interface; a null result (the active
renderer doesn't implement it) is the same safe-no-op the Forward pipeline
below falls back to.

### Scene-graph inputs

**Per-layer views (camera parallax).** Every world-to-screen conversion goes
through `view_2d` (`src/math/view_2d.hpp`). Both pipelines build one base view
from the camera and draw each layer with `layer_view(base, layer)`: culling
(`visible_rect()`), vertex positions, particles, text and the editor
overlays all use the layer's own view. Lights are projected into the
reference plane on the CPU (position `camera + (p - camera) * s`, range
`range * s`) so the lighting shader still reconstructs pixels with the base
camera. Depth and layer `"order"` are unchanged by distance. See
[../25_camera_parallax/DESIGN.md](../25_camera_parallax/DESIGN.md).

- **`light_component`** (`spec/04_scene_graph/DESIGN.md`) — world position/direction
  derived from the owning `object`'s pose, never stored redundantly. Not
  inserted into any spatial index (a light has no mesh cell); the lighting
  pass below walks every light in the scene's visible layers each frame via
  `layer::for_each_descendant()` (visits every object regardless of whether
  it carries a mesh cell — needed since light objects have none).
- **`material_asset::"image"`** (`spec/03_assets/DESIGN.md`) — resolves to up
  to three textures (albedo/normal/depth); a missing channel gets a shared
  flat-normal/zero-depth placeholder via `create_solid_texture()` instead of
  a shader branch, so the fragment shader always samples three textures
  unconditionally.
- **`pose_component::"depth"`** — the geometry pass's base depth for an
  object's quad (what lighting sees); the depth *test* maps it into the
  layer's depth slice (below).
- **`layer::"sort_mode"`** and the pose's `"sort_order"`/`"sort_offset"` —
  a sorted layer's draw order, turned into rank depths
  ([../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)).

### Geometry pass

`begin_gpu_pass({width, height, color_count=3, depth_stencil=true})` — three
color attachments (albedo, normal, depth-as-color) plus a real depth-stencil
target. For each visible mesh cell: resolves the material's atlas image,
reads `pose_component::"depth"` as the quad's base depth, builds 4 vertices
(world → screen → clip-space NDC, `u`/`v` lerped within the resolved atlas
sub-rect) and appends them into a batch grouped by GPU state (see
"Draw-call batching" below) instead of issuing `draw_gpu()` per cell. The
geometry fragment shader writes albedo·tint / normal / `base_depth +
depth_offset` to the three color targets, and
`depth_bias + depth_scale * clamp(base_depth + depth_offset, 0, 1)` as the
real fragment depth output (`gl_FragDepth`).

**Per-layer depth slices** ([../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)
section 6.3). Every visible layer owns a disjoint slice of `[0, 0.999]`,
later layers nearer, so layer order holds in Deferred exactly as in
Forward although all layers share one depth buffer and batches cross
layers. A `Depth` layer passes its slice as `depth_bias`/`depth_scale`, so
overlapping quads inside it still interleave by per-pixel depth; a sorted
layer passes each item's slice-mapped rank depth as `depth_bias` with
`depth_scale = 0`, which makes the depth test reproduce its sort order.
The depth colour target keeps the unmapped value, so lighting is
unaffected.

**Emissive.** Each geometry vertex carries `(x, y, u, v, base_depth,
emissive, depth_bias, depth_scale)` — `emissive` from the `material_asset` or the
`animated_mesh_component` (video: 0). The fragment shader writes the
normal target's alpha as `1 - emissive`. Albedo alpha already carries
transparency and custom material shaders fill every channel of the depth
target with `final_depth`, so the normal alpha is the one free slot, and
existing material shaders (which write 1.0) stay fully lit.

**Conventions** (verified on `sdl3_gpu`, spec/26_genie_app_and_demos/DESIGN.md
section 5.2): world +y points down the screen; normals use image axes (+x
right, +y down, +z toward larger depth, where lights sit); a larger depth
value is further back.

**Depth range.** A `Depth` layer's `base_depth + depth_offset` is clamped
to `[0, 1]` before it is mapped into the layer's slice, so out-of-range
values flatten within their own layer instead of leaking into a
neighbour's or failing against the clear value. Keep pose depths inside
`[0, 1]` minus the depth texture's own maximum offset to keep per-pixel
interleaving inside a layer.

### Lighting pass

`begin_gpu_pass({width, height, color_count=1, depth_stencil=false})`.
Collected lights (capped array of 16 — scoped the same way
`light_component` itself has no spatial index, since dynamic per-scene
lighting at this scale doesn't need one) are packed into a uniform struct
alongside the camera's position/zoom/viewport size (so the lighting
fragment shader can reconstruct each pixel's world XY from screen UV). A
full-screen quad samples the geometry pass's three G-buffer textures plus
this uniform buffer; the fragment shader sums each light's `N·L`-weighted,
range-attenuated contribution. `light_type` 2 (`"Ambient"`) adds `color *
intensity` unconditionally. A directional light's `dir.xy` is its direction
times `cos(elevation)` and `dir.z = sin(elevation)`, so `light_dir =
normalize(-dir.xy, dir.z)` (elevation 0 reproduces the old horizontal-only
light). The output is `mix(albedo * lit, albedo, 1 - normal.a)` — emissive
texels keep their albedo.

**Texture filtering.** `deferred_capable_renderer::set_texture_filter(tex,
Nearest)` marks a texture for point sampling; `resolve_atlas_page_texture()`
registers every page of an atlas whose manifest says `"filter": "nearest"`.
`sdl3_gpu_renderer::draw_gpu()` binds a second, nearest `SDL_GPUSampler` for
such textures; `sdl3_gl_renderer::draw_gpu()` sets `GL_NEAREST` on the
texture object at bind; `web_deferred_renderer` sets bit 30 of the texture id
in `GEOMETRY_DRAW`/`PARTICLE_DRAW` (`kNearestTextureIdFlag`) and `client.js`
binds a WebGL2 sampler object for it. The forward path brackets such quads
with ImGui's `DrawCallback_SetSamplerNearest`/`Linear` callbacks when the
ImGui backend provides them.

**Composite**: `ImGui::ImageWithBg(lit_tex, ..., tint_col=(gamma,gamma,gamma,1))`
— `"gamma"` applied as a flat per-channel brightness multiply (see
"Post-process" under the Forward pipeline below for why this approximation
was chosen). `"scene_will_render"` dispatches before the geometry
pass; `"scene_rendered"` dispatches after the geometry, lighting, *and*
particle passes all complete.

### Particle pass

A third pass, only opened when the scene has any live particles, run after
the lighting pass ends: `begin_gpu_pass({width, height, color_count=1,
depth_stencil=false, load_existing_color=true, depth_source=gbuffer})` —
`load_existing_color`/`depth_source` are `gpu_pass_desc` fields this pass is
the only caller of, letting it composite onto the lighting pass's own
1-color target (same cached group, same shape) while depth-testing against
the geometry pass's depth-stencil attachment instead of allocating its own.
Particles are collected scene-wide (not per-cell/per-layer like the passes
above), each with its emitter's depth mapped into its layer's slice (on a
sorted layer, the emitter's own rank, just in front of its object), CPU-
sorted back-to-front by that depth, written by the particle fragment shader
as `gl_FragDepth` for the depth test, and drawn through a
`blend_enabled` pipeline (`depth_test=true, depth_write=false`) — real alpha
blending, unlike the geometry/lighting passes above, which need none (an
opaque G-buffer and a full-screen composite respectively). Full detail
(vertex format, batching, the web backend's wire message and depth-
attachment reuse) lives in [../19_particles/DESIGN.md](../19_particles/DESIGN.md)'s
"Rendering integration & scope" section, since it's driven entirely by that
subsystem, not a general-purpose rendering primitive other features use yet.

### Shaders

Six GLSL `#version 450` sources (`src/imgui/shaders/*.glsl`):
`geometry.vert/frag.glsl`, `lighting.vert/frag.glsl`, `particle.vert/frag.glsl`.
Compiled to SPIR-V at build time via `glslc` and embedded as C++ byte arrays
(`cmake/CompileShader.cmake`/`cmake/bin2header.cmake`); `genie_shaders.hpp/.cpp`
wraps the generated headers so `genie_ui_renderer.cpp` never references
build-directory paths directly. `web_gbuffer_shaders.hpp` (GLSL ES 300) and
`gl_gbuffer_shaders.hpp` (desktop `#version 330 core`) hand-port the same six
shaders as runtime-compiled string constants for `web_deferred_renderer`/
`sdl3_gl_renderer` respectively — no build step for either. Uniform structs
(`gpu_light_uniform`, etc.) are hand-packed to match each shader's `std140`
layout by construction (verified via `static_assert` on struct size) — there
is no automated cross-check between the three independently-maintained
shader sources; keep them in sync by hand if any changes.

### Clip-space orientation

genie's world is Y-down, like screen space: a light at world y=-220 sits
toward the top of the viewport and lights the quads above the origin.
`render_viewport_deferred()`'s `to_clip()` (and the particle pass's copy)
maps screen Y straight through to NDC, so NDC y=-1 is the screen's top row.
**Contract:** each backend's vertex shaders must turn that into
"render-target row `v=0` is the screen's top". The lighting pass
reconstructs each pixel's world position from `v_uv * viewport_size`, and the
composite's `ImageWithBg()` uses plain `(0,0)-(1,1)` UVs, so both assume
this orientation.

| Backend | NDC / texture origin | Vertex shader Y |
|---|---|---|
| `sdl3_gl_renderer`, `web_deferred_renderer` | Y-up / bottom-left (GL, WebGL2) | as-is |
| `sdl3_gpu_renderer` | Y-up / top-left (SDL_GPU) | negated (`src/imgui/shaders/*.vert.glsl`) |

Getting this wrong does not show up in the composited quads. The lighting
pass's full-screen quad flips the image a second time, so the quads still
look upright, but each pixel is lit as if it sat at its vertical mirror
position. Particles and the G-buffer debug views come out flipped too.
`sdl3_gpu` and `web_deferred` both had this bug until the orientation was
pinned down (both lit the bottom of the demo instead of the top).
Regression tests: `tests/test_demo_lighting.cpp` (`sdl3_gl`/`sdl3_gpu`)
and `tests/web/web_deferred_lighting.test.mjs` (`web_deferred`).

## Forward pipeline (`render_viewport_forward()`) — fallback only

Used when `"render_mode"` is `"Forward"`. Draws each visible mesh cell as
one alpha-blended textured quad, with no lighting and no real depth test —
overlap is resolved purely by draw order: layers in `"order"`, and within a
layer the `"sort_mode"` order (`sort_cells()`, or for `Depth` layers pose
depth back to front, ties by texture). This path exists
as a fallback for a renderer that cannot support the deferred G-buffer
pipeline; it is **not exercised by either of genie's own renderers today**
(see below) and carries no testing requirement. New scene-graph rendering
features are not required to implement a Forward-mode code path.

**Offscreen render target.** `imgui_renderer` exposes `begin_render_target(w,
h)`/`end_render_target()` (a wish-level primitive with no knowledge of
genie's scene concept) plus `flush_draw_list(draw_list, w, h)` — needed
because ImGui normally accumulates one draw list per window and flushes it
once per frame, so draws issued between `begin_render_target()`/
`end_render_target()` would otherwise land on the window backbuffer instead
of the offscreen texture. `render_viewport_forward()` builds its own
`ImDrawList` via `ImGui::GetDrawListSharedData()`, populates it with
`AddImageQuad()` calls, and flushes it directly while the offscreen target
is active. Base `imgui_renderer` implementation of both primitives is a
no-op (headless-safe) — this is the state all three of `sdl3_gpu_renderer`,
`sdl3_gl_renderer`, and `web_deferred_renderer` leave it at, since none
implements the Forward path today. A renderer that needs Forward mode to
actually draw would have to implement these two primitives itself; no such
renderer exists in genie currently.

**Query + draw** (`render_viewport`):
1. Computes the camera's world-space visible rect from `camera_position`/
   `camera_zoom` and the viewport's size.
2. Queries each visible layer's quad-tree (below) for overlapping mesh
   cells.
3. For each hit, builds the cell's four world-space corners from
   `object::world_transform()` applied to `mesh_component::local_cell_rect()`
   (rotation-aware), converts to screen space, and calls
   `ImDrawList::AddImageQuad(tex, p1..p4, uv1..uv4, tint)` — `uv1..uv4` are
   the cell's proportional slice of the resolved atlas image for a >1x1
   mesh grid; `tint` is the resolved `material_asset`'s `color` field.
4. Draws happen into the manually-built `ImDrawList`, clipped to the
   viewport rect, then submitted via `flush_draw_list()` while the offscreen
   target is still active.
5. Layers are drawn back-to-front by `"order"`, via
   `scene::for_each_layer_ordered()` (`spec/04_scene_graph/DESIGN.md`).

Each hit's texture is resolved/GPU-uploaded lazily via
`imgui_renderer::get_or_load_texture()`, cached on the `texture_asset`
instance so later frames skip the lookup.

**Post-process.** `"gamma"` is applied as the composite's
`ImGui::Image()`/`ImageWithBg()` tint color (`ImVec4(gamma, gamma, gamma,
1.0)`) rather than a backend-specific texture-color-mod call — ImGui's tint
parameter is itself a per-vertex color multiply over the sampled texture,
giving the identical effect while keeping `render_viewport` backend-
agnostic. This is a flat per-channel brightness approximation, not true
per-pixel gamma correction.

**Frame events.** `render_viewport` dispatches
`event_manager->send("scene_will_render"_key, ...)` right after
`begin_render_target()` succeeds, before the draw loop, and
`"scene_rendered"_key` right after `end_render_target()` (see
`spec/08_events/DESIGN.md`). A session with more than one `Viewport` fires both
channels once per `Viewport` per frame, not once per frame session-wide.

## Renderer backends

**Per-frame manager tick.** All three backends below override
`wish::renderer::render_server_frame()` (called once per frame by
`wish::standalone::render_loop()`, before any session's UI tree renders) to
call `genie::update_session()` (`src/imgui/genie_ui_renderer.cpp`) once per
session, under that session's write lock. This is what ticks every
session-scoped manager exactly once per frame -- `render_viewport_forward()`/
`render_viewport_deferred()` themselves only ever draw whatever state
`update_session()` left the scene in, so a scene shown by zero, one, or
several `Viewport`s in the same frame is simulated exactly once either way.
See `update_session()`'s own doc comment for the full manager tick order.

### `sdl3_gpu_renderer` (`sdl3_gpu_renderer.hpp/.cpp`)

`class sdl3_gpu_renderer : public wish::imgui_renderer, public
deferred_capable_renderer` — a fully generic `wish::renderer` built on
`SDL_GPU` (SDL3's explicit graphics API: `SDL_GPUDevice`, MRT color
attachments, a real depth-stencil target). Implements the ordinary
`renderer`/`imgui_renderer` contract (`setup()`/`teardown()`,
`should_quit()`/`poll_events()`, `begin_frame()`/`end_frame()`,
`get_or_load_texture()`, `get_or_load_font()`) plus the five
`deferred_capable_renderer` methods against
`SDL_CreateGPUShader`/`SDL_CreateGPUGraphicsPipeline`/
`SDL_BeginGPURenderPass`/`SDL_DrawGPUIndexedPrimitives`, with pipeline/pass
creation keyed by an FNV-1a content hash so repeated per-frame calls reuse
cached objects instead of recreating them. G-buffer color targets use
`R8G8B8A8_UNORM`; the depth-stencil target uses `D32_FLOAT`.
`begin_render_target()`/`end_render_target()`/`flush_draw_list()` (the
forward-only virtuals) are left at the base no-op — not required for
deferred rendering. Gated behind `GENIE_ENABLE_SDL3_GPU` (default `ON`).

**Automation.** Implements `wish::automation::automation_backend` (same
`#ifdef WISH_AUTOMATION_ENABLED`-gated interface `wish::sdl3_renderer`
implements) so a windowed session (`genie_create_windowed()`, see
`include/genie_client_c.h`'s "Automation" section) can be introspected/driven
directly: the session's `genie::server` runs in the same process, so every
`genie_automation_*` C ABI call reaches straight into its active renderer
rather than through the client's automation RMI service (which would
deadlock -- see `src/genie_client_c.cpp`). `capture_screenshot()`'s readback has
no wish precedent to reuse (`wish::sdl3_renderer` targets the older
`SDL_Renderer` 2D API) — it downloads the swapchain texture to a transfer
buffer via a GPU copy pass, submits with a fence, waits on it, then
PNG-encodes (swizzling B/R first if the swapchain's queried format is
`B8G8R8A8`, common on Linux/Vulkan).

### `sdl3_gl_renderer` (`sdl3_gl_renderer.hpp/.cpp`)

`class sdl3_gl_renderer : public wish::imgui_renderer, public
deferred_capable_renderer` — a desktop OpenGL 3.3 core sibling to
`sdl3_gpu_renderer`, for environments with a working OpenGL stack but no
Vulkan driver (`SDL_GPU` has no OpenGL driver on Linux at all — Vulkan-only
there — so this backend goes through a plain `SDL_GL_CreateContext()`
instead). Same structural shape as `sdl3_gpu_renderer`: an FNV-1a
content-hash-cached `target_groups_` (one GL FBO + N `RGBA8` color textures +
an optional `DEPTH_COMPONENT32F` depth texture per shape) and
`pipeline_cache_` (one linked GL program + VAO/VBO/EBO per compiled
`gpu_pipeline_desc`, cache-keyed by GLSL source text instead of bytecode). A
small self-contained set of GL 3.3-core function pointers
(`sdl3_gl_renderer::gl_functions`), loaded once via `SDL_GL_GetProcAddress()`
in `setup()`, covers everything beyond what a system GL 1.1 header declares
directly (FBO/VAO/VBO/shader/UBO calls) — deliberately *not* reusing
`imgui_impl_opengl3`'s own bundled loader (`imgui_impl_opengl3_loader.h`),
whose own header comment says not to include it a second time elsewhere.

**Shaders.** Unlike `sdl3_gpu_renderer`'s build-time SPIR-V compile,
`src/render/gl_gbuffer_shaders.hpp` hand-authors the six geometry/lighting/
particle shaders as `#version 330 core` string constants, compiled at
runtime via `glCompileShader()`/`glLinkProgram()` — the same no-build-step
model `web_gbuffer_shaders.hpp` already established for its GLSL ES 300
variant, and populated into a new `gpu_shader_desc::glsl_desktop_source`
field alongside the existing `bytecode`/`glsl_es300_source` ones. One
deliberate deviation from `src/imgui/shaders/lighting.frag.glsl`: the
`LightingUniforms` block's `range`/`light_type` pair is declared as separate
`float`/`int` scalars, not a single `vec4` with `.y` reinterpreted as a
float — `gpu_light_uniform::light_type` is written as a raw `int32_t`
(`genie_ui_renderer.cpp`), so reading it back as a `vec4` component would
reinterpret its bit pattern as a near-zero subnormal float instead of the
intended 0/1 value; declaring it `int` reads the same raw bytes correctly,
at identical std140 offsets/size.

**No per-material custom shader support (yet).** `shader_asset` only carries
`fragment_spv()`/`fragment_es300_source()`, no desktop-GLSL equivalent, so
`material_geometry_pipeline_desc()` never overrides this backend's fragment
source — every material falls back to the built-in geometry fragment shader
here, the same documented fallback an sdl3-only or web-only material shader
already takes on whichever backend it doesn't cover (see "Material shaders"
below).

`begin_render_target()`/`end_render_target()`/`flush_draw_list()` are left
at the base no-op, mirroring `sdl3_gpu_renderer`'s identical choice. Gated
behind `GENIE_ENABLE_SDL3_GL` (default `ON`); needs only OpenGL dev
headers/libs (`find_package(OpenGL)`), no shader compiler.

**GLES 3.0 / WebGL2 profile (`GENIE_GL_ES`).** The same class also runs on
an OpenGL ES 3.0 context -- always in the browser build (`__EMSCRIPTEN__`,
spec/20_webassembly/DESIGN.md), and natively with `-DGENIE_SDL3_GL_ES=ON`.
The profile only changes four things: ES 3.0 context attributes,
`ImGui_ImplOpenGL3_Init("#version 300 es")`, `glClearDepthf` instead of
`glClearDepth`, and every shader passing through
`gl_gbuffer_shaders::to_gles300()`, which swaps the `#version 330 core` line
for `#version 300 es` plus default precisions. There is no second copy of
the shaders: the six sources are kept in the common subset of GLSL 3.30
core and GLSL ES 3.00 (explicit float literals, no implicit int-to-float
conversions), which `src/render/tests/test_gl_gbuffer_shaders.cpp` checks
with `glslangValidator`. Everything else this backend uses -- MRT FBOs,
`RGBA8`/`DEPTH_COMPONENT32F` textures, VAOs, UBOs, `glReadPixels` -- is
already in WebGL2. In the browser the swap interval is 1, which makes
Emscripten pace the main loop with `requestAnimationFrame`.
Per-material custom shaders stay unsupported on this profile for now,
although `shader_asset::fragment_es300_source()` is the same language.

**Automation.** Same `automation::automation_backend` implementation as
`sdl3_gpu_renderer` (see that section) — the only real difference is
`capture_frame_png()`'s readback, a plain `glReadPixels()` against the
default framebuffer right after `ImGui_ImplOpenGL3_RenderDrawData()`, with a
manual row flip (GL's bottom-left origin vs. PNG's top-down), no GPU
copy-pass/fence round trip needed.

### `web_deferred_renderer` (`web_deferred_renderer.hpp/.cpp`)

Brings deferred rendering to the browser (`--renderer web_deferred`) via
WebGL2 multiple-render-targets (`gl.drawBuffers`) and a real depth-stencil
renderbuffer — preferred over WebGPU since it's the same API family the
existing ordinary-widget path already depends on, with no need to
verify WebGPU availability in the automation module's headless Chromium.
Subclasses `wish::imgui_renderer` directly (not `wish::web_renderer`, whose
frame/texture-streaming orchestration has no protected/virtual extension
seam), `deferred_capable_renderer`, and `web_input_source`
(`spec/12_input/DESIGN.md`'s multitouch/gesture/accelerometer section); reuses
wish's public `web/civetweb_server.hpp` and `web/draw_protocol.hpp`
unmodified for its HTTP/WebSocket listener, ordinary-widget streaming, and
(as of that feature) touch/`devicemotion` decoding — `begin_frame()`'s
existing input-message switch routes `touch_down`/`touch_move`/`touch_up`/
`touch_cancel`/`motion` into two small buffers instead of ImGui `io`
(they aren't ImGui input concepts), drained by `poll_touch_samples()`/
`poll_motion_sample()` once per frame from `genie_ui_renderer.cpp`'s
`input_manager` bridge.

Adds three new wire message types (`GEOMETRY_DRAW`, `LIGHTING_DRAW`,
`PARTICLE_DRAW` — the last added in the particle system's alpha-blended
rendering milestone, `spec/19_particles/DESIGN.md`, `src/render/web_gbuffer_protocol.hpp/.cpp`)
in a disjoint byte range on the same WebSocket connection, each carrying its
target group's id/width/height so the browser client
(`resources/embedded/web_deferred/client.js`) lazily allocates/resizes that
group's framebuffer. `PARTICLE_DRAW` additionally carries a
`depth_source_group_id`, since it borrows another group's depth-stencil
attachment for occlusion rather than allocating its own — the browser
temporarily reattaches that renderbuffer to the target FBO for the draw,
detaching it again afterward.

**Fixed-function, not dynamically compiled.** Only three pipelines ever
exist (geometry, lighting, particle — the last two both use one color
target, disambiguated by `gpu_pipeline_desc::blend_enabled`, which only the
particle pipeline sets), so `create_gpu_pipeline()` doesn't compile
anything — it returns a stable id tagged by pipeline kind, and the JS client
hardcodes all three GLSL ES 300 programs at startup, always using them
regardless of what `gpu_shader_desc` a call carried. **Consequence: a
material's custom fragment logic has no visual effect on `web_deferred`** —
it always renders through the built-in fixed geometry shader on this
backend (see "Material shaders" below). This is why the texture binding
order is "fixed three,
then appended" rather than freely reorderable: the JS client always binds
`texture_ids[0..2]` as albedo/normal/depth no matter what a pipeline was
created with.

Texture ids share one 32-bit namespace: `gpu_target_texture()` encodes
`(group_id, color_index)` with the top bit set, disambiguating a G-buffer
attachment from an ordinary uploaded texture id (always small). No
persistent browser resource cache, no OS clipboard bridging, and no ordinary
offscreen-target support (mirroring `sdl3_gpu_renderer`'s identical choice).
Carries the same `#ifdef WISH_AUTOMATION_ENABLED`-gated hooks
`wish::web_renderer` has, so `AutomationClient` works against a
`Deferred`-mode `Viewport` exactly as it does against a `Forward`-mode one.
Gated behind `GENIE_ENABLE_WEB_DEFERRED` (default `ON`, requires
`WISH_ENABLE_WEB=ON`).

## Per-cell image resolution order

Both draw loops resolve a mesh cell's albedo/normal/depth texture through a
fixed precedence chain, highest first: `video_component` (see
[../16_video/DESIGN.md](../16_video/DESIGN.md)) → `animated_mesh_component` (see
[../14_animation/DESIGN.md](../14_animation/DESIGN.md)) → `material_component`
(the baked-atlas path documented above). Whichever image-producing component
is present on an object wins; click-to-select picking uses the identical
order so picking always samples whatever image is actually on screen.

## Quad-tree culling (`src/spatial/quad_tree.hpp`)

`template <typename T> class quad_tree` — a generic, reusable AABB-keyed
spatial index (not mesh-cell-specific; also usable for future collision
broad-phase). A loose quadtree of heap-allocated nodes; each inserted entry
is identified by an opaque monotonically-increasing `uint64_t` id (not a
raw pointer, which would dangle if a node were freed/reallocated) — a side
`unordered_map<id, node*>` makes `remove(id)` an id lookup rather than a
tree walk.

**`layer`'s render-culling instantiation** (`spec/04_scene_graph/DESIGN.md`) is a
`quad_tree<mesh_cell_ref>` (`{object*, cell_index}`) indexing one entry per
**mesh cell** (not per object — an object with a >1x1 `mesh_component` grid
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
- **Rebuild pass** runs lazily on next query: walk the dirty set, remove-
  and-reinsert each cell at its current AABB, then clear the dirty set. A
  layer with no dirty cells since its last query is a no-op.

Because the quad tree is a plain `layer` member (not `userdata`),
`clone_into()` never touches it — a cloned `layer`'s quad tree starts
empty/dirty like any freshly-constructed one and rebuilds from the clone's
own (already deep-cloned) objects on first query, with no aliasing hazard
and no custom `clone_ptr()` override needed.

## Text overlay (shared, mode-agnostic — `render_text_overlay()`)

`text_component`s are drawn by one function, called from **both**
`render_viewport_forward()` and `render_viewport_deferred()` right after
each mode's own composite call — the concrete instance of the render-mode
parity policy: there is no separate "deferred text" implementation to keep
in sync, and a third render mode added later only needs the same call added
after its own composite.

**Why an overlay, not baked into either path's offscreen texture.** Baking
text into either path would mean building a whole new font-atlas-sampling
GPU shader pipeline for the deferred path (glyph rendering needs ImGui's own
font atlas, inaccessible to the deferred path's custom pipelines) or adding
brand-new render-target/flush support to `sdl3_gpu_renderer` just for this.
Instead, `render_text_overlay()` draws directly onto the current window's
draw list via `ImGui::GetWindowDrawList()` — the same draw list every other
wish widget already flows through — so it needs no new GPU support anywhere.

**Deliberate trade-off**: text lands *after* each path's composite, so it is
never affected by `"gamma"` and never lit by the deferred lighting pass —
an unlit, always-crisp overlay in both modes alike, consistently (not an
asymmetry between them). This avoids a disproportionate amount of new GPU
work for a cosmetic difference; revisit if a scene ever specifically wants
text affected by scene lighting/post-process.

Per-object algorithm, run once per visible layer via
`layer::for_each_descendant()` (no quad-tree — a text label has no mesh-cell
shape to hang an entry off of): skip if no `TextComponent` or empty text;
resolve font (skip if unresolved or not yet GPU-uploaded); compute world AABB
via `text_component::local_rect()` → `object::world_transform()` →
`transform2d::transform_rect()`; cull against the camera rect; convert to
screen space and offset by the composite image's on-screen position
(`ImGui::GetItemRectMin()`); font pixel size = `font_asset::size` times the
ratio of the box's on-screen height to its local height (folding in camera
zoom, object scale, and rotation-driven AABB growth all at once — text
visually scales with the camera and the object's transform); tint via the
component's `color` field; `PushClipRect()` to the box's absolute screen rect
with `intersect_with_current_clip_rect=false` (**required, not cosmetic** —
an ancestor's unrelated clip rect would otherwise silently discard the text
entirely), then `AddText(..., wrap_width=box width)`, then `PopClipRect()`.

## Material shaders — rendering side

See [../03_assets/DESIGN.md](../03_assets/DESIGN.md) for `shader_asset`/
`material_asset::"shader_name"`'s data model. On the rendering side, per
mesh cell in the geometry pass: `material_asset::resolved_shader()`
resolves the material's shader (`nullptr` falls straight back to the
untouched built-in fixed pipeline/3-texture binding — zero behavior change
for scenes with no shader). If present, the geometry pipeline's fragment
stage is swapped for the shader's (only for whichever backend the shader
supplies a usable stage for — a web-only or sdl3-only shader falls back to
the built-in fragment shader on the backend it doesn't cover);
`create_gpu_pipeline()` on both dynamic-pipeline-compiling backends already
content-hashes shader source for its cache key, so no cache-layer change was
needed. Texture bindings are albedo/normal/depth first (0-2, always,
identical to the no-shader path), then one entry per declared shader texture
(3+). Declared params are packed into a std140-layout uniform buffer —
`Custom` reads the material's `"shader_params"`; every other usage is
computed fresh from camera/viewport/the scene's primary light.

**Depth contract.** A material fragment shader writes `gl_FragDepth` itself,
so it must apply the same mapping as the built-in one:
`v_depth_bias + v_depth_scale * clamp(final_depth, 0.0, 1.0)` (inputs at
locations 3 and 4). A shader that writes the raw depth ignores layer order
and sorted-layer ranks ([../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)
section 6.3).

**`web_deferred_renderer` is fixed-function** (see above) — a material's
custom fragment logic and `"params"` have no visual effect there today; the
web wire protocol doesn't even carry uniform bytes for a `GEOMETRY_DRAW`
message. This is a real, current limitation, not an oversight — bringing
genuine per-material shaders to `web_deferred` needs dynamic WebGL2 program
compilation and a wire-protocol extension, not yet implemented.

**`sdl3_gl_renderer` has no custom-shader support either** (see its own
subsection above), for a different reason than `web_deferred`: it's a real
dynamic GL program compiler, but `shader_asset` has no desktop-GLSL source
field yet (only `fragment_spv()`/`fragment_es300_source()`), so it always
takes the same "backend this shader doesn't cover" fallback path a web-only
or sdl3-only shader already takes on the backend it doesn't supply a stage
for — no wire-protocol limitation, just a missing source field, addable
later the same way `glsl_es300_source` was.

## Draw-call batching

**Forward path.** ImGui already merges consecutive `AddImageQuad()` calls
sharing one texture into a single `ImDrawCmd`. Within each layer (layer
order itself stays back-to-front — layers are still the real compositing
boundary in forward mode, which has no depth buffer), the query result is
collected into resolved per-cell draw data, `std::stable_sort`ed by resolved
albedo texture id, then emitted in that order — consistent with the
existing "no particular guaranteed order" contract for objects within one
layer.

**Deferred path** — the larger win, needing no interface change:
`draw_gpu()` already accepted an arbitrary vertex/index count, it was only
ever *called* one quad at a time. A `geometry_batch_key` (pipeline id +
resolved texture ids + uniform bytes, FNV-1a hashed) accumulates every
visible quad's vertices/indices into a shared batch instead of calling
`draw_gpu()` per quad, starting a new chunk of the same key once appending
would exceed the 16-bit index limit (`kMaxQuadsPerBatch = 16000`). Because
the deferred path's overlap correctness comes from a real depth test rather
than draw order (layer order included, via per-layer depth slices),
quads can be freely reordered and merged **across layers**,
not just within one — a strictly larger batching opportunity than forward
gets. One `draw_gpu()` call is issued per accumulated batch after the full
scene walk. `web_deferred_renderer`'s `draw_gpu()` override already forwards
the same generic vertex/index vectors into its wire encoder, so this
collapses per-quad `GEOMETRY_DRAW` messages into one-per-batch with no
changes needed on that backend.

Per-vertex tint in the deferred path and true GPU instancing remain out of
scope — a shared vertex buffer per batch already collapses the bottleneck
this targeted (draw-call count / distinct GPU states), not per-vertex
bandwidth.
