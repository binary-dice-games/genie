# Saving and loading

A save captures parts of the game state to a file in a **slot** and restores
it later. Both run in the background, like `load_async`: the game keeps
rendering while files are written, read and decoded. Design:
[spec/43_persistence/DESIGN.md](../spec/43_persistence/DESIGN.md).

## What a save holds

- **Subtrees** of the active scene: the objects you pass and everything under
  them, with all their components.
- Or the **whole active scene** (`scene=True`).
- The **global tree** (on by default): objects that survive scene switches.
- Script fields declared with `genie.Saved`.

Everything else (physics contacts, playing sounds, particles) restarts from
the restored objects. Keep a level's changing objects under one parent
("Dynamic") and save that subtree: the rest comes from the level file.

## The global tree

`genie.globals` is a scene that is never unloaded and never active. Put data
that travels between levels there (inventory, health, quest flags):

```python
import genie

inv = genie.globals.find('Inventory') or genie.globals.spawn('Inventory')
```

Its scripts tick whatever scene is active. `genie.scene.find` does not see
global objects; use `genie.globals.find`. A new game starts from the scene in
`persistence.global_scene` (or an empty `globals` layer):
`genie.save.reset_globals()`.

## Scripts

```python
import genie
from genie import Behaviour, Saved

class Chest(Behaviour):
    opened: bool = Saved(False)          # written into saves, restored

    def on_save(self):                   # just before capture
        ...
    def on_restore(self):                # after on_start of a restored object
        self.show_state(self.opened)

class Menu(Behaviour):
    def quick_save(self):
        genie.save.save('quick', objects=[genie.scene.find('Dynamic')],
                        meta={'title': 'Cave'})

    def on_game_saved(self, slot, error):  # error is None on success
        ...

    def quick_load(self):
        genie.save.load('quick', loading_scene='scenes/loading.scene')

    def on_game_loaded(self, slot, error):
        ...
```

| Call | Does |
|------|------|
| `save(slot, objects=None, scene=False, globals=True, meta=None)` | Capture at the next frame boundary, write in the background. |
| `load(slot, loading_scene=None, reload_scene=False)` | Restore; loads the saved level first if another one is active. |
| `list()` / `info(slot)` / `exists(slot)` / `delete(slot)` | Browse slots, newest first. |
| `reset_globals()` | New game: re-seed the global tree. |
| `stash(key, objects)` / `unstash(key)` / `has_stash(key)` / `clear_stash(key=None)` | Keep a level's state in memory while visiting another. |

Slot names use `A-Z a-z 0-9 _ -` (at most 64). A restore replaces each saved
subtree: objects spawned since the save disappear, destroyed ones come back,
ids are kept. A failed load (missing or corrupt file, missing layer) changes
nothing.

## Stash: levels that remember

```python
def on_enter(self, other):                     # level exit trigger
    genie.save.stash('cave', [genie.scene.find('Dynamic')])
    genie.scene.load_async('scenes/town.scene', 'level')

def on_start(self):                            # back in the cave
    if genie.save.has_stash('cave'):
        genie.save.unstash('cave')
```

Stashes live in the global tree, so they are part of every save.

## C++ and RMI

`save_manager` (RMI name `save_manager`) has the same methods; events are
`game_save_finished`, `game_save_failed`, `game_load_progress`,
`game_load_finished`, `game_load_failed` and `game_load_cancelled`. Engine
subsystems add their own state with `save_participant` (`capture()` /
`restore()`).

## Editor

In play mode the Hierarchy shows the global tree as a second root,
`Globals` (select an object to inspect it; no structural edits). Play
starts from a freshly seeded global tree and Stop discards it, cancels save
and load requests and waits for a write in progress. Edit > Clear Save Data
deletes the slots in the editor's save directory.

## Demo

`scenes/persistence.scene` in the demo project: walk over gems (children of
`Dynamic`), the count lives in a global `Purse` (`prefabs/purse.prefab`,
`genie.Saved`), F5/K quick-saves, F9/L quick-loads, T starts a new game.
Script: `projects/demo/assets/scripts/demos/persistence.py`.

## Files and settings

Saves are `<slot>.save` (with a `.bak` of the previous one), next to
`genie.storage`'s `storage.json` and the player's settings, `settings.json`
(`genie.settings`):

| Run | Save directory |
|-----|----------------|
| Editor play mode | `<project>/.genie/saves/` (`.genie/` is added to the project's `.gitignore` on the first save) |
| `--mode game`, packaged player | per-user data folder from the project's `"organization"`/`"name"` (`SDL_GetPrefPath`) + `saves/` |
| Browser | `/genie/saves`, kept in IndexedDB |
| No project (tests) | `<resources>/genie/saves/` |

`persistence.dir` overrides all of them. The file is a small header (magic
`GSAV`, format, sizes, CRC-32) followed by two bison streams: the slot info,
then the content. The music track (`genie.audio.play_music`) is saved and
restored with every save.

| Config key | Default | Meaning |
|------------|---------|---------|
| `persistence.dir` | per the table above | Save directory. |
| `persistence.global_scene` | empty | Scene that seeds the global tree. |
| `persistence.max_file_mb` | 64 | Larger files are refused. |
| `persistence.keep_backup` | true | Keep `<slot>.save.bak`. |
| `persistence.game_version`, `persistence.project` | empty | Written into each save's info. |
