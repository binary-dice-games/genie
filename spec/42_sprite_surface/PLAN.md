# 42_sprite_surface -- implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; update this
plan before diverging from it and tag each step's result when done.

Every step leaves the build and tests green. Steps 2-6 add the new surface
beside the material path, step 7 moves the demo content onto it, and step 8
deletes the material path. Until step 8 the renderer accepts both, with the
mesh's own image taking precedence over a `MaterialComponent`.

Before each step, search `src/`, `app/`, `tools/`, `tests/`, `bindings/`,
`projects/` and `docs/` for the names the step changes: the lists below
name the known users, not necessarily all of them.

## 1. Baseline -- [done]

**Goal:** reference pixels and facts to check the migration against.

**Deliverables:**
- Screenshots of every demo scene on `sdl3_gpu` and `sdl3_gl`, taken with
  the `tests/test_demo_lighting.cpp` mechanism
  (`GENIE_DEMO_SCREENSHOT_DIR`) from the commit before this project, kept
  outside the repo; the scene list and commit recorded here.
- Record here what the scene loader and prefab instantiation do today with
  an unregistered component class (DESIGN D4).

**Tests:** none (measurement only).

**Result:** baseline commit `9d6a8c8`. 21 demo scenes: animation, audio,
camera, hub, input, lighting, loading, multiplayer, navigation, particles,
physics, prefabs, scripting, sprites, text_ui, tilemap, tilemap_hex,
tilemap_iso, tilemap_platformer, triggers, video; 42 screenshots, all
exits 0 (45 frames each). Between two baseline runs, static scenes differ
in 0% of pixels; particles, lighting and video differ in up to ~4% of
pixels by more than 8/255 (animation timing), so comparisons use that
noise floor. Video also varies with decode timing. Baseline `ctest`: 2398
tests, one pre-existing failure (`PropertyAnimationTest.NearestComponentWins`).
Unknown component classes (D4): the scene loader keeps them as inactive
data and logs one warning per class (`warn_unknown_components()` in
`src/scene/scene.cpp`); the prefab codec skips them with a logged warning
(`src/scene/prefab_codec.cpp`). Neither fails the load.

## 2. Mesh surface fields -- [done]

**Goal:** `MeshComponent` holds and resolves a complete surface.

**Deliverables:**
- `mesh_component`: fields `"image"`, `"emissive"`, `"shader_name"`,
  `"shader_params"`, `"shader_textures"` (DESIGN 3.1; the last two `Hidden`
  on the prototype, D5); `"color"` description updated (no longer
  multiplied with a material, once step 8 lands).
- Bison methods `set_image()`, `set_shader_name()`, `current_image()`,
  each the field's `ScriptSetter`/`AssetRef` setter; caches checked against
  the field on every call, so raw writes need no hook.
- C++: `resolved_atlas(am)` (cached per atlas path, resolved with `load()`),
  `resolved_shader(am)` with params/textures rebuild.
- Move `material_asset::rebuild_shader_bindings()` into a free helper
  (`src/assets/shader_bindings.{hpp,cpp}`) used by both `material_asset`
  and `mesh_component` until step 8.

**Tests:** defaults; `set_image()`/raw write invalidates the atlas cache;
same-atlas image change does not re-resolve; shader assignment synthesizes
params, carries same-named values forward and clears on empty name;
`"shader_params"` survives scene save/load and `clone_ptr()` with values
intact; `current_image()` without override returns `"image"`.

**Result:** as planned. Shader texture slots on the mesh hold texture
paths (resolved with `load()` at draw time) rather than asset pointers, so
nothing asset-shaped is serialized; saved params are kept until the shader
is `"loaded"` (a scene names its shader before it loads). Tests in
`src/scene/tests/test_scene_classes.cpp` and
`src/assets/tests/test_asset_manager.cpp`.

## 3. One surface path in the renderer -- [done]

**Goal:** static sprites draw, shadow and pick from the mesh surface.

**Deliverables:**
- `genie_ui_renderer.cpp`: `resolve_surface(obj)` replaces `resolve_visual`
  for the geometry pass, shadow casters and picking. Precedence: video >
  animated mesh (old path, until step 4) > mesh `current_image()` >
  `MaterialComponent` (until step 8). Mesh images get the normal page when
  the atlas has one; tint, emissive and shader come from the mesh. Video
  takes the mesh's tint and emissive.
- Rename `resolved_material_image` → `resolved_surface_image` and
  `material_geometry_pipeline_desc` → `surface_geometry_pipeline_desc`
  (D8); `pack_geometry_uniforms()`/`build_geometry_textures()` take the
  mesh's params/textures.
- `image_pivot_sync`: image-pivoted meshes read `current_image()`.

