# 62_sub_scenes — implementation plan

Implements [DESIGN.md](DESIGN.md); section numbers below refer to it. Each
step leaves the engine working and its tests green. Steps 1-6 deliver shared
overlays, step 7 streamed worlds, steps 8-10 the other systems. Steps 8, 9
and 10 do not depend on each other.

## Step 1 — Removing content safely

**Goal:** A layer or a large set of objects can leave a live scene cheaply
and without stale references. No sub-scene code yet.

**Deliverables:**
- `scene::remove_layer()`; attaching an already linked layer without
  rebuilding the component index.
- A structure counter in the scene, mixed into `component_generation()`
  (section 5.6).
- `layer::remove_subtrees()`: one index pass for the whole set. Detached
  objects have their parent and owning-layer pointers cleared.
- `context::release_objects(ids)`, taken from `save_hooks` and used by saves;
  adds `ui_manager`, vision and network `forget_objects()`. Script release in
  one pass over the instances.
- `ui_manager` drops panel ids on forget and no longer reindexes the scene's
  objects every frame.
- `tests/bench/sub_scene_bench.cpp`: attach and detach time for a reference
  chunk (1000 objects, 200 bodies, one 64x64 colliding tilemap). Record the
  numbers here.

**Tests:**
- A layer removed and another added in one frame changes the generation, and
  physics keeps no old body.
- Bulk removal gives the same index as removing one by one.
- Setting the pose of an object held after its layer is destroyed is safe
  (AddressSanitizer).
- After `release_objects` no manager holds state for the ids; a panel added
  again with the same id opens again.

## Step 2 — Root classes

**Goal:** A scene file can have a root class other than `Scene`.

**Deliverables:**
- Root `"class"` in the scene document and the baked format (version 2, old
  documents read as `Scene`), in `scene_codec`, `baked_prefab` and
  `scene_toolchain`; unknown classes warn and load as `Scene`.
- `src/sub_scene/`: `sub_scene`, `overlay_scene`, `world_chunk`,
  `sub_scene_ref`; the scene field `"sub_scenes"`; the hidden field
  `"sub_scene"` on layers and objects.
- `register_scene_class()` for extensions.

**Tests:**
- Round trip of class, own fields and references through source JSON and
  baked form; a version 1 document loads; an unknown class warns.
- A `SubScene` file opens and runs as an ordinary active scene.
- An extension class is created from a file.

## Step 3 — Attach and detach

**Goal:** A sub-scene that is already in memory can be attached and
detached, with every manager handling its content.

**Deliverables:**
- `sub_scene_manager`: instance table per host, `attach`, `detach`, `unload`,
  `status`, `list`, `instance_of`, `adopt`, and `pump()` at its place in the
  frame order (section 5.2).
- Preparation as plain functions without session access: checks, position,
  derived ids, `ObjectRef` remap, placement (sections 4.1-4.3).
- `load()` reads synchronously in this step only.
- `scene::save()` and the codec skip attached content and merge-created
  layers; the budgeted disposal queue.

**Tests:** the Graft, Active and Removal groups of section 10, and:
- a host with attached content saves to the same document as before;
- a dormant host keeps its content and rebuilds it on return; two hosts with
  the same overlay do not release each other's state.

## Step 4 — Asynchronous loading

**Goal:** Loading no longer blocks frames.

**Deliverables:**
- Sub-scene jobs in `scene_loader` through `produce`/`commit`, with
  priorities; no scene events or loading progress from them.
- Cancellation on `unload` and when the host is replaced or unloaded.
- `Auto` references read in the host's job and by the synchronous `load()`.
- Packages: an instance's own holder; the builder adds the packages of
  `Auto` references to the host's catalog entry and checks reference paths.

**Tests:**
- The Async group of section 10.
- A failing `Auto` reference is reported and the host still loads.
- `scene_load_finished` is sent only when `Auto` sub-scenes are ready, and they are
  attached before the first tick.
- Packages stay installed until the instance is gone; a reference
  to a missing file is a package builder error.

## Step 5 — Warm-up

