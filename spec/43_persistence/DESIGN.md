# 43_persistence — saving and loading game progress

Status: implemented; the browser (IDBFS) build is unverified (see the step
results in [PLAN.md](PLAN.md)).

Builds on [01_core_architecture](../01_core_architecture/DESIGN.md),
[04_scene_graph](../04_scene_graph/DESIGN.md),
[05_server](../05_server/DESIGN.md),
[23_scripting](../23_scripting/DESIGN.md),
[24_prefabs](../24_prefabs/DESIGN.md),
[35_async_loading](../35_async_loading/DESIGN.md) and
[36_asset_packages](../36_asset_packages/DESIGN.md).

## 1. Purpose and scope

Let a game save its progress to a file and restore it later. Saving and
loading both run in the background, like asynchronous scene loading: no frame
waits on file I/O, serialization or asset decoding.

Two parts:

1. **Snapshots of subtrees.** A save holds copies of chosen subtrees of the
   scene hierarchy (objects with their descendants, or a whole scene),
   serialized with bison. A load puts each subtree back where it came from,
   replacing what is there now.
2. **The global tree.** A per-session scene, `__global`, that survives scene
   loading, unloading and switching. A game keeps data there that belongs to
   the playthrough rather than to one level: inventory, health, quest flags,
   unlocked levels, the state of levels the player has left (section 7).

In scope:

- the save file format, slots, atomic writes, metadata read without loading
  the whole file;
- `save_manager` (bison methods), its events, and the `genie.save` /
  `genie.globals` script API;
- script variables that persist in saves (`genie.Saved`) and save/restore
  callbacks;
- C++ participants, so a manager or a project extension can add its own data
  to a save;
- play-mode behaviour in the editor.

Out of scope:

- runtime state that is not in bison fields: animation playback time,
  particles alive, sound positions, running coroutines, Python attributes
  that are not `genie.Saved`. Restored objects start that state afresh
  (section 10);
- cloud saves, encryption, signing against tampering;
- migrating saves between game versions beyond reporting the version
  (section 5.3);
- networked saves: only the host or an offline session saves (section 9);
- an editor save-slot browser and MCP save tools (later work).

Owns `src/persistence/` (new). Changes `src/server` (scene_manager,
genie_context, genie_registry), `src/loading` (restore jobs),
`src/scene/script_component`, `src/scripting` (`genie.save`,
`genie.globals`, `genie.Saved`, callbacks, `genie.storage` location),
`src/server/session_tick` (`update_session()` order), `src/editor` (play
mode, Hierarchy), `src/config` keys, `app/`, `projects/demo`, `docs/`.

## 2. Design goals

1. **No stalls.** Serialization, compression, checksums, file I/O,
   deserialization and asset decoding run on workers. The render thread only
   copies the saved subtrees (capture) and attaches restored ones (commit),
   each once, at a frame boundary.
2. **Consistent.** A save is a snapshot of one frame boundary. A load is
   applied in one frame: nothing is drawn or simulated half restored.
3. **Safe failure.** A failed or cancelled save leaves the previous file of
   that slot intact. A failed or cancelled load leaves the session untouched.
4. **One mechanism.** Saved data is ordinary scene content, written with the
   same bison serialization as `scene::save()`; no second persistence format
   per component.
5. **Global data survives levels.** The global tree is never unloaded,
   replaced or released by scene loading or switching.
6. Same behaviour on Linux, Windows and the browser.

## 3. Key abstractions

| Type | Where | Role |
|---|---|---|
| global tree | `scene_manager`, key `"__global"` | a `scene` that is always loaded, never active, never released by a switch |
| `save_manager` | `src/persistence/save_manager.*`, `"__GenieSaveManager"`, friendly name `save_manager` | per-session: save and load requests, slots, stash, participants |
| `SaveGame` | `src/persistence/save_game.*`, bison class | the body of a save: entries and participant data |
| `SaveInfo` | same, bison class | the small header object: slot metadata read by `list` |
| `SaveEntry` | same, bison class | one saved subtree and where it goes back |
| `save_file` | `src/persistence/save_file.*`, C++ only | file layout, checksum, atomic write, slot paths |
| `save_participant` | `src/persistence/save_participant.hpp`, C++ only | hook for a manager or extension to add data |

### 3.1 The global tree

A `scene` created by `context::attach_managers()` and registered in
`scene_manager` under the reserved key `"__global"`, with one layer
`"globals"`. Being a `scene`, it has stable object ids, `find_object`,
`link_parents`, the component index and the RMI/script surface for free.

