# 40_binary_baked_assets -- implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order. Each step
leaves the build and tests green and converts a type completely: encoder,
toolchain, loader, every other reader and writer, `output_version()`, demo
content, test fixtures and docs.

Common tests for every converted type: encode/decode round trip; the
toolchain's output loads in the engine; bad magic, wrong version and
truncated files are rejected; an invalid source fails the bake with a message
naming the file.

Before starting each of steps 2-8, search for the type's extension across
`src/`, `app/`, `tools/` and `resources/`: the lists below name the known
users, not necessarily all of them.

## 1. Container library and baseline -- [x]

**Status: done.** The baseline was measured after the fact, from a build of
the commit before this project (`e4e6012`), against step 9's build: see
"Load times" in step 9.

**Goal:** one tested way to write and read a baked file, and a load-time
number to compare against.

**Deliverables:**
- `src/baked/baked_file.{hpp,cpp}` (bison only): `write()` and `read()` for
  the container in DESIGN "File format".
- `animation_data` uses it; `.anim` bytes do not change.
- A test helper that bakes a JSON source string to a file, so tests stop
  hand-writing baked JSON.
- Baseline: demo scene load times (Release), recorded here.

**Tests:** round trip; each rejection case; existing animation tests pass.

## 2. Material -- [x]

**Status: done.** Edits write the `.material` source and rebake that asset
(`toolchains::rebake()`); without a source tree they encode the baked file.

**Goal:** `.mat` is binary.

**Deliverables:** encoder; `material_toolchain`; `material_asset` load and
save; `set_asset_field_command`, `set_material_*`, `create_material_command`
(write the source, rebake; encode directly without a source tree);
`thumbnail_generator`; MCP tools; fixtures.

**Tests:** common; an Inspector edit and its undo change source and baked
file; MCP `create_material` loads.

## 3. Texture atlas -- [x]

**Status: done.**

**Goal:** `.atlas` is binary.

**Deliverables:** encoder (images as an indexed list with string names);
`texture_atlas_toolchain`; `atlas_asset`; Assets panel atlas expansion; MCP
`list_assets`/metadata readers; `asset_dependencies`; package build.

**Tests:** common; the Assets panel and MCP list the atlas's images; pivots,
animations and slices survive the round trip.

## 4. Shader manifest -- [x]

**Status: done.** Every `.shader.json` reference (demo material, script,
scene generator, docs) now names `.shader`.

**Goal:** the shader manifest is a binary `.shader`.

**Deliverables:** encoder; `shader_toolchain`; `shader_asset`; references to
`.shader.json`.

**Tests:** common; params and textures keep names, order and defaults.

## 5. Input maps -- [x]

**Status: done.** The parser moved to `src/baked/baked_input_map`;
`genie.project` lists `input/*.inputmap`.

**Goal:** input maps bake to `.inputmap`.

**Deliverables:** `input_map` toolchain (JSON or YAML source, validated by
the existing parser, moved where the toolchain can use it);
`load_action_maps()`; demo `.meta` files and every reference in scripts,
projects and bindings; `docs/`.

**Tests:** common; both demo maps give the same actions and bindings as
before.

## 6. Tileset -- [x]

**Status: done.** Manual edits live in a `.tileset.json` definition
source (toolchain `tileset_definition`); saving a generated tileset ejects it
and keeps the generator meta under `generated_from` (DESIGN "Tileset edits").

**Goal:** `.tileset` is binary.

**Deliverables:** encoder over `tileset_definition`; `tileset_toolchain`;
`tileset_asset` load; tile palette and MCP edits (`save_to`) -- decide where
manual edits of a generated tileset live (today they are made to the baked
file) and record it in DESIGN before changing them.

**Tests:** common; orthogonal, isometric and hex demo tilesets round trip
equal; an edit survives a rebuild as DESIGN states.

## 7. Post effects -- [x]

