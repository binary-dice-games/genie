# Shared assets

Assets used by more than one example. Every game mounts this folder as `shared`
through its `genie.project`:

```json
"folders": ["../shared"]
```

The source `shared/textures/ui.meta` is then the asset `shared/textures/ui.atlas`
in every game, and each game bakes its own copy
([how it works](../../docs/examples.md#sharing-assets-between-projects)).

| Folder (create when first needed) | Contents |
|---|---|
| `audio/music/`, `audio/sfx/` | Music and sound effects |
| `fonts/` | Fonts |
| `input/` | Input maps |
| `prefabs/` | Prefabs |
| `scripts/` | Script libraries and behaviours |
| `shaders/`, `postfx/` | Sprite shaders and post effects |
| `textures/`, `tilesets/` | Atlases and tilesets |

## Rules

- Put an asset here when a second game needs it, not before. Move it with its
  `.meta` and `.info`, and update the first game's references.
- Nothing here may refer to an asset of one game.
- A change here changes every game: run them all before committing.
- Describe each asset with an `.info` file, including its `license`.
