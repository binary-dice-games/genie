# 40_binary_baked_assets -- binary baked resources

## Purpose

**Asset sources may be JSON (or any authoring format); baked files under
`resources/` are binary wherever possible, as serialized bison objects.**
Loading then deserializes with bison instead of parsing text, and all
validation happens once, in the toolchain.

Status: planned, see [PLAN.md](PLAN.md). The rule is project-wide
([spec/01](../01_core_architecture/DESIGN.md#architectural-decisions)); it
extends [spec/13](../13_asset_toolchains/DESIGN.md) and follows the `.anim`
format of [spec/37](../37_animation_system/DESIGN.md).

## Scope

| Asset | Source | Baked today | Baked target |
|---|---|---|---|
| Material | `.material` (JSON) | `.mat`, JSON | `.mat`, binary |
| Texture atlas | image folder | `.atlas`, JSON | `.atlas`, binary (pages stay PNG) |
| Shader | `.glsl` | `.shader.json` + SPIR-V | `.shader`, binary (SPIR-V unchanged) |
| Input map | JSON | copied JSON/YAML | `.inputmap`, binary |
| Tileset | `.meta` + images | `.tileset`, JSON | `.tileset`, binary |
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

## Decisions

- **Binary only, no JSON fallback.** One format per file and one code path.
  An old baked file fails with a clear message; a rebake fixes it. Each
  converted toolchain raises `output_version()` so the rebake is automatic.
- **Typed encoders, not "JSON in bison".** Serializing the parsed JSON tree
  as it is would lose object key names and keep validation in the loaders.
- **Editors write sources, toolchains write baked files.** Code that edits a
  baked file today (material save, post-effect parameters, tileset edits,
  prefab apply/save) edits the JSON source and rebakes just that asset.
  Without a source tree (tests, assets created at run time) it encodes the
  baked file directly with the same encoder. `write_back_copy()` no longer
  applies to prefabs, since source and baked bytes now differ.
- **Extensions.** Names that scenes reference stay, except those that would
  claim to be JSON: `.shader.json` -> `.shader`, `.postfx.json` -> `.postfx`,
  input maps `.json` -> `.inputmap`. References in projects, templates, demo
  tools and docs change in the same step.
- **Input maps** lose run-time YAML/JSON loading: `load_action_maps()` takes
  baked files. YAML stays valid as a source format.
- **Prefab revision** becomes a hash of the baked bytes. Existing instances
  resync once.