**Status: done, with a deviation:** Inspector value edits re-encode the
baked file and edit the source instead of rebaking, to avoid recompiling the
effect's shaders (DESIGN "Post-effect value edits").

**Goal:** post effects bake to binary `.postfx`.

**Deliverables:** encoder (effects and presets); `postfx_toolchain`;
`post_effect_asset`; `post_effect_library`; Inspector parameter and texture
edits (source, then rebake); built-in library, camera slots in demo scenes,
Assets panel, thumbnails, MCP; `docs/post_processing.md`.

**Tests:** common; every built-in effect loads; a parameter edit and undo.

## 8. Prefabs -- [x]

**Status: done.** The baked file is a binary prefab document instantiated
with `from_prefab_json()`, not a serialized object tree (DESIGN). Deleting a
prefab (undoing a create) also removes its source and meta. Revisions now
hash the baked bytes, so instances saved before resync once (tested).

**Goal:** baked `.prefab` is binary: a serialized prefab document the
engine instantiates without parsing JSON (DESIGN "Baked prefabs are a binary
prefab document": the baker cannot build the object tree without the
engine's class prototypes).

**Deliverables:** `prefab` toolchain (JSON source to binary, classes
registered in the baker as for validation today); `prefab_asset`;
`prefab_manager` (`write_prefab`, revision); prefab mode, apply/revert,
create-from-drop; thumbnails; MCP; demo prefabs; `docs/prefabs.md`.
Check first that the baker can build the object tree without linking the
engine; if not, record the approach in DESIGN.

**Tests:** common; instantiate matches the JSON-loaded tree; apply writes
source and baked file; existing instances resync once.

## 9. Close out -- [x]

**Status: done.** The remaining `json_write.hpp` users write the bake cache
and `.meta` files, which DESIGN exempts. `copy` refuses JSON/YAML, `.prefab`
and `.material` sources; the demo uses it for sounds, video, scenes and
three native PNG palettes. `test_demo_content`'s `EveryMetaBakes` fails on
any baked file that parses as JSON.

**Load times** (Release, `sdl3_gl` on llvmpipe, headless): wall time of
`genie --mode=game --scene=<scene> --exit_after_frames=60`, median of 3,
the two builds interleaved. Whole-process time is dominated by start-up
and rendering, and the differences (both signs, up to about 10%) are run
noise: binary loading gives no measurable change at this level. The
60th-frame screenshots of both builds match apart from animated content
(flames, particles, video, wandering slimes).

| Scene | Before (ms) | After (ms) |
|---|---|---|
| animation | 1948 | 1864 |
| audio | 1869 | 1893 |
| camera | 1944 | 2069 |
| hub | 2186 | 2008 |
| input | 1699 | 1702 |
| lighting | 2312 | 2350 |
| multiplayer | 2039 | 2101 |
| navigation | 1933 | 2155 |
| particles | 2083 | 2214 |
| physics | 2315 | 2170 |
| prefabs | 2385 | 2295 |
| scripting | 1944 | 1997 |
| sprites | 1995 | 2164 |
| text_ui | 1899 | 1938 |
| tilemap | 1843 | 1731 |
| tilemap_hex | 1291 | 1326 |
| tilemap_iso | 1277 | 1298 |
| tilemap_platformer | 1501 | 1520 |
| triggers | 1936 | 1772 |
| video | 1916 | 1926 |

**Goal:** no baked JSON remains and the documents say so.

**Deliverables:** remove `json_write.hpp` users that are no longer needed;
the `copy` toolchain keeps only sounds, video and scenes; update spec/13,
README, `docs/` and the INDEX status; load times beside the baseline.

**Tests:** a test bakes the demo project and fails if any file under
`resources/` parses as JSON, outside DESIGN's exceptions.

## Completion criteria

- Every row of DESIGN "Scope" is in its target format.
- Full test suite passes; a clean demo bake reports no failures.
- Demo scenes look the same, and load times are recorded.
