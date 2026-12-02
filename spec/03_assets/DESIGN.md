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
through the C ABI):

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
- `add(path, asset)` — register an already-built asset (e.g. a
  `MaterialAsset` a client instantiated and filled over RMI) under a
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
`(class, path)`) plus one `std::async` task per load, which calls the new
asset's `load_contents()` and then atomically flips its `state` field under
the session's `context_wlock` and marks `context::dirty` so the render loop
picks up the result next frame. GPU upload itself stays synchronous, on the
render thread, via the renderer's own texture/font cache.

**Lifetime hazard this design specifically avoids:** the in-flight guard and
retained `std::future`s are held via their own `shared_ptr`s, independent of
the `asset_manager` instance, and async tasks capture those directly instead
of a `shared_ptr`/`weak_ptr` back to `asset_manager` itself. `load()` must
retain every dispatched task's future (an `std::async` future blocks in its
destructor until the task finishes if discarded, which would make `load()`
synchronous again). If the async task's own thread ever took the *last*
strong reference to `asset_manager` (e.g. via a member reached through
`weak_from_this().lock()`), dropping that reference at the end of the task
would run `~asset_manager()` **on that same worker thread**, destroying the
future vector — including the current task's own still-running future. A
future's destructor blocking on its own task is a guaranteed self-join
deadlock; this was hit and reproduced during implementation before the fix.

## Concrete asset classes

- **`texture_asset`** — `std::string path` (relative, sandboxed).
  `load_contents()` decodes via `stb_image` purely as a validity check,
  immediately freeing the pixels; GPU upload happens later, on the render
  thread. The resolved `ImTextureID` is a plain C++ member, never a bison
  field or serialized — texture handles are per-session/per-renderer.
- **`material_asset`** — `std::string image` (an atlas image reference,
  `"<atlas path>#<image name>"`, see "Texture atlases" below; resolves to
  up to two textures — albedo always, normal only if present, a missing
  normal meaning a flat `(0,0,1)` normal; depth maps were removed by
  spec/28_unified_deferred_rendering),
  `color4 color` (tint, a single vector field — see `spec/02_math/DESIGN.md`'s
  note on adding a `color4` math type — not separate `r`/`g`/`b`/`a`
  fields), `std::string shader_name` (see "Material shaders"
  below). See `spec/07_rendering/DESIGN.md` for how these feed the deferred
  geometry pass. A `genie::client` builds a material over RMI: it
  `instantiate()`s a `MaterialAsset`, `set()`s these fields (a registered
  `"__setter"` hook invalidates the resolved atlas/shader caches, as
  `set_image()`/`set_shader_name()` do in-process), and registers it with
  `asset_manager.add` (load the shader first: `"shader_name"` resolves with
  `find()`). A material can also come from a `.mat` JSON file --
  `{"image": "<atlas>#<name>", "color": [r, g, b, a], "shader_name": "...",
  "emissive": 0..1}`, every key optional (`"emissive"`: 0 = lit, 1 = unlit
  full albedo, spec/07_rendering/DESIGN.md "Lighting pass") -- read by `load_contents()` when it is
  `asset_manager.load`ed; it writes the fields directly, since
  `asset_manager` already holds `write_lock()`.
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
  atlas path, a grid (orthogonal, isometric, hexagonal), terrain and stamp
  groups, tiles with corner groups, and a typed property schema. The
  definition is a C++ struct parsed with nlohmann JSON (bison keys are
  hashes, so names would be lost), mirrored into read-only fields; it is
  changed only through its editing methods, which bump `"revision"`, and
  written back with `save()`. See
  [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 3.2.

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

`material_asset::"image"` is a single string field,
`"<sandbox-relative atlas path>#<image name>"`
(`split_atlas_reference()`) — the same "name, not a `dynamic_ptr`" shape
`material_name`/`shader_name` use, so two materials referencing the same
atlas image share the atlas's one cached instance.
`resolved_atlas(asset_manager&)` follows `resolved_shader()`'s lazy-cache-
invalidate-on-name-change pattern (cache keyed by the `"image"` string,
torn down and re-`load()`ed when `set_image()` changes it) — it calls
`asset_manager::load()` rather than `find()`, since an atlas may never have
been referenced by anything else yet at the point a material needs it.
`shader_textures`/`shader_params` (below) are unaffected — they still
reference plain `texture_asset`s; only the fixed albedo/normal path
goes through an atlas.

Images cut by the toolchain's `"slices"` carry `atlas_image_entry::slice`
(source, column, row, grid size); `slices_of(source)` lists the pieces in
row-major order, `slice_sources()` the sliced images, and `image_names()`
every image (sorted), for the tileset editor.
`animation_frames(anim)` is a lookup cached per atlas and cleared on load.

## Material shaders (`shader_asset`)

`material_asset::"shader_name"` optionally references a `shader_asset`
customizing the deferred geometry pass's fragment stage (the rendering side
lives in [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md); this section covers
only the asset/reflection side). Scope: **fragment stage only** — vertex
shader, vertex layout, and the 2-color-target output contract (albedo,
normal; no depth -- spec/28_unified_deferred_rendering/DESIGN.md section
3.7) stay fixed and shared by every material.

