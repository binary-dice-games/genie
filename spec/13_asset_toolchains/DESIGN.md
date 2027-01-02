# 13_asset_toolchains — build-time asset baking pipeline (`src/toolchains`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

`src/toolchains/` (namespace `bdg::genie::toolchains`, linked into the
`genie_asset_processor` CLI tool at `tools/asset_processor/`) is genie's
build-time asset pipeline: source content lives under a top-level `assets/`
directory (sibling of `resources/`/`src/` — *not* `src/assets`, which is the
engine's runtime asset-*loading* system, `asset.hpp`/`asset_manager.cpp`/
`shader_asset.cpp`). Each asset carries a `.meta` JSON file naming which
**toolchain** bakes its source file(s); `asset_processor` scans that tree,
bakes anything stale via a thread pool, and writes the result into
`resources/` — the same directory the engine already reads from at runtime,
unchanged from its point of view.

CMake runs the processor on every `cmake --build` (a `genie_assets` `ALL`
target the `genie` target depends on, cheap on an unchanged tree since the
cache below skips up-to-date assets); it's equally usable by hand
(`genie_asset_processor --assets_dir=assets --output_dir=resources`) while
iterating on content without a full engine rebuild. Two toolchains are
registered today — `"shader"` and `"texture_atlas"` — but the interface is
asset-kind-agnostic; a future texture/mesh/audio toolchain is just another
registered `toolchain` implementation.

## `.meta` schema (`asset_meta.hpp/.cpp`)

The optional `"import"` section, beside which `"toolchain"` and `"sources"` may
be missing, is described in [../65_import_pipeline/DESIGN.md](../65_import_pipeline/DESIGN.md).

Plain JSON, parsed via `bison::extensions::from_json` — the same helper
`shader_asset.cpp` uses, so this pipeline adds no new JSON dependency:

```json
{
  "toolchain": "shader",
  "sources": [
    { "role": "fragment", "path": "demo_tint.frag.glsl" }
  ],
  "output_name": "demo_tint",
  "shader_params": [
    { "name": "rim_power", "component_count": 1, "default_value": [0.6], "usage": "Custom" }
  ],
  "shader_textures": []
}
```

- `"toolchain"` (string, required) — the registered `toolchain::name()` that
  bakes this asset.
- `"sources"` (array of `{"role", "path"}` objects, required, >=1 entry) —
  `path` is relative to the `.meta` file's own directory. Deliberately an
  array of role-tagged objects, not a JSON object keyed by role name:
  `bison::key_t` is a one-way FNV hash, so a JSON *object key* read at parse
  time can't be turned back into a string later without registering it via
  the `_rkey` literal — but a JSON *string value* (`"role": "fragment"`)
  round-trips through a bison field exactly, no registration needed. This
  mirrors `shader_asset.cpp`'s own `"params"`/`"textures"`
  arrays-of-descriptor-objects, and the same reasoning drives the cache
  format below.
- `"output_name"` (string, optional) — base filename baked outputs are named
  after; defaults to the `.meta` file's own stem (`demo_tint.meta` ->
  `demo_tint`).
- Everything else is toolchain-specific and passed through untouched as the
  full parsed `bison::dynamic_ptr` (`asset_meta::raw`) — e.g. the shader
  toolchain's own `"shader_params"`/`"shader_textures"`, read directly by
  `get_as<T>()`/`findField<T>()` the same way `shader_asset.cpp` reads
  arbitrary named fields off a parsed manifest. No generic schema is needed
  for toolchain-specific data.

## Baked output format

Sources may be JSON; baked files are binary bison objects (spec/01
"Architectural decisions"): `.atlas`, `.shader`, `.inputmap`,
`.tileset`, `.postfx`, `.prefab` and `.anim` use the container and typed
encoders of `src/baked/`
([spec/40_binary_baked_assets](../40_binary_baked_assets/DESIGN.md)), and
`.scene` sources are already binary. The only JSON the asset processor
writes is the bake cache below (and `.meta` files, which are sources). New
toolchains must write binary.

## `toolchain` interface (`toolchain.hpp`)