**Tests:** a sprite drawn from `MeshComponent::"image"` gives the same
G-buffer pixels as the same image through a material (both backends); a
mesh shader sprite binds its params (`sdl3_gpu`) and falls back to the
built-in shader on `sdl3_gl`; picking and image pivots follow the mesh
image; a video sprite with default mesh colour is unchanged; draw-call
count unchanged for equal-image sprites.

**Result:** as planned. Parity is checked at draw-record level (same
pipeline, textures, uniforms and vertex bytes for a mesh image and the
equivalent material), which implies equal G-buffer pixels on both
backends; the demo screenshots stay within the baseline noise (video
differs only by playback timing). Mesh shader binding, image pivots and
alpha picking have their own tests; the existing video and batching tests
pass unchanged.

## 4. Animation as a playback driver -- [done]

**Goal:** animated sprites render through the mesh surface.

**Deliverables:**
- `mesh_component::set_frame_image()`/`clear_frame_image()` (runtime-only).
- `animation_manager::tick()` pushes the current frame on change and
  clears it when there is no frame or the component is removed (DESIGN
  3.3).
- `animated_mesh_component`: remove `"color"` and `"emissive"`.
- Renderer: drop the animated-mesh path and `resolve_animated_mesh_image()`.
- Users of the removed fields: `genie_scene.py`'s `anim()` (sets them on
  the mesh), demo scripts (`burst.py`, `nav_agents.py`, `bomb.py` as
  found), prefabs (`coin`, `torch`, `avatar`, `slime`), network default
  replication (`AnimatedMeshComponent` colour → `MeshComponent` `"color"`),
  tests.

**Tests:** playback sets the override frame by frame and never marks the
scene dirty, records an undo entry or creates a prefab override; clearing
`"animation"` falls back to `"image"`; a finished non-looping animation
keeps its last frame; an animated sprite on an atlas with normals samples
the normal page (D7); a mesh shader applies to an animated sprite; the
mesh tint and emissive apply to frames.

**Result:** as planned. `sync_image_pivots()` lost its
`animation_manager` parameter: it reads the mesh's `current_image()`,
falling back to the selected animation's first frame only before the
first tick. The demo scenes and prefabs were regenerated
(`tools/demo_content/scenes/build_all.py`); `genie_scene.py`'s
`tile_id()` now reads the baked (binary) tileset, which had broken the
`tilemap_platformer` generator since spec 40. Screenshots differ from the
baseline only on animated sprites, which are now lit with their atlas
normal page (D7). The mesh-shader-on-an-animated-sprite case needs no own
test: frames go through the same surface path as a still image.

## 5. Editor -- [done]

**Goal:** the surface is edited on the mesh with undo and prefab overrides.

**Deliverables:**
- Inspector: a "Surface" block on `MeshComponent`: atlas-image drop slot
  with preview, colour, emissive, shader slot (`ShaderAsset` drop), shader
  params/textures rows (moved from the material section). Edits go through
  the component field command and the setters, so undo, merging and prefab
  override tracking apply unchanged.
- Asset window: an atlas image can be dropped on the mesh's image slot.
- Object templates: the sprite template uses `MeshComponent` `"image"`.

**Tests:** drop an atlas image on a mesh, undo, redo; change shader and
edit a param, undo restores both; editing a prefab instance's image
records one override; the Inspector hides `"shader_params"` from the
generic field list.

**Result:** the mesh's `"image"` and `"shader_name"` drop slots come from
the Inspector's generic `AssetRef` slots (no mesh-specific code); the
shader parameter and texture rows are hand-built under the mesh section
and commit a copy of the nested object through `set_field_command`. No
image preview in the slot yet (the material row had none either). The
sprite object template is a bare `MeshComponent`.

## 6. Tools and loaders -- [done]

**Goal:** everything that reads sprite assets understands the mesh surface.

**Deliverables:**
- `asset_dependencies`: per mesh, the image atlas and the shader; string
  tracks on `MeshComponent.image` in `.anim` assets add their atlases.
- `package_links`/package build: same dependencies.
- Keyframe animation (spec/37): `MeshComponent.image` string tracks and
  `"emissive"` float tracks animate; `"shader_params"` excluded.
- MCP: object-field tools set the surface; `get_asset` loses its
  `MaterialAsset` default (removal of `create_material`/`set_material` is
  step 8).
- `perf_advisor`: draw-call advice names atlas pages and shaders, not
  materials.

**Tests:** dependency lists for a mesh with image and shader and for an
`.anim` with image keys; a scene preloads its mesh atlases before the first
frame (spec/35); package build includes them; an image track swaps the
sprite; MCP sets `"image"` on an object and the screenshot shows it.