Invariants:

- Never the active scene: `set_active("__global")` throws, and registering it
  never makes it active (`store(..., may_activate=false)`).
- `scene_manager.unload`, `load`, `create` and `add` on `"__global"` throw.
  Its content changes only through object operations (spawn, destroy,
  `add_object`, field writes) and through `save_manager`.
- `for_each_scene()` skips it, so the per-scene managers never tick it, and
  `begin_scene_frame()` never releases it.
- Only scripts run there (section 6.4). Physics, rendering, audio,
  navigation, animation, particles and video ignore it: it holds data, not a
  world. A `Viewport` naming `"__global"` draws nothing.
- At session start, and on `save_manager.reset_globals()`, it is seeded by
  loading the project's `persistence.global_scene` (a normal `.scene` file)
  into it; with no such setting it starts with the empty `"globals"` layer.
- The reserved layer `"__stash"` (section 7) is created on demand; its
  objects never run scripts.

### 3.2 `SaveEntry`

| Field | Type | Meaning |
|---|---|---|
| `kind` | key | `Globals`, `Scene` or `Subtree` |
| `scene_name` | key | the scene the subtree came from (`"__global"` for the global tree) |
| `scene_path` | string | that scene's `source_path()`, empty if it was built in memory |
| `layer` | key | layer of the subtree root (`Subtree` only) |
| `parent_id` | key | id of the root's parent object; 0 = a layer root |
| `slot_key` | key | the root's key in its parent's `"children"` or the layer's `"objects"` |
| `object_id` | key | id of the subtree root |
| `payload` | `dynamic_ptr` | the copied `Object` (`Subtree`) or `Scene` (`Globals`, `Scene`) |

### 3.3 `SaveGame` and `SaveInfo`