```cpp
struct toolchain_input {
  std::string output_name;
  bison::dynamic_ptr meta;                                        // full parsed .meta
  std::unordered_map<std::string, std::filesystem::path> sources; // role -> resolved absolute path
  std::filesystem::path output_dir;                               // already exists
};

class toolchain {
 public:
  virtual std::string name() const = 0;
  virtual bool process(const toolchain_input&, std::vector<std::filesystem::path>& outputs,
                        std::string& error) const = 0;
};
```

`asset_processor` resolves and validates every declared source path (the
same absolute/`".."` sandboxing `shader_asset.cpp`'s own
`is_safe_relative_path()` does) *before* building `toolchain_input`, so a
`toolchain` only ever sees existing, already-safe paths — it never touches
`.meta` parsing or path resolution itself. `process()` is `const` and must
be safe to call concurrently on the same instance from multiple threads:
`asset_processor` dispatches every stale asset's `process()` call onto its
own `thread_pool`, and two unrelated assets naming the same toolchain (e.g.
two `.meta` files both naming `"shader"`) run genuinely in parallel.
`toolchain_registry` (`toolchain_registry.hpp/.cpp`) is a plain
`std::unordered_map<std::string, toolchain_ptr>` — registration happens
once, single-threaded, at startup (CLI `main()`, or a test) before
`asset_processor::run()`'s single-threaded scanning loop ever calls
`find()`, so it needs no lock of its own.

## `asset_processor` (`asset_processor.hpp/.cpp`) — staleness & caching

