# Memory management analysis

Where genie's memory goes, who frees it and when, the leaks this review found
and what was changed. It started from one observation: in the Prefabs demo with
2,000 coins, **Other** in the Performance panel's memory bar grows for as long
as the scene runs.

**Status: implemented**; section 6 lists what was left as it is.

## 1. Summary

Three different things made memory grow:

1. **Script garbage collected minutes late** (MEM-1). This is the growth seen
   with a constant number of coins. Every frame of an ordinary script leaves a
   few KB of dead objects, and PocketPy only collected after up to 160,000 new
   ones. It did collect in the end, so it was a large sawtooth and not a leak;
   but it peaked far above what the scene needs, and most of it was
   native memory shown as **Other**.
2. **A real leak per spawned object** (MEM-2): the lookup index of a layer's
   object collection kept an entry for every object that was ever in it.
3. **State kept about things that no longer exist** (MEM-3 to MEM-6): UI state
   per scene and object, events on a channel nobody dispatched, the widgets of
   closed editor dialogs, labels of destroyed textures.

The rest of a coin's memory is its own: about 12 KB of heap (section 5), given
back when it is destroyed.

## 2. How memory is owned

| Memory | Owner | Freed |
|---|---|---|
| Scene graph (scenes, layers, objects, components) | `shared_ptr` tree from `scene_manager`; parents, layers and scenes are raw back-pointers, so there are no cycles | With the last reference: `unload()`, `destroy()`. Undo history and an editor selection hold references by design |
| Per-scene state of the managers (physics, navigation, animation, particles, video, audio, scripts) | The manager, by scene or object | `context::begin_scene_frame()` when the active scene changes; per object when it is gone |
| Game UI state | `ui_manager`, by `scene::serial()` and object | Now per frame for scenes that are not loaded, per layout for objects that are gone (MEM-3) |
| Script objects | PocketPy's garbage collector, one heap per VM, capped by `scripting.heap_mb` | Collections (MEM-1). A `genie.Ref` holds an id, not the object: scripts never keep destroyed objects alive |
| Assets | `asset_manager`, by path | Kept until their package is released (spec/36); idle GPU textures go after 10 s |
| GPU resources | The renderer | With their owner, or when unused for a number of frames |
| Events | `event_manager`'s queue | When dispatched; bounded since MEM-4 |
| Editor widgets | `context::objects` **and** `ui_objects`: both must be cleared | `remove_objects_at()` clears the second only; whoever registered ids erases them from the first (MEM-5) |

Caches that grow with use have a bound: script name registry (100,000 names),
sketch overlay (6,000 entries), picking masks (byte budget), performance
monitor names (1,024), log (5,000 entries).

## 3. Findings and changes

### 3.1 MEM-2: an index entry per object ever spawned

`bison::dynamic` keeps a hash index from key to field, and `erase()` kept the
key's slot in it. Spawned objects are
stored under `<name>#<id>`, a key that is never used again, so the index of a
layer's `"objects"` (or a parent's `"children"`) doubled again and again.

Fixed in bison: `field_index::forget()` frees the slot, moving back the entries
that were probed past it. This also covers collections with numeric keys, such
as the Log panel's rows, which kept 16 to 32 bytes per line ever logged.

### 3.2 MEM-1: script garbage

`script_runtime::late_tick()` ends with
`script_vm::step_garbage_collection()`: it collects when the heap has grown
by half of what survived the last collection, at least 1 MB. The cost follows
the garbage, not the frame rate. One frame finds the garbage and the following
ones free it, about 0.5 ms each, so that a collection does not stall a frame
(`spec/23_scripting/DESIGN.md` section 5.5).

A `genie.Ref` also stopped allocating an empty native object that it never
used.

### 3.3 MEM-3: UI state of unloaded scenes and destroyed objects

`ui_manager` keyed panel stacks, viewports, clips, bindings and layout offsets
by scene and object address and never erased them. Besides the leak, a new
scene at a reused address inherited the old one's panels.
State is now keyed by `scene::serial()` (never reused),
`context::begin_scene_frame()` drops what belongs to unloaded scenes, and
`sync_panels()` drops what belongs to destroyed objects. A scene unloaded with
a `"pause_game"` panel open also no longer leaves the game paused.