**Goal:** The attach frame no longer pays for physics construction.

**Deliverables:**
- `sub_scene_warmup` and its use in the loader's finalizing phase.
- Physics: bodies and tilemap shapes built disabled within the budget,
  enabled on attach, discarded on unload.
- Attach and detach counters in `src/perf`.
- Benchmark repeated and recorded here. If anything but physics still
  dominates the attach frame, record it and add its warm-up in this step.

**Tests:**
- Disabled bodies touch nothing and are found by no query before the attach.
- The simulation after a warmed-up attach matches one without warm-up.
- Unloading a warmed-up instance leaves no body.

## Step 6 — Scripts, events and extensions

**Goal:** Games can use sub-scenes. The shared-overlay use case is complete.

**Deliverables:**
- `genie.sub_scenes`, `self.sub_scene`, the three callbacks; layer names
  resolved in the caller's instance first.
- Events (section 6.2) and RMI access to the manager.
- Extension hooks (section 6.4).
- `docs/sub_scenes.md` with a row in `README.md`; `docs/scripting.md` and
  `docs/loading.md` updated.
- Demo: one pause and inventory overlay used by two levels, preloaded and
  opened with an action; its items live in the global tree.

**Tests:**
- Every script call and callback, including a script that unloads its own
  sub-scene.
- Order of callbacks, `on_disable`, `on_destroy` and events on detach.
- Demo screenshots with the overlay open and closed on both backends.

## Step 7 — Streaming

**Goal:** Large worlds load around the player with bounded memory.

**Deliverables:**
- `sub_scene_streamer`, `StreamingFocusComponent`, the two distance fields,
  `is_ready_at`; first regions loaded with the host (section 5.8).
- `nav_manager::update_region()` and its coalesced trigger (section 5.7).
- Asset release after the grace time, with texture eviction in both
  renderers (section 5.9).
- Demo: a world of at least 4x4 chunks.

**Tests:**
- The Streaming and Assets groups of section 10.
- `update_region` gives the same grid as a full bake; an overlay causes no
  bake; many attaches cause one.
- Walking through the demo world and back returns the asset count to its
  starting value once the grace time (a fake clock) has passed.
- An agent finds a path across a chunk border.

## Step 8 — Persistence

**Goal:** Chunks remember their state, and saves include sub-scenes.

**Deliverables:** `keep_state` through the stash; `SubScene` save entries;
instance data in subtree entries; restores that load missing instances
(section 7.1); `docs/persistence.md` updated.

**Tests:**
- The Persistence group of section 10.
- An older save file still loads.
- An adopted enemy appears once after its chunk is unloaded and reloaded.

## Step 9 — Editor and MCP

**Goal:** Sub-scenes are authored without editing files by hand.

**Deliverables:** section 7.4: references in the Hierarchy, undoable
commands, locked previews, region gizmo and fit, play and stop, new-file
choice of root class, MCP tools and their documentation.

**Tests:**
- Undo and redo of each command; edits inside a preview are refused by every
  guard, including MCP.
- Play, load, unload, Stop gives back the edited scene unchanged.
- Saving with previews shown writes no preview content.

## Step 10 — Networking

**Goal:** All peers play in the same streamed world.

**Deliverables:** section 7.3: attach and detach messages, readiness and
held-back state, late join, streaming by the host, local overlays;
`spec/39_networking/DESIGN.md` section 10.4 and `docs/networking.md` updated;
protocol version raised.

**Tests:**
- The Network group of section 10.
- A slow peer gets no state for a chunk before attaching it, then a complete
  one.
- A chunk detached while a peer still loads it leaves nothing behind.

## Completion Criteria

- Both uses of section 1 run in the demo in game mode, editor play mode and
  the wasm build.
- With frames advanced during loads, no file read, decode or tree
  preparation happens on the render thread; the recorded benchmark shows what
  the attach frame costs.
- The removal tests pass under AddressSanitizer, and the loader tests under
  ThreadSanitizer.
- `DESIGN.md`, the specs of changed subsystems, `spec/INDEX.md`, `README.md`
  and `docs/` describe what was built.