Whether an asset needs reprocessing is decided by considering *both* the
`.meta` file and every source file it references, via a persisted,
per-`.meta` **signature**: an FNV-1a hash combining every tracked file's
`last_write_time` + size, the `.meta` file first then each declared source
in declaration order. A tracked source that `is_directory()` (the texture
atlas toolchain's directory-of-loose-PNGs source, see below) hashes a
sorted `(relative name, mtime, size)` listing of everything inside instead
of calling `file_size()` on the directory itself (undefined behavior
there) — a generic extension any whole-folder-baking toolchain benefits
from, not an atlas-specific special case. The signature (plus the list of
output files that bake produced) is persisted at
`<output_dir>/.genie_asset_cache.json`:

```json
{
  "entries": [
    {"meta_path": "shaders/demo_tint.meta", "signature": "b2aaed31bcd5796e",
     "content": "5f1c0a9e33d2b871", "output_content": "0d4b7a1c9e22f630",
     "outputs": ["shaders/demo_tint.frag.spv", "shaders/demo_tint.shader"]}
  ]
}
```

`content` (the inputs' bytes) keeps an asset whose timestamps alone changed up
to date, but only while `output_content` still matches the baked files. The
editor's Save overwrites both a baked scene and its source; reverting the source
then restores the recorded bytes, and the saved output must be baked over.

Two deliberate departures from "just serialize a `dynamic` with
`bison::extensions::to_json()`":

- **Array of objects, not an object keyed by path** — same reasoning as
  `"sources"` above: a cache key is an arbitrary file path string, so it has
  to be a field *value* (`"meta_path"`), not a *key*.
- **`signature` is a string, not a JSON number** — `bison.cpp`'s
  `from_json_object()` always narrows a JSON integer to `int32_t` regardless
  of the source value's actual width, so a 64-bit signature would silently
  truncate on read-back if stored as a number. Encoding it as a hex string
  sidesteps the truncation.
- A third, related point: `bison::extensions::to_json()` **always** renders
  a `dynamic` as a JSON *object*, even one built numeric-indexed like an
  array, and resolves field names through the global `_rkey`/`DisplayName`
  registry — entirely wrong for a fixed on-disk schema a later run needs to
  parse back byte-for-byte the same way. The cache file (and the `.meta`
  files `rebake.cpp` writes) are therefore **hand-written JSON text**
  (`json_write.hpp`'s `json_escape()`/`json_string()`), with values still
  read out of the parsed `.meta`'s `bison::dynamic` via ordinary hash-keyed
  `get_as<T>()`/`findField<T>()` — reading was never the problem, only
  writing back out as JSON *text* was.

A toolchain whose output format changes returns a non-zero
`toolchain::output_version()`, appended to the signature as `:vN`, so a new
engine rebakes unchanged sources (spec/37_animation_system).

A cached entry is stale (and the asset reprocessed) when: no entry exists
for this `.meta`, `--force` was passed, any of the entry's own
previously-recorded output files no longer exists on disk (covers a baked
file being deleted or edited by hand out from under the cache), or the
signature differs **and** so does the entry's `content` hash: the same
FNV-1a fold over the same files' bytes (plus the `:vN` suffix), computed
only on a signature mismatch and recorded with each bake. A mismatch with
equal content just records the new signature. Timestamps change without
any edit when a project is cloned or an archive is unpacked (zip and tar
keep whole or even-numbered seconds, in local time for zip): the engine
release ships its demo baked (`docs/releases.md`), and without this check
every first open would rebake it all, which needs `glslc` for its shaders.
An entry without `content` (an older cache) is stale on any mismatch, as
before.

`run()`: create `output_dir`, load the cache (a missing/corrupt cache is
silently treated as empty — safe, everything just reprocesses once),
recursively scan `assets_dir` for `*.meta` files (sorted, for a
deterministic result order), then for each one: parse + resolve + validate
sources on the calling thread, decide staleness against a
`bison::synchronized<cache_map>` (see `thread_pool` below for why
`synchronized<T>` here, not a raw mutex), and either record an immediate
result (parse/validation error, or already up to date — no thread dispatch
needed) or `thread_pool::enqueue()` a task that calls `toolchain::process()`
and updates the shared cache. `results` (one `asset_process_result` slot per
discovered `.meta`, pre-sized before any dispatch) needs no lock at all:
each index is written by at most one task, so there is no shared memory
location for two threads to race on — the same reasoning `asset_manager.hpp`'s
own comments use for its lock-free-by-construction members. After
`thread_pool::wait_idle()`, cache entries for `.meta` files that no longer
exist are pruned and the cache is persisted.

## `thread_pool` (`thread_pool.hpp/.cpp`)

A fixed-size worker pool draining a shared task queue. Uses
`bison::synchronized<T>` for its shared state (task queue, pending-task
count, stop flag) rather than a raw `std::mutex`/`std::condition_variable`
pair — `synchronized<T>` makes every read/write of that state go through an
explicit `.rlock()`/`.wlock()`/`wait()`/`withWLock()`, so the lock scope
can't be accidentally widened or forgotten the way it can with a bare mutex,
and it comes with its own condition variable (`wait(pred)`/`notify_one()`/
`notify_all()`), so no separate one is needed. The same choice covers
`asset_processor`'s staleness cache above, the other genuinely-concurrently-
mutated state in this pipeline; `toolchain_registry`'s map is
genuinely single-threaded-access and needs no synchronization at all.

A worker's dequeue is folded directly into `synchronized::wait()`'s
predicate, so "check for a task" and "take it" are one atomic step (the
predicate always runs under `state_`'s lock):

```cpp
state_.wait([&](state& s) {
  if (!s.tasks.empty()) { task = std::move(s.tasks.front()); s.tasks.pop(); return true; }
  return s.stop; // only stop once the queue is drained -- queued work still runs first
});
```

`wait_idle()` (`asset_processor`'s dispatch barrier) is
`state_.wait([](state& s) { return s.pending == 0; })` — workers and
`wait_idle()` callers share one `synchronized`'s condition variable, so each
side's own predicate is simply re-checked (and, if false, re-slept)
independently on every wake, the standard `wait(pred)` idiom for coexisting
predicates on one cv.

## `shader_toolchain` (`shader_toolchain.hpp/.cpp`)

Registered as `"shader"`. Requires a `"fragment"` source role; other roles are
ignored. The source is a body without declarations: `sprite_shader::build_shader()`
(`src/render/sprite_shader_prelude.hpp`) wraps it once per dialect, and
`shader_compile.hpp`, shared with the `postfx` toolchain, compiles
`<output_name>.frag.spv` with `glslc` and validates both texts with
`glslangValidator` when it is found. `<output_name>.frag.glsl` is the GLSL 3.30
text. A source that starts with `#version` is compiled as it is, to SPIR-V only,
with a warning.

Writes the binary manifest `<output_name>.shader` (spec/40): the file names,
the prelude version, and the params and textures from the `.meta`'s own
`"shader_params"`/`"shader_textures"`, names, order and defaults kept; the
encoder in `src/baked/` is the one `shader_asset::load_contents()` decodes
with. The manifest is the first output, because `asset_processor` names the
thumbnail sidecar after that one.

The demo project's `shaders/demo_tint.*` is this toolchain's worked example:
`projects/demo/assets/shaders/demo_tint.frag.glsl` plus its `.meta` produce
the build-generated (`.gitignore`d) `demo_tint.{shader,frag.spv,frag.glsl}`
files that the lighting scene's statue mesh references.

## `font_toolchain`, `script_toolchain` and `copy_toolchain`

`"font"` (`font_toolchain.hpp/.cpp`):
source role `"font"` (`.ttf`/`.otf`/`.ttc`); checks the SFNT signature and
copies it to `<output_name><ext>`. Demo content: the demo project's `fonts/*`
(`projects/demo/assets/`). The material toolchain and its `.mat` output
were removed with materials
([spec/42_sprite_surface/DESIGN.md](../42_sprite_surface/DESIGN.md)): a
sprite's image, tint and shader live on its `SpriteComponent`.
`"script"` (`script_toolchain.hpp/.cpp`): source role `"script"` (`.py`);
rejects files over 1 MiB or not UTF-8, compiles the source with the same
sandboxed PocketPy VM the engine uses (one shared VM, so a syntax error
fails the build with `file:line`), and copies it to `<output_name>.py`
(spec/23_scripting/DESIGN.md section 6.1). Demo content: the demo
project's `scripts/**/*.py`.

`"copy"` (`copy_toolchain.hpp/.cpp`): source role `"file"`; copies it
byte-for-byte to `<output_name><ext>`, for content the engine reads as-is
(sounds, scenes, video, native images). It refuses JSON/YAML and `.prefab`
sources: those types bake to binary through their own
toolchains (spec/40_binary_baked_assets/DESIGN.md).

The editor reruns these toolchains in-process after every source edit
(asset settings, animations, prefabs) and
from its "Rebuild" menu through `genie_asset_processor`; for that,
`asset_processor_options` has `only_meta`, `only_dir` and `only_toolchain`
filters (CLI: `--only_meta`, `--only_dir`, `--only_toolchain`). A filtered run
prunes only cache entries whose `.meta` no longer exists, never the ones it
skipped. `genie_core` links `genie_toolchains` for the in-process path (the
atlas toolchain's stb objects are not pulled in).

## `cursor_toolchain` (`cursor_toolchain.hpp/.cpp`)

`"cursor"`: source role `"images"`, a PNG or a folder of them (the frames, in
name order); bakes them with `hotspot_px`, `scale`, `frame_rate` and `loop`
into a binary `.cursor` ([docs/cursors.md](../../docs/cursors.md)). `scale`
enlarges whole pixels here because the system's cursor is drawn at the size it
is given. The thumbnail is the first frame.

## `tileset_toolchain` (`tileset_toolchain.hpp/.cpp`)

Generates a `.tileset` from its `.meta` and the image names of an atlas
source directory: see
[spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 5.6. Its
sources live in a sibling folder, so a source path may use `..` as long as
it stays inside the assets directory (`asset_processor` rejects any other).

## `world_toolchain` (`world_toolchain.hpp/.cpp`)

Validates a `.world` JSON source (role `"world"`) and writes the binary
`.world` of the same name ([docs/worlds.md](../../docs/worlds.md)).

## `texture_atlas_toolchain` (`texture_atlas_toolchain.hpp/.cpp`)

Registered as `"texture_atlas"`, same `toolchain::process()` shape. Its one
`"sources"` entry names a **directory** of loose source PNGs, not a single
file — the directory-source handling in the staleness section above exists
for this toolchain.

**Naming convention.** Each source file is named
`<base>_<channel>[_<anim>_<frame>]`, where `channel` is the first token
matching `{color, albedo, normal, depth}` (`color`/`albedo` are the same
channel; `depth` sources are recognized and skipped since
spec/28_unified_deferred_rendering removed depth maps) scanning left to right — e.g. `chair_color.png`,
`chair_normal.png`, `enemy_color_attack_01.png`. `parse_atlas_image_name()`
is a small, independently unit-tested pure function; every source file
sharing a `(base, anim, frame)` tuple is one **logical image**, and only its
albedo/color file is required — a logical image with no albedo is a
toolchain error. `anim`/`frame` are recorded in the manifest but not yet played
back — the naming/manifest shape doesn't need to be revisited when
animated-texture playback is eventually built.

**Options.** `"page_width"` and `"page_height"`, the largest page allowed,
each defaulting to `"page_size"` (default 4096); `"padding"` (default 1, range
0-64): pixels of extruded edge around each packed image, so filtering and
sub-texel UV error never sample a neighbour; `"mipmaps"` (0-6, default
0), which raises the padding and aligns the images;
`"filter"`: `"linear"` (default), `"nearest"` or `"pixel_art"`. The last two
are written into the manifest (`spec/73_texture_filtering/DESIGN.md`);
an atlas that is not linear also point-samples its thumbnails and any channel image it
has to resample. An animation name may contain hyphens (`walk-down`); only
underscores split tokens.

**Packing.** Vendors `stb_rect_pack.h`/`stb_image.h`/`stb_image_write.h`/
`stb_image_resize2.h` from `extern/wish/extern/stb` (no duplicate copy) via
one `stb_impl.cpp` translation unit defining every `STB_*_IMPLEMENTATION`
macro once, linked `PRIVATE` into `genie_toolchains`. `stbrp_pack_rects()`
packs every logical image's pixel size (from its albedo file) largest-first,
opening additional pages as needed.

**Page size.** Every page of an atlas has one size. The images are first
packed at the largest page allowed; the pages then shrink to the smallest
area, each side a power of two or its maximum, that needs no more pages than
that. So a small atlas costs little memory, a half-filled square becomes a
rectangle, and a shrink never adds a texture switch. The chosen size is the
manifest's `page_width` and `page_height`. The last page of a multi-page
atlas can still be mostly empty: per-page sizes would need a manifest format
change.

**The same
packed rect is reused for every channel of a logical image** — this is what
makes albedo/normal UV-identical per image, and is the actual
point of packing against albedo sizes once rather than per-channel: a
channel image whose own pixel dimensions don't match its logical image's
albedo size is resampled into that rect via `stbir_resize_uint8_linear()`
rather than rejected (real demo content — large albedo textures paired with
small hand-authored normal maps — needs this; an exact-match requirement
would block it). A channel with no contributing image anywhere in the atlas
gets no page file at all.

Outputs, all `.gitignore`d like the shader toolchain's `.spv`s:
`<name>.albedo.<n>.png`/`.normal.<n>.png` (packed pages),
`<name>.thumbnails/<image>.png` (a small downscaled crop per logical image,
so an asset browser never has to sample a sub-rect out of a shared page for
a preview), and `<name>.atlas`, the binary manifest (spec/40): page width and height,
channels, and an indexed list of images, each with its name as a string
value plus page and pixel rect (pixel rects, not pre-divided UVs, so no
float-precision choice gets baked into the file format). A rebake that needs
fewer pages deletes the page files it no longer writes.

### Pivots

The atlas `.meta` may set `"default_pivot"` and `"pivots"` (entries
`{"image", "pivot" | "pivot_px"}` matching a logical image, an animation or
a base name; most specific wins). Each image with a non-centre pivot gets
a pivot (normalized, +y down) in the manifest, read into
`atlas_image_entry::pivot`. Unknown images, duplicate entries and malformed
values fail the bake. See
[spec/27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md) section 3.4.

### Slices

`"slices"` (entries `{"image", "tile_size"}`, matched like `"pivots"`)
cuts each matched logical image, every channel alike, into `tile_size`
pieces before packing, row-major from the top-left. Each piece is packed as
its own logical image `<image>@<col>,<row>` with the usual padding, so
pieces never bleed; fully transparent pieces are not packed. Its manifest
entry carries `"slice": {"source", "col", "row", "cols", "rows"}`, read
into `atlas_image_entry::slice`. A size that is not a multiple of
`tile_size`, or a source name containing `@` or `,`, fails the bake.
`"offset"` and `"spacing"` (`slice_grid`, shared with the tileset toolchain)
skip a margin and gaps; leftover pixels are then ignored.

`"pieces"` (`[{"name", "rect": [x, y, w, h]}]`, instead of `tile_size` or
beside it) cuts rectangles anywhere, for packs that put window frames, bars
and icons of many sizes on one sheet. A named piece is an ordinary image under its own
name, without a slice record: it is cut before pivots, borders and shapes are
matched, so those can name it. Names may not hold `_`, which separates an
animation, nor the characters of references and grid pieces.
All channels go through one `load_channel_pixels()` helper (resample to
the albedo size, then crop the piece). Tilesets build multi-tile stamps
from slices: [spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md)
section 3.5.

## Thumbnails (`thumbnail.hpp/.cpp`)

The asset panel shows `<baked file>.thumbnail.png` next to a baked file in
place of its type icon (`asset_window::scan_disk()`). `asset_processor`
writes that sidecar after a successful `process()`, for the toolchain's first
output, in this priority order:

1. **Hand-made:** `<meta stem>.thumbnail.png` beside the `.meta` is copied
   as the sidecar. It is a tracked input (in the staleness signature), so
   adding, editing or removing it rebakes the asset.
2. **Generated:** if the `.meta`'s `"thumbnail"` (bool, default `true`) is
   true, `toolchain::make_thumbnail()` renders a 128x128 RGBA preview
   (`thumbnail_image`). The default returns `false` (no preview).
3. Neither: any stale sidecar is deleted and the panel keeps its icon.

`"thumbnail": false` therefore means "don't generate"; a hand-made file still
applies. A failed or absent thumbnail never fails the bake. The sidecar is
recorded in the cache's `outputs`, so deleting it rebakes. A toolchain opts
out entirely with `supports_thumbnail() == false` (the atlas: its
`.thumbnails/` crops are its previews).

Implemented generators: `font` renders "Abc" with `stb_truetype`
(compiled `STBTT_STATIC` in `thumbnail.cpp`; wish's `sq_chart_render.cpp`
also defines the implementation). Other toolchains (`copy`, `script`, `shader`, `postfx`) get
hand-made thumbnails only; shaders and post effects are rendered in the editor,
see below.

### Scenes and prefabs: rendered lazily in the editor

They need a real render, which `genie_toolchains` must not link, so
`thumbnail_generator` (`src/imgui/`, owned by `context::thumbnails`) renders
them instead:

- `asset_window`'s disk scan requests one for each
  `.scene`/`.prefab` whose `.thumbnail.png` is missing or older than the file
  (or, for a scene, was not made from its preview, see below), unless the `.meta` sets `"thumbnail": false` or a hand-made
  `<meta stem>.thumbnail.png` exists in the source tree. Until the sidecar
  exists the tile shows the type icon.
- `update_session()` calls `thumbnail_generator::pump()` once per frame (also
  in editor edit mode). One job at a time: load the scene (or expand the
  prefab into a private scratch scene), frame its whole content
  (`scene_content_bounds()`; interface elements by their bounds or the
  camera), render offscreen, and repeat until assets stop loading; PNG
  encoding and the file write run on a worker thread (write then rename).
  Failures are logged once and not retried this session.
- `render_scene_offscreen()` (`genie_ui_renderer.cpp`) runs the normal
  `render_viewport_deferred()` path on a transient `Viewport` node with a
  thread-local capture flag: same geometry + lighting passes, no window
  composite or overlays, a white ambient light when the scene has none, then
  `deferred_capable_renderer::read_gpu_target()` reads the lit target back
  (GL: `glReadPixels` from the FBO; SDL_GPU: copy pass + fence wait, then a
  fresh command buffer continues the frame). One blocking readback per frame
  at most.
- A prefab does not say which view it is made for. Its scratch scene takes
  *Physics Plane* and *Cell Size* from the active scene
  (`adopt_view_settings()`, also used by prefab edit mode), so a side-view
  map is seen from the side. An existing sidecar stays until the prefab changes.
- `sync_changed_image_pivots()` runs on the scratch scene before it is
  measured: no manager does, and sprites get their size from their image.
- The scratch scene is registered with `scene_manager` only during each render,
  so no manager ticks it (no scripts, physics, audio); only the
  `animation_manager` is ticked on it so animated spritees pick a frame.
- When a sidecar is written, `on_asset_thumbnails_ready` makes open asset
  panels rescan.

**Post effects and sprite shaders** are rendered by the same generator on a
built-in scene, over several frames when the effect remembers earlier ones:
[../63_shader_thumbnails/DESIGN.md](../63_shader_thumbnails/DESIGN.md) sections
4-7.

**Scene previews** (`<scene>.preview.png`, [docs/worlds.md](../../docs/worlds.md))
come from the same generator: `request_preview()` renders the scene's whole
content (`scene_content_bounds()`) at up to one pixel per unit and 2048 pixels
a side (a tiny scene is enlarged to 256), without screen-space layers. Unlike a thumbnail it is made again on
every request (each save). The area it shows is stored in the PNG itself
(`tag_scene_preview()`), so picture and area can never disagree. They are
editor-only files: never packaged, hidden from the Assets panel.

A scene's thumbnail (the Assets panel, the Open Scene dialog) is its smallest
north preview, written by the same job, so it shows the whole scene and follows
each save. It is centered on a transparent square because the widgets stretch
an image to their own shape. A scene with nothing in the world, only a HUD, has
no preview; its thumbnail is the view of its camera, as for a prefab.

Upright objects face the viewer, so turning a picture taken looking north lays
them on their side. There is therefore one preview per `view_heading`, a diagonal
being an isometric view (`scene_preview_file()`), and its area is on the picture
plane of that view (`to_scene_preview()`), where the viewport draws it unturned.
Only the north one, which the World panel shows, is made on save.

A world can show hundreds of previews of up to 16 MB of texture each, so each
is also stored at 1/2, 1/4 and 1/8 size (down to 256 pixels) and
`scene_preview_cache` (`src/imgui/scene_preview_cache.hpp`) keeps only what is
needed: it decodes on worker threads the size that is sharp at the current
zoom, shows another size meanwhile, and holds a budget (128 MB,
`editor.scene_preview_budget_mb`) by dropping what is out of view and then
shrinking the largest in view. The smaller files are written before the
full-size one, whose write time is therefore the version of all of them.
Previews are not split into tiles: with 2048 pixels a side, tiles would save at
most 16 MB per scene in view.

## CLI & CMake integration

`genie_asset_processor` (`tools/asset_processor/main.cpp`, gflags-based like
`app/main.cpp`): `--assets_dir`/`--output_dir` (default `assets`/
`resources`), `--jobs` (default hardware concurrency), `--force`, `--glslc`
(defaults to a `GENIE_GLSLC_PATH` compile definition baked in from CMake's
own `find_program(glslc)`, mirroring `cmake/CompileShader.cmake`'s identical
call — soft/optional here, unlike that file's `FATAL_ERROR`, since this tool
must still build on a machine with no shader assets and no `glslc`). Prints
one line per baked/failed asset plus a final summary and exits nonzero on
any failure, so a broken shader/atlas fails the build loudly instead of
silently shipping stale/missing `resources/`.

`genie_toolchains` (`src/CMakeLists.txt`) is a `STATIC` library deliberately
independent of `wish`/`genie_core` — only linking `bison` (for
`.meta`/cache JSON, exactly like `shader_asset.cpp`'s own dependency) plus a
bare, unlinked include path onto `extern/wish/extern/stb` for the atlas
toolchain's vendored stb headers, matching how `genie_math`/
`genie_math_dynamic` are already their own small independent targets in the
same file. Since it compiles real `.cpp` files of its own (unlike
`genie_math_dynamic`, an *interface*-only library), it needs
`extern/wish/extern/bison` on its own public include path for
`"src/bison/bison_object.hpp"`-style includes to resolve, since it never
links `wish_server`/`wish_client` to inherit that path transitively. The
top-level `CMakeLists.txt` adds an always-run `genie_assets` `ALL` target
(`genie_asset_processor --assets_dir=assets --output_dir=resources`) that
`app/CMakeLists.txt`'s `genie` target depends on.

## Testing (`tests/`, `genie_toolchains_tests`)

Wired in directly against `genie_toolchains` (like
`src/math/tests/CMakeLists.txt`'s `genie_math_tests`), not through
`tests/CMakeLists.txt`'s `genie_add_test` macro (which links `genie_engine`,
pulling in all of wish/SDL3/box2d/miniaudio — unnecessary and undesired for
a target that deliberately avoids that dependency). `test_support.hpp`'s
`fake_toolchain` (records a call count, optionally configurable to fail,
writes a marker file) lets `asset_processor`/`toolchain_registry` tests
exercise real scanning/caching/thread-pool dispatch without needing `glslc`
installed; `test_shader_toolchain.cpp` is the one file that does need it,
and `GTEST_SKIP()`s cleanly when it isn't found on `PATH` rather than
failing CI on an environment without it. Coverage: `.meta` parsing
(valid/every required-field-missing shape); the thread pool (every task
runs exactly once, `wait_idle()` genuinely blocks until work is *done* not
just dequeued, the destructor drains a still-queued task before joining);
the registry (register/find/replace); the processor's full staleness
matrix (fresh asset, up-to-date skip, source-touch reprocess, meta-touch
reprocess, deleted-output reprocess despite an unchanged signature,
`--force`, unknown toolchain, missing source, two independent assets both
processed, empty/missing `assets_dir`, directory-source hashing); the
shader toolchain against a real `glslc` (valid compile + manifest
round-trip through the decoder `shader_asset` uses, ES300
passthrough, missing-role and invalid-GLSL failure paths leaving no partial
`.spv` behind); and the texture atlas toolchain (`parse_atlas_image_name()`'s
naming-convention edge cases, packing/resampling, per-channel page
omission, and manifest round-trip).

## Importers (`tools/import/`)

A `.meta` with an `"import"` section makes `asset_processor` run an importer
before any toolchain: [../65_import_pipeline/DESIGN.md](../65_import_pipeline/DESIGN.md).

Converters from other formats are Python scripts that write asset
**sources** only (usage: `docs/importing.md`); the toolchains stay the only
writers of `resources/`. `tmx_import.py` turns a Tiled map into atlas images, a
`tileset_definition` source and a prefab. Tiled corner Wang sets become
terrain groups with tile corners, and each tileset image becomes one stamp
group, which stands for Tiled's selecting from
the tileset (spec/30 section 6.2). It writes the tilemap `"chunks"`
field in the prefab format's own form (a `$list` of `$ints` runs), so it needs
no built engine. With `--view side` a layer's tiles become blocks standing in one
depth row, several cells deep. Which tiles their tops and sides show is said by
properties of the front tile, not by options, so that one tileset serves every
map and stays editable in Tiled. Maps imported together share one tileset, with
the tiles of equal Tiled tilesets stored once.

`sheet_import.py` cuts sprite sheets into the frames of named animations. It
shares the writing of atlas and prefabs with `aseprite_import.py`
(`sprite_assets.py`). It is an importer rather than an option of the
`texture_atlas` toolchain because a sheet says nothing about its animations:
an importer has a place for their names, and makes the animated prefab too.

## See also

- [../03_assets/DESIGN.md](../03_assets/DESIGN.md) — `atlas_asset` and
  `sprite_component::"image"` consume this toolchain's `.atlas` manifest and
  packed pages at runtime.
- [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) — the draw-call batching that
  atlas-packed textures make possible (grouping quads by resolved GPU
  state, one draw per group).
