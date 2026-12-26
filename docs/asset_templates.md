# Dropping assets into a scene

Drag a tile from the **Assets** panel onto:

| Target | Result |
|---|---|
| **Scene** view | An object under the cursor, a child of the selected object (top level of the active layer with nothing selected). The selection is kept, so you can drop several. |
| **Hierarchy** row | An object under the row, or before/after it (top/bottom quarter). |
| **Hierarchy**, below the rows | A top-level object of the shown layer. |
| **Layers** scene row | A top-level object of the active layer. |

One drop is one undo step.

| Asset | Components |
|---|---|
| Atlas image | Pose, Sprite (`image`) |
| Sound | Pose, Audio Source |
| Video | Pose, Sprite (320x180), Video (autoplay) |
| Font | Pose, Text |
| Script | Pose, Script (one slot) |
| Tileset | Pose, Tilemap |
| Animation | Pose, Animation |
| Sprite shader | Pose, Sprite (100x100) |
| Prefab | A linked instance ([prefabs](prefabs.md)) |

Other kinds (loose image files, post effects, scenes, worlds) create nothing
unless the project gives them a template. A sprite shows atlas images only, so
pack an image into an atlas to drop it as a sprite.

## Project templates

`editor/asset_templates/<kind>.json`, beside `genie.project`, replaces the
built-in template of a kind or adds one. `<kind>` is one of `AtlasImage`,
`TextureAsset`, `SoundAsset`, `VideoAsset`, `FontAsset`, `ScriptAsset`,
`TilesetAsset`, `AnimationAsset`, `ShaderAsset`, `PostEffectAsset`,
`WorldAsset`.

`editor/asset_templates/SoundAsset.json`:

```json
{ "name": "{name}",
  "components": [
    { "class": "PoseComponent" },
    { "class": "AudioSourceComponent",
      "fields": { "sound_name": "{path}", "autoplay": true, "loop": true } } ] }
```

`{path}` is the asset's reference (`textures/demo.atlas#hero` for an atlas
image) and `{name}` its image name or file name without extension. Fields
follow the same rules as the Create templates
(`editor/object_templates.json`); `"object_class"` picks an `Object` subclass.

State that no field holds is set by a method call, which needs the method that
undoes it:

```json
{ "class": "ScriptComponent",
  "calls": [ { "method": "add_slot", "params": { "script": "{path}", "class_name": "" },
               "undo": "remove_slot", "undo_params": { "index": 0 } } ] }
```