SDL3 GPU backend shaders ship as pre-compiled SPIR-V (authored offline via
`glslc`, per-asset instead of baked into the binary); genie never invokes a
shader compiler at runtime. `sdl3_gl` has no material-shader path and draws
such materials with the built-in shader. (A GLSL ES 300 path for the former
`web_deferred` backend was removed by spec/28.)

- **`ShaderParam`/`ShaderTexture`** (`shader_asset.hpp`) — pure-marker
  `bison::attribute` subclasses, attached to every field
  `material_asset::set_shader_name()` synthesizes onto a material instance
  for the currently assigned shader's declared slots (the same
  `bison::attribute`/`attr<T>()` extension point `DisplayName`/
  `Description`/`Category` already use — no bison/wish change needed). Let
  render/tooling code reflect "which fields on this object are shader
  inputs" without hardcoding field names.
- **`shader_param_desc`** (`"ShaderParamDesc"`, plain data record, not an
  `asset`): `"name"`, `"component_count"` (1-4 → float/vec2/vec3/vec4),
  `"default_value"` (`vector<float>`), `"usage"` (`Custom` — authored on the
  material — or a computed-per-frame value: `Time`/`CameraPosition`/
  `ViewportSize`/`PrimaryLightPosition`/`PrimaryLightColor`/
  `PrimaryLightIntensity`, for which no material field is synthesized), and
  optional editor metadata shared with post effects: `"display_name"`,
  `"description"`, `"min"`/`"max"`, `"kind"` (Inspector widget) and
  `"options"` (`|`-separated enum labels).
- **`shader_texture_desc`** (`"ShaderTextureDesc"`): `"name"` only. Every
  declared texture slot is an *additional* sampler, appended after a
  material image's fixed albedo/normal textures (bindings 0-1, always
  sampled first) — `sdl3_gl` runs the built-in shader for every material,
  so the fixed textures must keep their bindings.
- **`shader_asset`** (`"ShaderAsset"`, parent `"Asset"`) —
  `"fragment_spv_path"` plus numeric-indexed
  `"params"`/`"textures"` arrays, in binding order. `load_contents()` parses
  a small JSON manifest via `bison::extensions::from_json()`, resolving each
  referenced sub-path relative to the manifest's own containing directory
  (this asset kind has no session `file_service` access from within
  `load_contents()`'s single-resolved-path contract, so a local
  `".."`/absolute-path rejection substitutes for the full sandbox resolver).

Example manifest:
```json
{
  "fragment_spv": "shaders/toon.frag.spv",
  "params": [
    {"name": "rim_power", "component_count": 1, "default_value": [2.0], "usage": "Custom"},
    {"name": "light_pos", "component_count": 3, "default_value": [0,0,0], "usage": "PrimaryLightPosition"}
  ],
  "textures": [
    {"name": "mask_tex"}
  ]
}
```

`material_asset` synthesizes two further instance-only fields (not on the
registered class prototype), kept in sync by `resolved_shader()`/
`set_shader_name()` → `rebuild_shader_bindings()`, which replaces both
**wholesale** on every shader change (bison has no named-field erase, so
patching individual fields isn't possible) while carrying forward
same-named, same-shaped values from the previous shader:

- `"shader_params"` — `dynamic_ptr` to an anonymous `dynamic`, one field per
  `Custom`-usage param, tagged `attr<ShaderParam>()`.
- `"shader_textures"` — `dynamic_ptr` to an anonymous `dynamic`, one
  `dynamic_ptr` field per declared texture slot, tagged
  `attr<ShaderTexture>()`.

`set_shader_name(name, asset_manager&)` resolves and rebuilds synchronously
(unlike `material_component::set_material_name()`, which resolves lazily),
since the editor's Inspector needs the new field shape immediately. See
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) for how these fields become
editable in the Inspector.
