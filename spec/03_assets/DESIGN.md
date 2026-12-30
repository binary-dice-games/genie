# 03_assets — asset loading (`src/assets`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## `class asset : public bison::cloneable_dynamic<asset>`

Base for loadable resources. Fields: `key_t name`, `bison::key_t state`
(one of `unloaded`/`loading`/`loaded`/`failed`, stored as a field so the
host application can poll it through the bison ABI). Registered `"Asset"`
in the `"genie"` namespace.
Declares `virtual bool load_contents(const std::filesystem::path&
resolved_path)` (default: returns `false`) — each concrete subclass
implements its own decode/validation here; `asset_manager` calls it from a
background worker but has no per-type loading knowledge itself.
`resolved_path` is already sandbox-checked by the caller
(`asset_manager::resolve_or_throw()`).

## `class asset_manager : public bison::dynamic`

Behavior-only singleton (empty-fields prototype, like
`file_service`/`style_service`), registered `"__GenieAssetManager"` and
special-cased in `on_create_object` (`spec/05_server/DESIGN.md`). Bison methods
(callable in-process by any other genie code, and by the host application
over RMI):

- `load(path, class) -> asset_ref` — resolves `path` through the same
  sandboxing `file_service::resolve_path()` uses, and **returns immediately**
  with a `state = loading` asset if this (`class`, resolved path) pair isn't
  already cached. Never blocks. `class` names the asset's registered class
  in the `"genie"` namespace and is instantiated via
  `dynamic::create_instance()`, so the returned object is the correct
  concrete C++ subtype — it's that object's own `load_contents()` that does
  the actual loading; `asset_manager` itself has no per-type loading
  knowledge. A separate, pure-C++ `load()` overload (not a bison method —
  a `std::function` callback can't cross the bison field/method ABI, the
  same reason `event_manager::subscribe()`'s handler is C++-only, see
  `spec/08_events/DESIGN.md`) also accepts an optional `on_complete(asset,
  success)` callback, invoked exactly once **from the background worker** once
  `state` has settled — callers touching shared state from it must
  synchronize themselves. Only fires for the `load()` call that actually
  started the work, never for a concurrent/later call that instead hit the
  cache.
- `add(path, asset)` — register an already-built asset (e.g. one a
  client instantiated and filled over RMI) under a
  sandboxed lookup path in its own class's cache, marking an `unloaded` one
  `loaded`; no file needs to exist. `asset` is the object or, over RMI, its
  object id (`spec/05_server/DESIGN.md`, "Object references over RMI").
- `unload(name, class)`.
- `find(name, class) -> asset_ref | null`.
- `load_sync(path, class) -> asset_ref` — like `load()`, but runs
  `load_contents()` on the calling thread under the asset's own write lock
  and returns once `state` has settled; it never takes the session lock, so
  callers already holding it (prefab instantiation, scene-load sync) can use
  it. See [../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md) decision D7.

Over RMI, `load`/`find` return the asset by reference (an object id the
client wraps in a proxy), not a copy.

Every asset class has its own independent cache, keyed by resolved path
within that class — the same path requested under two different classes
yields two unrelated entries. Loading uses a
`bison::synchronized<std::unordered_set<path>>` in-flight guard (keyed by
`(class, path)`) and a `load_pool` (spec/66 AST-4): 2 to 8 worker threads that
run `load_contents()` and flip the `state` field under the asset's write lock,
and one finisher thread that then marks `context::dirty` under the session's
`context_wlock` and calls `on_complete`. The split matters: a worker never
waits for the session lock, so code holding it may wait for loads to settle
however many there are. GPU upload itself stays synchronous, on the render
thread, via the renderer's own texture/font cache.

**Lifetime.** A load captures the in-flight guard (its own `shared_ptr`), never
the `asset_manager`, so no load can hold the last reference to the manager and
run its destructor, which joins the pool, from a pool thread. The pool is the
last member: it is destroyed, finishing every submitted load, before what a
load reads.

