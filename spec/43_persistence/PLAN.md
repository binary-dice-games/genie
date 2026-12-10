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

## Step 5 — Scripts

**Goal.** Games save and load from Python (section 6.3, 6.4).

**Deliverables.**
- `genie.globals`, `genie.save.*`; `genie.Saved` backed by
  `ScriptComponent`'s `"saved"` map; `on_save`, `on_restore`,
  `on_save_finished`, `on_load_finished`.
- `script_manager` ticks the global tree's scripts (not `"__stash"`), keyed
  by scene instance, released only on global replacement.
- `genie.storage` moves to the save directory.

**Tests.** `Saved` round trip; callback order; global-tree scripts tick
across switches and get no physics callbacks; storage location.

## Step 6 — Stash

**Goal.** Level state across visits (section 7).

**Deliverables.** `stash`, `unstash`, `has_stash`, `clear_stash` on
`save_manager` and `genie.save`; `"__stash"` layer.

**Tests.** Round trip across a level switch; stash carried through a file
save and load.

## Step 7 — Editor, app and audio participant

**Goal.** Play mode and the player behave as section 8 describes.

**Deliverables.** Play resets / Stop discards the global tree and cancels
requests; Hierarchy `Globals` root in play mode; "Clear Save Data";
`.genie/` excluded from scanning and packaging; `SDL_GetPrefPath` save dir
in the player; music-track participant in `audio_manager`.

**Tests.** Editor session tests for reset/discard and save location;
packaging ignores `.genie/`.

## Step 8 — Demo, docs, wasm

**Goal.** Show and document the feature.

**Deliverables.** `projects/demo` persistence scene (pickup, door, global
counter, save/load keys, slot list); `docs/persistence.md` and a README
"Further Documentation" row and feature line; spec 23 section 9.3 updated
for the storage location; IDBFS mount and sync in the browser build.

**Tests.** Demo saved, changed, loaded and screenshotted on both backends;
wasm build run noted here (or recorded as not verified).

## Completion Criteria

- Every DESIGN section 12 test exists and passes on Linux.
- No frame waits on save or load I/O; `capture_ms` of the demo's save is
  recorded here.
- `spec/INDEX.md`, README and docs reflect the final state; deviations are
  recorded in DESIGN.md.
