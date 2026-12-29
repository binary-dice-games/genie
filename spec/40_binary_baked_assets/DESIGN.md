# 40_binary_baked_assets -- binary baked resources

## Purpose

**Asset sources may be JSON (or any authoring format); baked files under
`resources/` are binary wherever possible, as serialized bison objects.**
Loading then deserializes with bison instead of parsing text, and all
validation happens once, in the toolchain.

Status: implemented, see [PLAN.md](PLAN.md). The rule is project-wide
([spec/01](../01_core_architecture/DESIGN.md#architectural-decisions)); it
extends [spec/13](../13_asset_toolchains/DESIGN.md) and follows the `.anim`
format of [spec/37](../37_animation_system/DESIGN.md).

## Scope

| Asset | Source | Baked before | Baked now |
|---|---|---|---|
| Texture atlas | image folder | `.atlas`, JSON | `.atlas`, binary (pages stay PNG) |
| Shader | `.glsl` | `.shader.json` + SPIR-V | `.shader`, binary (SPIR-V unchanged) |
| Input map | JSON | copied JSON/YAML | `.inputmap`, binary |
| Tileset | `.meta` + images, or `.tileset.json` | `.tileset`, JSON | `.tileset`, binary |
| Post effect | `.meta`, preset JSON, `.glsl` | `.postfx.json` | `.postfx`, binary |
| Prefab | `.prefab` (JSON) | copied JSON | `.prefab`, binary |
| Animation | `.animation` (JSON) | `.anim`, binary | unchanged |
| Scene | `.scene` (already binary) | copied | unchanged |

Not converted:

- Files already in a native format: PNG, audio, video, fonts, SPIR-V.
- Scripts: PocketPy compiles them from source text.
- Files that are not baked resources: `.meta`, `.info`, `genie.project`,
  config files, package declarations, the bake cache.
- The package catalog and editor templates. They are generated or shipped by
  other systems and could follow later.

## File format

One container for every converted type, as `.anim` already uses:

    magic (4 bytes, per type) | version (u32 LE) | payload size (u32 LE) | payload

The payload is one `bison::dynamic` written with `serialize()`. A small
library, `src/baked/`, writes and reads the container. It depends only on
bison, so the toolchains (which do not link `genie_core`) and the engine share
it. Each asset type adds an encode/decode pair beside it; the pair is the
single definition of that type's schema.

A reader rejects a wrong magic or version, a size mismatch and a payload that
fails to deserialize, logging "rebuild the assets". Readers are bounds-safe on
hostile input: packages and sandbox uploads are untrusted.

### Constraints from bison serialization

- Field keys are stored as hashes; names are not. A name the engine must read
  back (an image, parameter, action or property) is a string *value*, in an
  indexed list of records, never only a key.
- There is no `vector<string>` or 64-bit float: string lists are indexed
  `dynamic`s.
- Nested objects are rebuilt through the class registry
  (`deserialize_instance()`), so a prefab's classes must be registered before
  loading, as for scenes.

## Scene sources

Scene and prefab sources under `assets/` are JSON (`.scene`/`.prefab` with
a `.meta`), readable and editable by hand or by an agent. The scene
toolchain (`src/toolchains/scene_toolchain`) serializes a scene to a binary
baked file, which the game loads; the codec is `src/scene/scene_codec`.

- **Class defaults are left out.** A field equal to its class default is not
  written, and a missing field reads as that default. bison copies an
  inherited default into the object when it is only *read*, so without this a
  scene grew each time it was opened and saved. It also means that objects
  follow a class default that is changed later. The project setting
  `"editor.omit_default_values": false` writes every field held. Overrides of
  prefab instances do not depend on it: they are recorded by name
  (spec/24_prefabs/DESIGN.md).
- **Numbers share a line.** `baked::document_text()` writes an array of
  numbers on one line, or 16 to a line when it is longer: a row of a tilemap
  chunk, so painting a tile changes one line of the file.
- **Not bison's `to_json()`.** It writes keys, bytes and nested collections
  in forms its `from_json()` reads back as other types; the codec uses the
  class prototypes to restore every value exactly.

## Decisions

- **Binary only, no JSON fallback.** One format per file and one code path.
  An old baked file fails with a clear message; a rebake fixes it. Each
  converted toolchain raises `output_version()` so the rebake is automatic.
- **Typed encoders, not "JSON in bison".** Serializing the parsed JSON tree
  as it is would lose object key names and keep validation in the loaders.
- **Editors write sources, toolchains write baked files.** Code that edits a
  baked file today (post-effect parameters, tileset edits,
  prefab apply/save) edits the JSON source and rebakes just that asset.
  Without a source tree (tests, assets created at run time) it encodes the
  baked file directly with the same encoder. `write_back_copy()` no longer
  applies to prefabs, since source and baked bytes now differ.
- **Extensions.** Names that scenes reference stay, except those that would
  claim to be JSON: `.shader.json` -> `.shader`, `.postfx.json` -> `.postfx`,
  input maps `.json` -> `.inputmap`. References in projects, templates, demo
  tools and docs change in the same step.
- **Post-effect value edits** (Inspector parameter defaults and textures)
  write the source (`.meta`, or a preset's `.preset.json`) and re-encode
  the baked `.postfx` with the same change instead of a full rebake, which
  would recompile every pass's shaders for a data-only change; the result
  is the bytes a rebake would write.
- **Tileset edits** live in a definition source, `<name>.tileset.json`,
  baked by the `tileset_definition` toolchain. Saving a generated tileset
  writes that JSON and points its `.meta` at it, keeping the generator
  settings under `"generated_from"` (spec/30_tilemaps/DESIGN.md section
  5.6). Edits are not layered over generation: renames, moved corners and
  removed tiles cannot be replayed once the images change. The definition
  model and its encoder live in `src/baked/tileset_definition.hpp`, shared
  by `tileset_asset` and both tileset toolchains; the `tileset_definition`
  toolchain does no image I/O, so the engine rebakes with it in-process.
- **Input maps** lose run-time YAML/JSON loading: `load_action_maps()` takes
  baked files. YAML stays valid as a source format.
- **Prefab revision** becomes a hash of the baked bytes. Existing instances
  resync once.
- **Baked prefabs are a binary prefab document, not a serialized object
  tree.** Building the tree needs the engine's class prototypes: a JSON
  number becomes the field's int or float, a string a key or a string
  (`class_field_proto()` in `src/scene/prefab_codec.cpp`). The baker does
  not link `genie_core`, so the `prefab` toolchain validates the document
  and encodes it node for node (class, key, prefab node id, typed field
  values, components, children; names as string values). The engine
  decodes it and builds the tree with the same prototype-driven reader the
  JSON source uses, so a JSON-loaded and a baked prefab instantiate
  identically. No JSON text is parsed at load.
- **Prefab writes** (create, apply, prefab mode, undo) go through
  `prefab_manager::write_prefab()`, which encodes the baked file with the
  same encoder and, with a source tree, writes the JSON source and its
  `"prefab"` `.meta` (`toolchains::save_prefab_source()`) instead of
  `write_back_copy()`. Deleting a prefab (undoing a create) removes the
  source and meta too, or the next rebake would restore it.