**Content generation (spec/66 AST-3).** `asset::content_generation()` counts
the loads and reloads of an asset. Consumers that cache something derived from
one compare it (the renderer's glyph atlases, for a rebaked font).

**Published content.** `atlas_asset` and `tileset_asset` load into a new
immutable object and publish it (`published<T>`, `src/assets/published.hpp`):
readers take no lock and see the old content or the new one, never a mix. A
reference a reader got stays valid for a while after a reload replaced its
object, long enough for the frame that is using it; do not keep one across
frames without comparing the generation. Other classes change under their
write lock.

## Releasing textures (spec/66 AST-2)

The GPU backends record when each texture loaded from a file was last looked
up or drawn. Once a second, before the frame draws anything, the tick releases
those unused for `render.texture_idle_seconds` (default 10) that no loaded
scene lists (`collect_texture_files()`); `render.keep_textures` turns this off.
`deferred_capable_renderer::texture_epoch()` changes with every release, and
`texture_asset` and `atlas_asset` drop their cached handles when it has. A
released image used again is loaded as below.

## Images first used while drawing (spec/66 AST-1)

An image no scene load brought (a spawned prefab's, one set by a script, a
released one) is asked for by drawing. `texture_streamer`
(`src/render/texture_streamer.hpp`, one per renderer) decodes it on the asset
manager's pool and uploads it in row bands within a time budget; until then
what uses it is not drawn. It is off unless the application turns it on
(`render.stream_textures`), and always off for captures: tests, thumbnails and
`--exit_after_frames` need their first frame complete.

## Concrete asset classes

- **`texture_asset`** — `std::string path` (relative, sandboxed).
  `load_contents()` decodes via `stb_image` purely as a validity check,
  immediately freeing the pixels; GPU upload happens later, on the render
  thread. The resolved `ImTextureID` is a plain C++ member, never a bison
  field or serialized — texture handles are per-session/per-renderer.
- **`font_asset`** — `std::string path` (relative TTF/OTF, sandboxed),
  `float size` (default `16.0`, base pixel size before any camera/object
  scaling). `load_contents()` validates the file's leading bytes against
  known SFNT/OpenType signatures rather than a full parse, since real glyph
  rasterization only happens later, on the render thread, in the renderer's
  glyph atlas. `"rendering"` (`Sdf`/`Bitmap`) picks signed-distance or
  pixel-exact glyphs (spec/34_post_processing/DESIGN.md section 3.8).
- **`post_effect_asset`** (`"PostEffectAsset"`) — a post-processing effect
  baked by the `postfx` toolchain, and `genie:` built-in asset paths: see
  [../34_post_processing/DESIGN.md](../34_post_processing/DESIGN.md)
  sections 3.1 and 9.
- **`sound_asset`**, **`video_asset`** — see
  [../10_audio/DESIGN.md](../10_audio/DESIGN.md) and
  [../16_video/DESIGN.md](../16_video/DESIGN.md) respectively for their fields and
  loading behavior; they follow the same `asset`/`asset_manager` pattern as
  everything above.
- **`script_asset`** (`"ScriptAsset"`) — a Python game script: `path`,
  `language` (`"python"`), read-only `revision`. `load_contents()` reads
  the source (at most 1 MiB, valid UTF-8); compiling happens later in
  `script_manager`, which hot-reloads on every `revision` bump
  (`set_source()` or a reload). See
  [../23_scripting/DESIGN.md](../23_scripting/DESIGN.md) section 6.1.

- **`prefab_asset`** (`"PrefabAsset"`) — a `.prefab` JSON file: `path`,
  read-only `revision` (content hash). The parsed object subtree is a
  mutex-guarded C++ member, never a field. See
  [../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md).
- **`tileset_asset`** (`"TilesetAsset"`) — a `.tileset` JSON file: an
  atlas path, a tile size, terrain and stamp
  groups, tiles with corner groups, and a typed property schema. The
  definition is a C++ struct parsed with nlohmann JSON (bison keys are
  hashes, so names would be lost), mirrored into read-only fields; it is
  generated by the `tileset` toolchain; runtime editing methods bump
  `"revision"`. See
  [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 3.2.

- **`cursor_asset`** (`"CursorAsset"`) — a `.cursor`: the RGBA frames of a
  mouse cursor, its hotspot and frame rate, as an immutable
  `baked::cursor_data` snapshot (`data()`). It carries its own pixels rather
  than naming an atlas image because the system's cursor needs them in memory,
  not in a GPU texture. See
  [../12_input/DESIGN.md](../12_input/DESIGN.md)'s "Mouse cursors".
- **`world_asset`** (`"WorldAsset"`) — a `.world`: the rectangles of a
  world's scenes and the conversions between scene and world coordinates
  ([docs/worlds.md](../../docs/worlds.md)). The content is an immutable
  `world_definition` snapshot (`data()`), replaced by `set_data()`, so the
  render thread and scripts read it without locking. A scene does not know
  its world: one may be in several, and moving it on a map must not rewrite
  its file.

## Texture atlases (`atlas_asset`)

Per-object textures are packed at build time into large atlas pages by the
`"texture_atlas"` toolchain — see
[../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md) for the baking side.

`atlas_asset` is an `asset` subclass, registered `"AtlasAsset"`.
`load_contents()` parses the toolchain's `.atlas` JSON manifest (same
"index only, no pixels touched here" discipline `texture_asset` follows)
into a page count per channel and a `name -> {page, normalized uv}` map —
UVs computed once at parse time from the manifest's pixel rects. Page
*textures* are resolved lazily on the render thread, keyed by `(channel,
page index)`, via a small per-instance cache on the `atlas_asset` itself.

An atlas image is referenced by a single string,
`"<sandbox-relative atlas path>#<image name>"` (`split_atlas_reference()`)
— `sprite_component::"image"` (spec/42_sprite_surface), the animated sprite's
and particle emitter's `"image"` — never a `dynamic_ptr`, so every sprite
naming the same atlas shares its one cached instance. The mesh's
`resolved_atlas(asset_manager&)` caches the atlas keyed by the atlas path of
its current image (the animation frame, else `"image"`), re-`load()`ing
when that path changes — `load()` rather than `find()`, since an atlas may
not have been referenced by anything else yet. Shader texture slots (below)
hold plain texture paths; only the fixed albedo/normal path goes through an
atlas.

Images cut by the toolchain's `"slices"` carry `atlas_image_entry::slice`
(source, column, row, grid size); `slices_of(source)` lists the pieces in
row-major order, `slice_sources()` the sliced images, and `image_names()`
every image (sorted), for the tileset editor.
`animation_frames(anim)` is a lookup cached per atlas and cleared on load.

## Sprite shaders (`shader_asset`)

`sprite_component::"shader_name"` optionally references a `shader_asset`
customizing the deferred geometry pass's fragment stage (the rendering side
lives in [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md); this section covers
only the asset/reflection side). Scope: **fragment stage only** — vertex
shader, vertex layout, and the G-buffer output contract (albedo,
normal, facing; no depth -- spec/28_unified_deferred_rendering/DESIGN.md section
3.7) stay fixed and shared by every sprite.