### 3.4 MEM-4: events nobody dispatches

`language_changed` had subscribers but no dispatch point: each event stayed
queued for the whole session, and `on_language_changed` never ran in the
game. Without a script VM, `ui_*` and `pointer_*` events piled up too. The
script tick now drains all of them, VM or not, and `event_manager` keeps at
most 65,536 pending events and logs which channel is stuck.

### 3.5 MEM-5: closed editor dialogs

Open Scene, Save Scene As and the unsaved-changes prompt left their widgets in
`context::objects`. They are erased on close.

### 3.6 MEM-6: labels of destroyed textures

`memory_monitor::label()` had no counterpart. Destroying a dynamic texture now
calls `forget()`; before, a reused handle could also show the old name.

### 3.7 The Scripts category

It showed the Python heap without the allocator's block headers. It now counts
those, and lists what the engine keeps for each script's instances (records
and the state published to the Inspector) and the runtime's object index
(`script_runtime::memory_usage()`). References (`genie.Ref`) no longer own
native memory (3.2). Spawned objects stay in **Other**: they belong to the scene.

## 4. Results

The Prefabs demo for 80 s (RelWithDebInfo, Linux, software rendering, frame
rate uncapped, Performance overlay open). Heap in use, sampled every 5 s after
the scene had loaded, and anonymous resident memory:

| Case | Heap before | Heap after | Resident before | Resident after |
|---|---|---|---|---|
| 2,000 idle coins, `sdl3_gpu` | 91 to 112 MB | 91 to 96 MB | 122 MB, growing to 145 MB | 126 MB from 10 s on |
| 200 coins, 10 replaced per tick, `sdl3_gl` | 124 to 150 MB | 118 to 122 MB | 155 MB, growing to 184 MB | 155 MB throughout |

Before the bison fix, the lookup index of the layer's objects had grown to
some 400 KB after 12,000 spawns.

Longest time one frame spent on script garbage in 30 s (RelWithDebInfo, 4
cores, `sdl3_gl`), collecting at once and spread over frames:

| Case | Python heap | At once | Spread |
|---|---|---|---|
| 2,000 idle coins | 3 MB | 0.8 ms | 0.5 ms |
| 200 coins, 10 replaced per tick | 3 MB | 1.2 ms | 0.5 ms |
| The same with 200,000 tuples kept by the script | 20 to 29 MB | 6.5 ms | 2.0 ms (the search) |

## 5. What a live object costs

2,000 coins (a sprite, an animated sprite, a pose and the prefab link) take
about 25 MB of heap, 12 KB each, in some 200 allocations. Nearly half is
the nodes of `bison::dynamic`'s field maps, a quarter its lookup indexes.
This is the price of reflected fields, not a leak, but it is the first
place to look if scenes with many thousands of objects need less memory:
fields that equal the class default could stay on the prototype instead of
being copied into every instance.

## 6. Left open

- **wish:** `form::remove_objects_at()` does not erase from `context::objects`
  (section 2), so every form has to. Its static caches of table and text
  editor state are keyed by widget id and never shrink; genie uses few ids.
- `quad_tree` keeps empty nodes: bounded by the area objects have visited.
- `asset_manager` never evicts a loaded asset of a mounted package.

## 7. How to check for leaks

- `heaptrack` on a run that is **killed** rather than closed reports what is
  live at that moment as "leaked". Two such runs of different length,
  compared with `heaptrack_print -f long -d short`, show what grows. It does
  not work with `sdl3_gpu` on lavapipe (it crashes); print `mallinfo2()` from a
  preloaded library there.
- Profilers slow scripts down: raise `scripting.callback_ms` and
  `scripting.frame_ms` in the project settings, or the watchdog stops them.
- Resident memory alone misleads: the allocator keeps freed pages.
- Tests: `ComponentCacheTest.AddingAndRemovingEntriesKeepsNoMemory`,
  `ScriptManagerTest.GarbageOfTicksIsCollected`,
  `UiPanelsTest.DestroyedObjectsLeaveNoState` and
  `UnloadedSceneReleasesItsStateAndItsPause`,
  `EventManagerTest.UndispatchedEventsAreBounded`,
  `EditorShellTest.ClosedDialogsReleaseTheirWidgets`.
