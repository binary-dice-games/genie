# 42_sprite_surface — one sprite surface on the mesh

Status: implemented (Linux; wasm, MSYS2 and MSVC not verified).

## 1. Purpose and scope

Remove `MaterialAsset` and `MaterialComponent`. A sprite's surface (atlas
image, tint, emissive, optional shader and its parameters) becomes fields of
`SpriteComponent`. `AnimatedSpriteComponent` becomes a playback driver that
tells the mesh which frame to show, so an animated sprite renders through
exactly the same surface path as a static one and gains normal maps and
custom shaders.

Why: in practice a material is a 1:1 wrapper around one atlas image. The
demo generator of the time (`tools/demo_content/scenes/`, since removed) wrote one
`.material` per atlas image (39 files, one with a shader); objects share the
*image*, which the atlas reference already shares. The intermediate asset
costs a second tint (`SpriteComponent::"color"` x the material's), a
name-shared mutable object (a script recolouring one crate recolours all 86),
and two render paths, of which only the material one gets normal maps and
shaders (spec/14_animation/DESIGN.md "Rendering integration & scope").
`AnimatedSpriteComponent`, `TilemapComponent` and `VideoComponent` already
carry their surface inline.

In scope:

- `src/scene`: `sprite_component` gains the surface; `animated_sprite_component`
  loses `"color"`/`"emissive"`; `material_component` is deleted.
- `src/assets`: `material_asset` is deleted; `shader_asset` stays.
- `src/baked/baked_material.*`, `src/toolchains/material_toolchain.*` and the
  `material` toolchain registration are deleted.
- `src/animation/animation_manager`: pushes the current frame into the mesh.
- `src/imgui`: `genie_ui_renderer` (one surface resolution for drawing,
  shadows and picking), `image_pivot_sync`, `thumbnail_generator`.
- `src/editor` (Inspector surface section, commands, Asset window, object
  templates), `src/mcp` (material tools), `src/loading/asset_dependencies`,
  `src/packaging`, `src/perf/perf_advisor`, `src/net` defaults.
- Content: `tools/demo_content` generators, `projects/demo` prefabs,
  scripts, `.animation` sources, `assets/materials/` (deleted), rebaked
  scenes; docs and the specs listed in section 8.

Not in scope:

- Loading content saved with `MaterialComponent` or `.mat` files: no legacy
  loader or converter (D4). Only the demo project is migrated.
- Custom shaders on `VideoComponent`, `TilemapComponent`, particles or text.
- A GLSL path for custom shaders on `sdl3_gl` (unchanged: built-in shader).
- Any new sharing mechanism: shared looks are prefabs (spec/24_prefabs).

## 2. Design goals

1. One component describes how a sprite looks: `SpriteComponent`. No asset
   sits between an object and its atlas image.
2. One surface path in the renderer. Static and animated sprites differ
   only in which atlas image is shown; tint, emissive, normal map and shader
   come from the mesh for both.
3. Animation playback never writes persisted state: it does not dirty
   scenes, create prefab overrides, replicate, or enter undo history.
4. Every surface value is per object, persisted with the scene or prefab,
   editable with undo, animatable where its type allows (spec/37), and
   reachable as a bison field or method (spec/01 "Architectural decisions").
5. Same pixels as today for migrated demo content, on both backends.

## 3. Key abstractions

### 3.1 `sprite_component` (`"SpriteComponent"`, script alias `sprite`)

Geometry fields are unchanged (spec/04_scene_graph, spec/27_sprite_sorting
section 3.5, spec/33_2d_shadows). The surface is new, Inspector category
"Surface":

| Field | Type, default | Meaning |
|---|---|---|
| `"image"` | `std::string`, `""` | `"<atlas path>#<image name>"` (`split_atlas_reference()`); `AssetRef("AtlasImage")`. Empty, the sprite is an area in its `"color"` (the widgets of spec/44 are made of such), unless it has an `AnimatedSpriteComponent` or a `VideoComponent`: then nothing is drawn until that supplies an image. An image that is named but not there (yet) is not drawn. |
| `"size_mode"` | key, `Sprite` | `Sprite`: the mesh has the pixel size of the image shown and `width`/`height` are ignored (they apply while there is no image). `Manual`: `width`/`height` give the size. A Geometry field. |
| `"color"` | color4, white | The sprite's only tint (and opacity). Existing field; no longer multiplied with anything. |
| `"emissive"` | `float` [0, 1], `0` | 0 lit, 1 unlit full albedo (spec/07 "Lighting pass"). |
| `"shader_name"` | `std::string`, `""` | Lookup name of a `shader_asset`; `AssetRef("ShaderAsset")`. Empty: built-in geometry shader. |
| `"shader_params"` | `dynamic_ptr`, null | One `std::vector<float>` field per `Custom` param the shader declares, tagged `ShaderParam`. `Hidden` (the Inspector draws one row per param). |
| `"shader_textures"` | `dynamic_ptr`, null | One `std::string` texture path per declared extra texture, tagged `ShaderTexture` (a path, never an asset pointer: spec/04 "Referencing assets from the scene tree"). `Hidden`. |

Bison methods (each also the field's `ScriptSetter`, so RMI, scripts, the
animation system and the editor all go through it):

- `set_image(name)` — writes `"image"`, marks the owner dirty when the
  effective image changes (pivot, culling).
- `set_shader_name(name)` — writes `"shader_name"`. Params are rebuilt on
  the next `resolved_shader()`.
- `current_image()` → `std::string` — the effective image reference (the
  frame override if set, else `"image"`).

C++-only (take an `asset_manager&` or are runtime-only):

- `resolved_atlas(am)` — the atlas of `current_image()`, resolved with
  `asset_manager::load()` (nothing else primes an atlas cache; same reason
  as `material_asset::resolved_atlas()` had). Cached per atlas path, so
  switching frames within one atlas never re-resolves.
- `resolved_shader(am)` — loads `"shader_name"` with `load()`, as the atlas
  (naming a shader is enough to have it drawn), and rebuilds
  `"shader_params"`/`"shader_textures"` (`rebuild_shader_bindings()`,
  `src/assets/shader_bindings.hpp`) once the resolved shader has loaded and
  differs from the one they were built for, carrying same-named,
  same-shaped values forward. A shader that is not loaded yet leaves the
  saved values alone; an empty name clears what an earlier shader built.
- `set_frame_image(reference)` / `clear_frame_image()` — the runtime frame
  override (3.3). Never serialized, cloned, replicated or undone.
- Each cache remembers the path or name it was resolved for and is checked
  against the field on every call, so raw field writes (RMI `set`, undo,
  prefab sync, scripts spawning components) need no invalidation hook.

Invariants: caches are C++ members (spec/04 "Referencing assets from the
scene tree"); a clone re-resolves on first use; `"shader_params"` values
survive save/load and clone (they are lost today: `.mat` never stored them).

### 3.2 `animated_sprite_component` (`"AnimatedSpriteComponent"`, alias `anim`)

Keeps `"image"` (the `"<atlas>#<base name>"` animation source), `"animation"`,
`"frame_rate"`, `"loop"`, `"iterations"`, `"playing"`. Loses `"color"` and
`"emissive"` (the mesh's apply). Requires a `SpriteComponent` on the same
object, as today. Holds no playback state (spec/14 unchanged).

### 3.3 `animation_manager`

`tick()` keeps owning playback (spec/14 "`animation_manager`") and adds one
step: when an object's current frame changes, it calls
`mesh.set_frame_image("<atlas>#<frame>")`; when the object has no current
frame (empty or unknown animation) or the component is removed, it calls
`clear_frame_image()`, so the mesh falls back to its own `"image"` (the rest
frame, also what the editor shows when nothing plays). A finished
non-looping animation keeps its last frame as the override.
`current_frame_image_name()` stays as a bison method.

### 3.4 Removed

`material_asset`, `material_component`, `baked::material_data`, the
`material` toolchain, `.mat`/`.material` files, the `"MaterialAsset"` drag
class and icon, `create_material_command`, `set_material_image_command`,
`set_material_shader_command`, MCP `create_material`/`set_material`.
`set_asset_field_command` stays for other assets.

## 4. Data flow

Per frame, unchanged order (spec/14 "Tick ordering"):

1. `update_session()` ticks `animation_manager` before any `Viewport` draws;
   frame overrides are current for this frame.
2. `sync_image_pivots()` reads `mesh.current_image()` only (one path instead
   of material and animated-mesh paths).
3. The geometry pass, shadow caster collection and picking call one
   `resolve_surface(obj)`:
   - Image source: `VideoComponent` if present (spec/16, textures from
     `video_manager`), else the mesh's `current_image()` through
     `resolved_atlas()`: albedo page, normal page when the atlas has one
     (else the flat-normal placeholder), UV rect.
   - Surface, always from the mesh: tint `"color"`, `"emissive"`, and, for
     atlas images only, `resolved_shader()`. Video keeps the built-in
     shader; it now honours the mesh's tint and emissive (defaults give
     today's untinted, lit video).
4. Batching never depended on material identity: sprites with a shader
   share a run while pipeline, textures and uniform bytes are equal (spec/07
   "Draw-call batching").

Asset loading (spec/35): `asset_dependencies` lists, per mesh, the
`"image"` atlas and the `"shader_name"` shader; per animated sprite, its
atlas; per `.anim` string track on `SpriteComponent.image`, each keyed atlas.

## 5. Public API contract

- Bison: the fields and methods of 3.1/3.2. No C ABI additions; everything
  is reached through the generic field/method calls.
- Scripts: `obj.sprite.image = "textures/demo.atlas#crate"`,
  `obj.sprite.emissive`, `obj.sprite.shader_name`, `obj.sprite.color` via the
  existing `Scriptable` reflection (spec/23); `material_name` disappears.
- Keyframe animation (spec/37): sprite swaps are string tracks on
  `SpriteComponent.image` (formerly `MaterialComponent.material_name`);
  `"emissive"` becomes animatable. `"shader_params"` stays excluded (nested).
- Networking (spec/39) default replication: `SpriteComponent` `"image"` and
  `"color"` replace `MaterialComponent` material and `AnimatedSpriteComponent`
  colour. Frame overrides are not replicated; each peer derives them from
  the replicated animation fields.
- MCP (spec/22): `create_material`/`set_material` are removed; agents set
  `SpriteComponent` fields with the generic object-field tools. `get_asset`'s
  default class (`MaterialAsset`) is removed.
- Prefabs (spec/24): surface fields override per field like any other;
  `"shader_params"` is one field (whole-object override).

## 6. Design decisions

- **D1. Surface on the geometry component (now `SpriteComponent`), not a
  second one.** A sprite without an image draws nothing, and the component
  already holds `"color"`, `"pivot_source": "Image"` and the shadow settings.
  A separate surface component would bring back the two-components-per-sprite
  shape this project removes.
- **D2. Remove the asset entirely, not keep it as an optional shared
  override.** Two ways to give a sprite its look is the confusion being
  removed. Shared looks are prefabs, which also share geometry, shadows and
  scripts and allow per-instance overrides.
- **D3. Animation frames are a runtime override, not writes to
  `"image"`.** Writing the persisted field each frame would dirty scenes,
  create prefab overrides and undo entries, and replicate every frame. The
  override follows `set_image_pivot()`'s runtime-only precedent.
- **D4. No legacy loading.** Every demo scene is generated by
  `tools/demo_content/scenes/*.py`; regenerating is the migration. Same
  stance as spec/40 "Binary only, no JSON fallback". Loading an old scene
  must not crash: like any component whose class the build lacks
  (spec/41_project_extensions section 5.5), a `MaterialComponent` loads as
  inactive data, with one warning naming the class (its key name stays
  registered for that message), and its sprite draws nothing.
- **D5. Shader params are declared on the prototype, `Hidden`, not
  instance-only.** They were instance-only on `material_asset` to keep them
  out of generic field iteration; `Hidden` does that, and prototype fields
  are reliably serialized, cloned, diffed for prefab overrides and listed
  for undo. Rebuilding replaces the `dynamic_ptr` value, not the field.
  Texture slots hold paths, loaded as `TextureAsset` by the renderer: an
  asset pointer in a scene field would be serialized as a private copy.
- **D6. One tint.** Migration folds material colour x mesh colour (and
  animated-mesh colour x mesh colour) into `"color"`.
- **D7. Animated sprites get normal maps.** A frame is an ordinary atlas
  image; its normal page sits at the same UV rect, so the unified path
  samples it whenever the atlas has one. The old "no per-frame normal"
  limitation came only from the separate code path.
- **D8. Keep the term "shader" (`shader_asset`), drop "material".** Code
  names follow: `resolved_material_image` → `resolved_surface_image`,
  `material_geometry_pipeline_desc` → `surface_geometry_pipeline_desc`;
  docs say "sprite shader".

## 7. Constraints and invariants

- Surface caches are mutated lazily during rendering under the session lock,
  exactly as `material_component::resolved_material_` was; no new locking.
  The per-asset `write_lock()` that `material_asset` needed goes away (the
  surface is scene state, not a shared asset).
- Raw field writes (RMI `set`, prefab sync, undo) must be picked up by the
  caches (they compare against the field each call); tests cover a raw
  `"image"` write.
- `"color"`, `"image"` changes that move the effective pivot mark the
  owning layer's cells dirty (spec/27, same contract as `set_image_pivot()`).
- `sdl3_gpu` and `sdl3_gl` render migrated scenes identically to before
  (spec/01 "One render path"); `sdl3_gl` still draws shader sprites with the
  built-in shader.
- Builds on Linux, MSYS2, MSVC and the `wasm` preset; no new dependencies.
- Baked resources rule (CLAUDE.md "Asset formats"): no new baked type is
  added; one is removed.

## 8. Integration boundaries

Depends on, unchanged: spec/03 `atlas_asset`/`shader_asset`, spec/04
component pattern, spec/07 geometry and lighting passes, spec/14 playback,
spec/16 video, spec/24 prefab overrides, spec/27 pivots and sorting,
spec/33 shadows, spec/35 dependency preloading, spec/37 tracks. No wish or
bison changes are needed (`Hidden`, `AssetRef`, `ScriptSetter` and
`ScriptArgs` exist).

Documents updated by the implementation (step 9):

| Spec / doc | Change |
|---|---|
| spec/01 | Overview and decision examples stop naming materials. |
| spec/03 | Remove `material_asset`; "Material shaders" becomes "Sprite shaders" on the mesh. |
| spec/04 | Asset-reference examples use `sprite_component::"image"`. |
| spec/07 | "Scene-graph inputs", "Per-cell image resolution order" (video > mesh current image), "Material shaders — rendering side". |
| spec/09, spec/21 | Inspector surface section, removed material commands and drag class. |
| spec/13, spec/40 | Material toolchain and `.mat` rows removed. |
| spec/14 | `animated_sprite_component` fields, frame override, rendering section. |
| spec/22, docs/mcp.md | Material tools removed. |
| spec/24, docs/prefabs.md | Examples use `SpriteComponent` `"image"`. |
| spec/37 | "Sprite color" note and the material exclusion. |
| spec/39, docs/networking.md | Default replicated fields. |
| README, docs/examples.md, docs/known-issues.md | Material wording, "Authoring a sprite shader". |

Depended on by: every demo scene and prefab, the demo scripts
(`demos/bomb.py`, `demos/lights.py`), and any test that builds a sprite.
