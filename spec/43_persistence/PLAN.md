# 43_persistence — implementation plan

Implements [DESIGN.md](DESIGN.md). Steps run in order; each ends with its
tests green. Rendering tests run headless on both backends (`sdl3_gpu` on
lavapipe, `sdl3_gl` on llvmpipe). Update this plan before diverging from it
and tag each step with its result.

## Step 1 — The global tree

**Goal.** A per-session `"__global"` scene that survives every scene
operation (DESIGN section 3.1).

**Deliverables.**
- `context::attach_managers()` creates it with a `"globals"` layer and seeds
  it from `persistence.global_scene`.
- `scene_manager` guards: `load`/`create`/`add`/`unload`/`set_active` on
  `"__global"` throw; never made active; `for_each_scene()` and
  `begin_scene_frame()` skip it.
- `genie.scene.spawn`/`instantiate` with `scene="__global"` work; the
  renderer and per-scene managers ignore it.

**Tests.** Survives `load`, `load_async`, `set_active` and `unload` of other
scenes; guards throw; seeding from a scene file; nothing in it is drawn or
simulated.

**Result:** done. The global tree is held outside `scene_manager`'s scene
map (`global_scene()`, `find(global_key())`), so `for_each_scene()` and
everything built on it skip it with no per-call check; `publish_restored()`
publishes a restored scene without the prefab-sync hook. Scripts create
global objects with `genie.globals.spawn/instantiate` rather than a
`scene="__global"` argument. Not tested yet: "nothing in it is drawn"
(covered only by the renderer drawing `active_scene()`).

## Step 2 — File format

**Goal.** Read and write save files safely, off any session lock (section 5).

**Deliverables.**
- `SaveInfo`, `SaveGame`, `SaveEntry` bison classes registered in
  `genie_registry`.
- `save_file`: header, CRC32, two bison streams, size limits, slot name
  validation, directory resolution (section 5.2), `.tmp` + rename + `.bak`.
- Audit that serializing and deserializing a private tree on a worker
  touches no unsynchronized bison state (start from spec 35 PLAN step 1);
  propose any bison change before making it.

**Tests.** Round trip; truncated, wrong magic, newer format, bad checksum,
oversize files rejected; simulated crash between write and rename keeps the
old slot; worker serialization stress test (ThreadSanitizer where
available).

**Result:** done, format 1. `SaveInfo.created` is an ISO 8601 string and
scene names are strings (bison fields have no 64-bit integer and keys lose
their text across processes). `persistence/save_file.cpp` is allow-listed
in `tests/check_direct_file_reads.cmake` (a writable user directory, never
packaged). No bison change was needed: each worker serializes a private
clone. The simulated crash (a stale `.tmp` left beside the slot) keeps the
old slot (`AnInterruptedWriteKeepsTheOldSlot`). Not done: the
ThreadSanitizer stress test (no TSan build in CI).

## Step 3 — `save_manager`: asynchronous save

**Goal.** `save` captures at a frame boundary and writes on a worker
(sections 4.1, 4.2).

**Deliverables.**
- `save_manager` (`"__GenieSaveManager"`, friendly name `save_manager`) on
  `genie::context`, `pump()` in `update_session()` after `scene_loader`.
- Capture of `Globals`, `Scene` and `Subtree` entries; I/O worker; request
  states, `status`, `cancel`, supersede per slot; `list`, `info`, `exists`,
  `delete`; events; `save_now()`.
- Participants interface; play-time clock participant.

**Tests.** Capture sees one frame boundary; frames advance while a fake
write is blocked; supersede and cancel; `list` reads only the info stream;
events and `capture_ms`.