**Result:** as planned, except: `get_asset` now requires `"class"`
(there is no sensible default); `set_asset_fields` keeps its material
default until step 8 removes it. Package links and the scene loader use
the shared dependency collector, so its tests cover them. The MCP test
checks the mesh fields over `get_object` rather than a screenshot: the
draw path is already covered by the step 3 renderer tests.

## 7. Migrate the demo content -- [done]

**Goal:** no demo content uses materials, and it looks the same.

**Deliverables:**
- `tools/demo_content/scenes/genie_scene.py`: `sprite()` writes the image,
  emissive, shader and folded colour (D6) on the mesh; the material helper
  is removed; every generator under `tools/demo_content/scenes/` updated.
- `projects/demo/assets/prefabs/*.prefab`, `.animation` sources (tracks on
  `MaterialComponent.material_name` → `MeshComponent.image`), scripts
  (`demos/bomb.py`, `demos/lights.py`, others found).
- The statue shader moves to the statue object's mesh.
- Delete `projects/demo/assets/materials/`; rebuild every scene
  (`build_all.py`) and rebake.

**Tests:** `tests/demo_content` and `tests/demo_scenes` pass; every demo
scene's screenshot matches step 1's baseline on both backends (exact, or
the tolerance the existing demo tests use; record any accepted difference
here); a test fails if any demo source names `MaterialComponent`,
`material_name` or `.mat`.

**Result:** as planned. No demo `.animation` source tracked materials.
The guard test (`DemoContentPack.NoSourceUsesMaterials`) also looks for
the `MaterialComponent` key hash in the binary scenes and prefabs.
Compared with the step 4 screenshots every scene stays within the
baseline noise; lighting (torch flicker) and animation (frame phase)
differ only on animated or flickering elements, video by playback timing.

## 8. Remove the material path -- [done]

**Goal:** `MaterialAsset` and `MaterialComponent` no longer exist.

**Deliverables:**
- Delete `material_asset`, `material_component`, `baked_material`,
  `material_toolchain` and their registrations (`genie_registry`,
  `builtin_toolchains`, `rebake`, `asset_dependencies`' `.mat` entry,
  `copy_toolchain` if it references materials).
- Renderer: drop the `MaterialComponent` fallback; `shader_bindings` helper
  has one user.
- Editor: remove `create_material_command`, `set_material_image_command`,
  `set_material_shader_command`, the material Inspector section, the
  `"MaterialAsset"` drag class, icon and Assets entries, material
  thumbnails; `command_text` labels.
- MCP: remove `create_material`, `set_material`.
- Loading an old scene or prefab with `MaterialComponent` warns, naming
  the class, and keeps it as inactive data (DESIGN D4).
- Migrate remaining tests and fixtures (the list in DESIGN's sources, e.g.
  `test_scene_classes`, `test_genie_ui_renderer*`, `test_mcp`,
  `test_inspector_window`, `test_network_component`, C ABI and Python
  binding tests).

**Tests:** full suite; the old-scene test (log, no crash, remaining
components load); a grep test that `src/` has no `material_asset` or
`MaterialComponent` outside that test; `wasm` preset configures and builds.

**Result:** as planned, except:
- `genie_registry` keeps the key name `"MaterialComponent"` registered,
  so the D4 warning can name the class; the grep test allows that one
  line.
- `copy_toolchain` no longer lists `.material` among the rejected types.
- `build_geometry_textures()` binds texture paths only.
- `test_atlas_asset`'s new fixture seeds its context ids randomly, so
  parallel ctest processes do not share `/tmp/wish_1`.

Linux build and the full ctest pass, apart from known timing flakes that
pass on rerun. `wasm`, MSYS2 and MSVC are not verified: this container has
no emscripten or Windows toolchain.

## 9. Documents -- [done]

**Goal:** the documents describe the code.

**Deliverables:** every row of DESIGN section 8's table; DESIGN status set
to implemented; `spec/INDEX.md` row status and topics; README feature and
core-concept wording.

**Tests:** none beyond a link check of the edited Markdown files.

**Result:** as planned. Every row of DESIGN section 8 is updated, as are the
other spec designs that named materials (01, 02, 05, 08, 10, 16, 19, 20,
23, 26-36, 38), the demo shader's comments and source code comments.
Implemented specs keep material history only where they record a past
decision (spec/26 G3, spec/28 removals, spec/34 6.1). The link check over
the edited Markdown found no broken links.

## Completion criteria

- No `MaterialAsset`, `MaterialComponent`, `.material` or `.mat` remains in
  code, content, tools or docs, except the step 8 old-scene test and
  history in older specs.
- Static and animated sprites render through one surface path, with
  normal maps and shaders for both; playback writes no persisted state.
- Every demo scene matches its baseline on `sdl3_gpu` and `sdl3_gl`.
- Builds and tests pass on Linux; MSYS2, MSVC and `wasm` build (record any
  platform not verified in the step's tag, as other specs do).