`SaveInfo`: `format` (int32), `game_version` (string, from
`persistence.game_version`), `project` (string), `created` (string, ISO 8601
UTC: bison fields have no 64-bit integer), `play_time` (float seconds, from `save_manager`'s clock),
`active_scene` (string, the registered
scene name) and `active_scene_path` (string), `meta` (a nested
dynamic of JSON-compatible values the game chooses: level title, chapter,
character name).

`SaveGame`: `entries` (collection of `SaveEntry`, in capture order) and
`participants` (a nested dynamic, one child per participant name).

## 4. Data flow

### 4.1 Frame order

`save_manager::pump()` runs in `update_session()` right after
`scene_loader::pump()` and before `scene_manager::apply_switch()` /
`begin_scene_frame()`, in every simulation state:

```
scene_loader.pump()     # advances load and restore jobs (35)
save_manager.pump()     # captures pending saves; commits ready restores
begin_scene_frame()     # switch, release (35 section 4)
input / scripts / ... / physics / ...
```

At that point no script, coroutine or physics step is running, so the
captured state is the end of the previous frame and a commit is visible to
the whole next frame.

### 4.2 Save

1. `save(slot, request)` validates the slot name and the roots, assigns a
   request id and queues the request. It returns at once.
2. **Capture** (render thread, next `pump()`): call `on_save` on the scripts
   of the saved objects (section 6.3) and `capture()` on every participant;
   then deep-copy each root with `clone_ptr()` into a `SaveEntry`. Only this
   step reads live objects. Its cost is proportional to the copied subtrees
   and is reported in `save_finished`'s `capture_ms`.
3. **Write** (I/O worker): serialize `SaveInfo` and `SaveGame`, compute the
   checksum, write `<slot>.save.tmp`, flush, keep the old file as
   `<slot>.save.bak`, rename the temporary file over `<slot>.save`. On the
   browser, sync the file system to IndexedDB afterwards.
4. Events `game_save_finished` or `game_save_failed` on the render thread.

The copy belongs to the job; later edits to the live scene do not reach it.

### 4.3 Load

1. `load(slot, request)` queues a request and returns its id.
2. **Read** (worker): read and check the file (section 5), deserialize
   `SaveInfo` and `SaveGame`, `link_parents()` and reindex each payload. The
   payloads stay private to the job.
3. **Scene** (if needed): when the save's `active_scene_path` is not the
   active scene's path, or `request.reload_scene` is set and there is no
   `Scene` entry, the job loads that scene through a `scene_loader` job
   (dormant, with the request's `loading_scene` if any, section 6.2 of
   [35](../35_async_loading/DESIGN.md)). A `Scene` entry *is* the scene:
   no file is read for it.
4. **Assets**: dependency discovery
   ([35](../35_async_loading/DESIGN.md) section 5) over every payload, then
   asset loading and budgeted finalizing exactly as for a scene, so restored
   objects draw without first-use decoding. Assets that fail are listed in
   `failed_assets` and do not fail the load.
5. **Validate** (render thread, before any change): every `Subtree` entry
   names a scene that is loaded or being loaded by this job, and a layer that
   exists there. A failing entry fails the whole load (goal 3).
6. **Commit** (render thread, one `pump()`), in this order:
   1. `Globals`: replace the global tree's content with the payload's layers
      (the `scene` instance stays, so `"__global"` references stay valid).
   2. `Scene`: register the payload under `scene_name` with
      `scene_manager.publish_loaded()` (packages acquired as for a loaded
      scene).
   3. `Subtree`: in the target scene, if an object with `object_id` exists,
      detach it (`layer::remove_subtree()` then erase, the path
      `genie.scene.destroy` uses). Attach the payload under `parent_id` at
      `slot_key`; if that parent no longer exists, at the layer root. Then
      `link_objects()` and `reindex_objects()`.
   4. `restore()` on every participant with its data (an absent entry
      means "saved before this participant existed": the participant
      resets).
   5. Activate the save's active scene if it is not active.
7. Runtime state follows the existing paths: objects removed by the commit
   get `on_disable`/`on_destroy` and lose their bodies, sounds and particles,
   as for `destroy`; attached objects are picked up by the managers next
   tick as for `spawn`, and their scripts run `on_awake`/`on_start` with
   restored `genie.Saved` values, then `on_restore` (section 6.3). A scene
   that becomes active is built anew, as in
   [35](../35_async_loading/DESIGN.md) section 4.
8. Events `game_load_finished` or `game_load_failed`.

Restore jobs are a job kind of `scene_loader` (`restore`), sharing its worker
pool, its one-job-at-a-time queue, cancellation and progress reporting. Save
writes use one dedicated I/O worker in `save_manager`, so a save never waits
behind a long load.

### 4.4 Ids after a restore

Saved objects keep their ids, so ids stored in fields or `genie.Saved`
variables still name the same objects after a load. If a restored object's id
is already used by a live object outside the replaced subtree in the same
scene, the restored object gets a fresh id and a warning is logged.

Script `Ref`s to objects inside a replaced subtree become stale, as after
`destroy`; scripts find them again by id, name or tag after
`on_game_loaded`.

## 5. File format

### 5.1 Layout

```
offset 0   "GSAV"            magic
       4   u32 format        1 for this design, bumped on layout changes
       8   u32 info_size     bytes of the SaveInfo stream
      12   u32 body_size     bytes of the SaveGame stream
      16   u32 crc32         of the two streams
      20   SaveInfo stream   bison stream_serializer
           SaveGame stream   bison stream_serializer
```

Little-endian. `list()` and `info()` read only the header and the `SaveInfo`
stream. A load checks the magic, format, sizes against the file size and
`persistence.max_file_mb`, and the checksum before deserializing anything,
then deserializes with stream exceptions on, as `scene::load()` does.

### 5.2 Location and slots

A slot is a name matching `[A-Za-z0-9_-]{1,64}`; its file is
`<save dir>/<slot>.save`. Scripts and RMI clients name slots, never paths.

| Run | Save directory |
|---|---|
| packaged player and `--mode=game` | `SDL_GetPrefPath(org, app)` + `saves/`, from the project's `"organization"`/`"name"` |
| editor play mode | `<project>/.genie/saves/` (not packaged; `.gitignore` entry) |
| no project (tests) | `<session sandbox>/genie/saves/` |
| browser (any mode) | `/genie/saves/` on an IDBFS mount, synced after each write and delete |

`persistence.dir` overrides it. `genie.storage` (spec 23 section 9.3) moves
its `storage.json` to the same directory, and `settings.json` (spec 44
section 8.2) is there too, so settings and saves live together. The owner
of a session decides the directory before the managers exist
(`context::save_dir`, set by `server::on_session_created()`), because the
settings are read while they are attached.

### 5.3 Compatibility

The format is versioned; a file with a newer `format` is rejected with a
clear error. Content is tolerant the way scene files are: a field missing
from a saved object takes the class default, and an object of an unknown
class loads as plain data (spec 41 section 5.5). Games compare
`info(slot).game_version` with their own and decide whether to offer the
slot; genie does not migrate content.

## 6. Public API contract

### 6.1 `save_manager` methods

| Method | Parameters | Result and failure |
|---|---|---|
| `save` | `slot`; optional `objects` (array of object refs or ids, in the active scene), `scene` (bool, save the whole active scene, default false), `globals` (bool, default true), `meta` (dynamic) | `request` (int). Throws on a bad slot name, an object that is not in a loaded scene, two roots where one contains the other, or nothing to save. A pending save to the same slot is superseded. |
| `load` | `slot`; optional `loading_scene`, `reload_scene` (bool, default false), `preload` | `request` (int). Throws on a bad slot name. A missing or corrupt file fails the request (`game_load_failed`), it does not throw. Cancels an unfinished load. |
| `cancel` | `request` | no-op if terminal; a save past capture still finishes writing |
| `status` | `request` | `state` (`queued`, `capturing`, `writing`, `reading`, `loading`, `committing`, `done`, `failed`, `cancelled`), `progress`, `error`, `slot` |
| `list` | | array of `SaveInfo` plus `slot` and `size`, newest first; unreadable files listed with `error` |
| `info` | `slot` | one such entry; throws if the slot does not exist |
| `delete` | `slot` | removes the file and its `.bak`; no-op if absent |
| `exists` | `slot` | bool |
| `reset_globals` | | re-seeds the global tree (new game); applied at the next `pump()` |
| `clear_all` | | removes every slot, `.bak` and `.tmp` file in the save directory; returns the slot count |
| `stash` / `unstash` / `has_stash` / `clear_stash` | section 7 | |

`list`, `info`, `exists` and `delete` touch only small files and the
directory, synchronously, on the calling thread; they never take the session
lock while doing I/O. C++ callers also get `save_now()`/`load_now()` for tests
and tools, which run every stage on the calling thread (`load_now` throws on
failure), `flush_writes()` (wait for queued writes), `set_directory()` and
`set_ignore_root()` (the project whose `.gitignore` gets `.genie/` on the
first write).

No new C ABI functions: hosts reach these through
`genie_find_manager(g, "save_manager")`, as every manager (spec 05).

### 6.2 Events

`source_id` is the slot name key; delivered on the render thread.

| Channel | Extra params |
|---|---|
| `game_save_finished` | `capture_ms`, `bytes` |
| `game_save_failed` | `error` |
| `game_load_progress` | `progress`, `stage` |
| `game_load_finished` | `failed_assets` |
| `game_load_failed` | `error` |
| `game_load_cancelled` | |

All carry `request` and `slot`. Load progress reuses spec 35's stages and
monotonic progress.

### 6.3 Scripts

| Python | Meaning |
|---|---|
| `genie.globals` | the global tree: `find`, `find_all`, `find_by_tag`, `objects_with`, `spawn`, `instantiate`, as `genie.scene` (23 section 9.2); `genie.globals.scene` is its `Ref` |
| `genie.save.save(slot, objects=(), scene=False, globals=True, meta=None)` | `save_manager.save` |
| `genie.save.load(slot, loading_scene=None, reload_scene=False)` | `save_manager.load` |
| `genie.save.list()`, `info(slot)`, `exists(slot)`, `delete(slot)`, `reset_globals()` | the same methods |
| `genie.save.stash(key, objects)`, `unstash(key)`, `has_stash(key)`, `clear_stash(key=None)` | section 7 |
| `x: int = genie.Saved(0)` | a script variable kept in saves |

`genie.Saved` variables are stored in a new `"saved"` map field on
`ScriptComponent` (object level, shared by its slots, like spec 39's `"net"`
map). Kinds: the param kinds plus object ids. The default applies when the
name is absent from the map. A variable is either `NetVar` or `Saved`, not
both: the `"net"` map is a field of the object, so `NetVar`s are saved
anyway.

New `Behaviour` callbacks:

- `on_save(self)`: before capture, on every script of every saved object, so
  it can write derived state into `Saved` variables or fields.
- `on_restore(self)`: after the commit, on every script of every restored
  object, after its `on_start`.
- `on_game_saved(slot, error)` and `on_game_loaded(slot, error)`
  (`error` is `None` on success; not `on_load_finished`, which spec 35
  already gives to scene loads): delivered to the scripts of the active
  scene and of the global tree.

No handle is returned to scripts, for the reason spec 35 gives: the caller
may be destroyed by the load it started.

### 6.4 Scripts in the global tree

`script_manager` ticks the global tree's scripts as well as the active
scene's, outside the `"__stash"` layer, so a "game manager" object can live
across levels (Unity's `DontDestroyOnLoad`). They get the lifecycle
callbacks, `on_tick`, `on_late_tick`, messages, events and coroutines, but
no physics, pointer or trigger callbacks (the global tree has no world).
Their instances are not released by scene switches; they are released only
when the global tree is replaced by `reset_globals()` or a `Globals` restore.
`script_manager` keys the global tree's instances by its scene instance, so
they never mix with the active scene's (spec 35 section 4).

### 6.5 C++ participants

```cpp
struct save_participant {
  virtual ~save_participant() = default;
  virtual bison::dynamic_ptr capture() = 0;            // render thread
  virtual void restore(const bison::dynamic_ptr&) = 0; // render thread; null = reset
};
void save_manager::add_participant(bison::key_t name,
                                   std::weak_ptr<save_participant>);
```

Used by this project for `save_manager`'s own play-time clock and
`audio_manager`'s current music track. Project extensions
([41](../41_project_extensions/DESIGN.md)) register theirs from the session
hook. `capture()` returns a copy; workers never call participants.

### 6.6 Configuration

| Key | Default | Meaning |
|---|---|---|
| `persistence.global_scene` | empty | scene seeding the global tree |
| `persistence.game_version` | empty | stored in every save |
| `persistence.dir` | per section 5.2 | save directory override |
| `persistence.max_file_mb` | 64 | larger files are refused when loading and saving |
| `persistence.keep_backup` | true | keep `<slot>.save.bak` |

## 7. Level state across visits: the stash

Leaving a level unloads it, so a game that wants opened doors and looted
chests to stay that way on return keeps them in the global tree:

- `stash(key, objects)` copies the subtrees, as a save capture does, into
  the global tree's `"__stash"` layer under an object named `key` (one
  `SaveEntry`-shaped child per root). It runs at the next `pump()`, without a
  file. A later stash under the same key replaces it.
- `unstash(key)` restores those entries into the active scene with the
  commit rules of section 4.3 step 6.3 (assets preloaded first, so it is
  asynchronous too) and keeps the stash; `clear_stash(key)` drops it.
- Typical use: a level script stashes its `Dynamic` group in `on_disable`
  (or before calling `load_async`) and unstashes it in `on_start` when
  `has_stash` says so.

Because the stash lives in the global tree, a file save with `globals=True`
carries every visited level's state with it.

## 8. Editor and play mode

- In edit mode the global tree exists (seeded) but is hidden. In play mode
  the Hierarchy shows it as a second, locked root, `Globals`: its objects
  can be selected and inspected, but have no row buttons or context menu
  (play-mode edits to the global tree are discarded on Stop anyway).
- Play resets the global tree from `persistence.global_scene`; Stop discards
  it, cancels save and load requests, and waits for an in-flight write to
  finish (`flush_writes()`; it is short and its target is outside the
  project's assets).
- Saves made in play mode go to `<project>/.genie/saves/`; the first write
  appends `.genie/` to the project's `.gitignore`. The Edit menu gets
  "Clear Save Data", which deletes that directory's slots.
- `.genie/` lies outside `assets/` and `resources/`, so asset scanning and
  packaging never see it; project-wide walks skip it.

## 9. Design decisions

- **Subtrees, not a per-component save format.** Writing the same bison
  objects the scene file holds means every component and every future
  field is saved with no extra code, and restoring reuses spawn/destroy.
  Rejected: a `Saveable` attribute on fields with per-field diffs against the
  scene file (fragile when the scene file changes, and needs identity for
  spawned objects).
- **Whole-subtree replacement.** An entry replaces its root and everything
  below it, so objects spawned or destroyed since the level loaded come back
  exactly as saved. Games group dynamic content under a few container
  objects and save those. Rejected: merging by id, which cannot tell a
  destroyed object from one added to the level file later.
- **Saves are snapshots; prefab sync is skipped on restore.** Runtime
  changes are not prefab overrides, so syncing restored prefab instances
  (spec 24 section 6.5) would undo them.
- **The global tree is a `scene`, not a manager-held dictionary.** It gets
  ids, lookup, scripts, the editor, RMI and serialization unchanged;
  `genie.storage` remains for settings that are not part of a playthrough.
- **Global tree is data plus scripts.** Physics, drawing and the other
  per-scene systems assume one world (spec 35 section 7). An object that must
  be visible in every level is rebuilt by each level from global data.
- **Copy on the render thread, write on a worker.** bison objects are not
  safe to read while the render thread writes them, and copy-on-write is not
  available; a deep copy at a frame boundary is the cheapest consistent
  snapshot. Its cost is measured (`capture_ms`) and kept small by saving
  subtrees, not whole scenes.
- **Restores are `scene_loader` jobs.** They need the same worker read,
  dependency discovery, asset preload, budgeted finalizing, cancellation and
  loading screen; one queue also orders a restore after a scene load it
  depends on.
- **Two serialized objects in one file.** The slot list reads metadata
  without deserializing level content.
- **Atomic writes with a backup.** A crash or power loss during a save never
  destroys the last good save.

## 10. Constraints and invariants

- Only the render thread reads or writes live scene objects, calls scripts
  and participants, and commits. Workers hold no session lock and no strong
  reference to a manager (spec 35 section 8).
- A RMI or C ABI call never waits on a save or load; it polls `status` or
  listens to events.
- At most one load runs at a time; a new load cancels the previous one.
  Saves are queued; a save and a load requested in the same frame run in
  request order (a save after a load captures the restored state).
- Session destruction cancels requests, finishes or abandons the
  temporary file (never the slot file), and joins the I/O worker.
- Not saved, restarted on restore: animation time and the frame override,
  property animation playback, live particles, sound and video positions,
  coroutines, physics contacts, navigation paths, Python attributes other
  than `genie.Saved`. Physics restarts from the saved pose and `"velocity"`
  fields.
- Network sessions: `save` and `load` throw on a non-host peer; a host load
  replicates through the normal spawn/destroy and scene paths (spec 39
  section 10). The global tree is not replicated.
- Errors: `std::runtime_error` for bad calls; worker exceptions become a
  failed request; the C ABI converts as always.
- Saved files are untrusted input: size and checksum checks first, stream
  exceptions on, payload root classes checked (`Scene` for `Globals`/`Scene`,
  `Object` for `Subtree`) before anything is attached.

## 11. Integration boundaries

- Depends on `scene::source_path()`, `clone_ptr()`, `link_objects()`,
  `remove_subtree()`, `reindex_objects()`
  ([04](../04_scene_graph/DESIGN.md)); `scene_manager` and session wiring
  ([05](../05_server/DESIGN.md)); `scene_loader` jobs, dependency discovery
  and the frame flow ([35](../35_async_loading/DESIGN.md)); packages for
  restored scenes ([36](../36_asset_packages/DESIGN.md)); script lifecycle
  and `genie.storage` ([23](../23_scripting/DESIGN.md)).
- `scene_manager` gains the reserved `"__global"` key and its guards;
  `for_each_scene()` and `begin_scene_frame()` skip it.
- No wish or bison change is expected. If concurrent serialization of a
  private copy on a worker turns out to touch shared bison state (key-name
  registry writes, prototype caches), the fix goes into bison through the
  propose-then-approve process in `CLAUDE.md`; spec 35's thread-safety audit
  is the starting point.

## 12. Testing

- File: round trip of `SaveInfo`/`SaveGame`; truncated, wrong magic, newer
  format, bad checksum and oversize files fail without attaching anything;
  an interrupted write keeps the previous slot file.
- Save: captures one frame boundary (edits after `save()` returns but before
  capture are included; edits after capture are not); frames advance while
  the write is blocked (fake I/O, no wall-clock assertions).
- Load: subtree replacement brings back spawned and destroyed children;
  missing parent falls back to the layer root; id collisions are resolved;
  a failure at validation leaves the session unchanged; cancel; load of a
  save made in another level loads that level first; restored objects draw
  without further decoding.
- Global tree: survives `load`, `load_async`, `set_active` and `unload` of
  other scenes; cannot be activated, unloaded or replaced through
  `scene_manager`; its scripts tick across switches and never receive
  physics callbacks; `reset_globals`.
- Scripts: `genie.Saved` round trip, `on_save`/`on_restore` order,
  `on_game_saved`/`on_game_loaded` with and without error.
- Stash: round trip across a level switch, and through a file save.
- Editor: play resets and stop discards the global tree; saves land in
  `.genie/saves/`.
- Demo: a scene with a pickup, a door and a counter in the global tree,
  saved, changed, loaded and screenshotted on both backends.