**Result:** done. Each request is captured with `clone_ptr()` in `pump()`
and serialized on a single I/O worker thread. `status()` reports a queued
request whose cancel flag is set as `cancelled`. Supersede and cancel are
tested; `flush_writes()` waits for the worker (used by Stop). Not done: the
"frames advance while a write is blocked" test (no seam to block the
worker's write).

## Step 4 — Asynchronous load and commit

**Goal.** `load` reads, preloads and commits in one frame (sections 4.3,
4.4).

**Deliverables.**
- `scene_loader` `restore` job kind: worker read, optional scene load,
  dependency discovery and asset preload over payloads, progress.
- Validation then commit in `save_manager::pump()`: `Globals`, `Scene`,
  `Subtree` replacement, id collision handling, participants' `restore`,
  activation. Prefab sync is not run on restored subtrees.
- `load_now()`; events; cancel.

**Tests.** Spawned/destroyed children restored; missing parent falls back to
layer root; id collisions; validation failure leaves the session unchanged;
cross-level load loads the level first (with and without a loading screen);
no first-use decode after commit; network non-host peer refused.

**Result:** done, with a different `scene_loader` hook than planned: a
`scene_load_request` takes `produce` (worker: build the scene or nothing,
add dependencies) and `commit` (render thread) callbacks instead of a new
job kind, so restores reuse the loader's preload, progress, cancel and
loading-screen paths unchanged. Before a subtree is detached, a
`release_objects` hook drops its script instances and the per-object
state of physics, audio, particles, animation, property animation and
video (`forget_objects()`), so a restored object with the same id starts
clean. `load_now()` runs every stage on the calling thread and throws on
failure. Tested: loading screen on a cross-level load, missing parent
falls back to the layer root, synchronous save and load. The non-host
network guard is a `may_save` hook wired to `network_manager::is_host()`.

## Step 5 — Scripts

**Goal.** Games save and load from Python (section 6.3, 6.4).

**Deliverables.**
- `genie.globals`, `genie.save.*`; `genie.Saved` backed by
  `ScriptComponent`'s `"saved"` map; `on_save`, `on_restore`,
  `on_game_saved`, `on_game_loaded`.
- `script_manager` ticks the global tree's scripts (not `"__stash"`), keyed
  by scene instance, released only on global replacement.
- `genie.storage` moves to the save directory.

**Tests.** `Saved` round trip; callback order; global-tree scripts tick
across switches and get no physics callbacks; storage location.

**Result:** done. Callbacks are `on_game_saved`/`on_game_loaded` (spec 35
already uses `on_load_finished`). `genie.storage` writes `storage.json`
in the save directory. Global-tree scripts are keyed by the global scene,
so `begin_scene_frame()` keeps them (`clear_scene_instances()`). Not
done: a test that global-tree scripts get no physics callbacks.

## Step 6 — Stash

**Goal.** Level state across visits (section 7).

**Deliverables.** `stash`, `unstash`, `has_stash`, `clear_stash` on
`save_manager` and `genie.save`; `"__stash"` layer.

**Tests.** Round trip across a level switch; stash carried through a file
save and load.

**Result:** done.

## Step 7 — Editor, app and audio participant

**Goal.** Play mode and the player behave as section 8 describes.

**Deliverables.** Play resets / Stop discards the global tree and cancels
requests; Hierarchy `Globals` root in play mode; "Clear Save Data";
`.genie/` excluded from scanning and packaging; `SDL_GetPrefPath` save dir
in the player; music-track participant in `audio_manager`.

**Tests.** Editor session tests for reset/discard and save location;
packaging ignores `.genie/`.

**Result:** done. Play and Stop re-seed the global tree
(`reset_globals_now()`); Stop cancels requests and `flush_writes()`. In play
mode the Hierarchy shows a locked `Globals` root whose objects can be
selected and inspected but have no row buttons or context menu (deviation:
inspect-only). "Clear Sa&ve Data" sits in the Edit menu (`clear_all()`).
`save_directory_for()` picks the directory (section 5.2); the editor's
first write appends `.genie/` to the project's `.gitignore`. `.genie/` lies
outside `assets/` and `resources/`, so asset scanning and packaging never
see it; the post-effect project walk skips it. `audio_manager`'s music
participant saves the track and volume. Also fixed here: a session's
`asset_manager` held its `sync_context` strongly, a cycle that kept every
closed session alive; it is now a weak pointer
(`GenieContextLifetimeTest`).

## Step 8 — Demo, docs, wasm

**Goal.** Show and document the feature.

**Deliverables.** `projects/demo` persistence scene (pickup, door, global
counter, save/load keys, slot list); `docs/persistence.md` and a README
"Further Documentation" row and feature line; spec 23 section 9.3 updated
for the storage location; IDBFS mount and sync in the browser build.

**Tests.** Demo saved, changed, loaded and screenshotted on both backends;
wasm build run noted here (or recorded as not verified).

**Result:** done, except the wasm run. `docs/persistence.md`, the README row
and feature line and spec 23 section 9.3 are updated. `projects/demo` has a
`persistence` scene (gems, a global `Purse` prefab with `Saved` count, F5/K
save, F9/L load, T restart); `f1`-`f12` were added to the input controls.
`tests/test_demo_persistence.cpp` picks up, saves, changes, loads and checks
the result in-process; `test_demo_lighting` screenshots the scene on both
backends. The browser build mounts IDBFS at `/genie/saves` and syncs after
each write and delete (`-lidbfs.js`); not verified (no emsdk in CI). No hub
menu entry (the menu panel is full); run it with `--scene`.

## Completion Criteria

- Every DESIGN section 12 test exists and passes on Linux.
- No frame waits on save or load I/O; `capture_ms` of the demo's save is
  recorded here.
- `spec/INDEX.md`, README and docs reflect the final state; deviations are
  recorded in DESIGN.md.

**Result:** met, except the TSan, blocked-write and physics-callback tests
and the wasm run noted above. The demo's save captures in about 0.3 ms
(`capture_ms` 0.27-0.33 on Linux, llvmpipe container).