The author writes a body; the `shader` toolchain wraps it in a generated prelude
([../63_shader_thumbnails/DESIGN.md](../63_shader_thumbnails/DESIGN.md) section
3) and bakes two files: SPIR-V for `sdl3_gpu` and GLSL 3.30 for `sdl3_gl`
(translated to ES 3.00 there). genie never invokes `glslc` at runtime. A
complete shader of the older form (starts with `#version`) has no GLSL file, and
`sdl3_gl` draws its sprites with the built-in shader.

- **`ShaderParam`/`ShaderTexture`** (`shader_asset.hpp`) — pure-marker
  `bison::attribute` subclasses, attached to every field
  `rebuild_shader_bindings()` (`shader_bindings.hpp`) synthesizes onto a
  mesh for the currently assigned shader's declared slots (the same
  `bison::attribute`/`attr<T>()` extension point `DisplayName`/
  `Description`/`Category` already use — no bison/wish change needed). Let
  render/tooling code reflect "which fields on this object are shader
  inputs" without hardcoding field names.
- **`shader_param_desc`** (`"ShaderParamDesc"`, plain data record, not an
  `asset`): `"name"`, `"component_count"` (1-4 → float/vec2/vec3/vec4),
  `"default_value"` (`vector<float>`), `"usage"` (`Custom` — authored on the
  mesh — or a computed-per-frame value: `Time`/`CameraPosition`/
  `ViewportSize`/`PrimaryLightPosition`/`PrimaryLightColor`/
  `PrimaryLightIntensity`/`ImageRect` (the image's rect on its atlas page), for which no mesh field is synthesized), and
  optional editor metadata shared with post effects: `"display_name"`,
  `"description"`, `"min"`/`"max"`, `"kind"` (Inspector widget) and
  `"options"` (`|`-separated enum labels).
- **`shader_texture_desc`** (`"ShaderTextureDesc"`): `"name"` only. Every
  declared texture slot is an *additional* sampler, appended after a
  sprite image's fixed albedo/normal textures (bindings 0-1, always
  sampled first), so falling back to the built-in shader needs no other
  textures.
- **`shader_asset`** (`"ShaderAsset"`, parent `"Asset"`) —
  `"fragment_spv_path"`, `fragment_glsl()` plus numeric-indexed
  `"params"`/`"textures"` arrays, in binding order. `load_contents()` decodes
  the baked manifest, resolving each
  referenced sub-path relative to the manifest's own containing directory
  (this asset kind has no session `file_service` access from within
  `load_contents()`'s single-resolved-path contract, so a local
  `".."`/absolute-path rejection substitutes for the full sandbox resolver).

The manifest is binary (`src/baked/baked_shader.hpp`); one baked for another
prelude version does not load. `docs/examples.md` has a source example.

`sprite_component` holds two per-instance fields whose shape the shader
decides (registered `Hidden`), kept in sync by `resolved_shader()` →
`rebuild_shader_bindings()`, which replaces both
**wholesale** on every shader change (bison has no named-field erase, so
patching individual fields isn't possible) while carrying forward
same-named, same-shaped values from the previous shader:

- `"shader_params"` — `dynamic_ptr` to an anonymous `dynamic`, one field per
  `Custom`-usage param, tagged `attr<ShaderParam>()`.
- `"shader_textures"` — `dynamic_ptr` to an anonymous `dynamic`, one
  texture-path `std::string` field per declared texture slot (a scene field
  never holds an asset pointer, spec/04), tagged `attr<ShaderTexture>()`.

`resolved_shader()` uses `load()`, so a sprite that names a shader gets it
loaded on first use, and rebuilds once the shader is `loaded`; while a shader
is loading or failed to, the sprite is drawn with the built-in one and the saved
values stay untouched, so a scene loads its authored values intact. See
spec/42_sprite_surface/DESIGN.md section 3.1, and
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) for how these fields become
editable in the Inspector.
