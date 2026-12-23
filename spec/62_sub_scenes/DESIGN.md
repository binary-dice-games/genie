# 62_sub_scenes — loading shared layers and world chunks into a running scene

Status: planned, not started. Steps in [PLAN.md](PLAN.md).

Builds on [01_core_architecture](../01_core_architecture/DESIGN.md),
[04_scene_graph](../04_scene_graph/DESIGN.md),
[05_server](../05_server/DESIGN.md),
[35_async_loading](../35_async_loading/DESIGN.md) (loader jobs, the one
active scene), [36_asset_packages](../36_asset_packages/DESIGN.md),
[43_persistence](../43_persistence/DESIGN.md) (stash, frame order),
[56_scene_grid](../56_scene_grid/DESIGN.md) and
[59_main_loop_performance](../59_main_loop_performance/DESIGN.md).

## 1. Purpose and scope

Load a scene file *into* the active scene while it runs, and take it out
again, without stopping frames. Two uses drive the design:

1. **Shared overlays.** The in-game menu, HUD or inventory is one file used
   by every level.
2. **Large worlds.** The world is cut into chunks that come and go as the
   player moves.

In scope: the graft and its reverse, asynchronous loading, root classes with
their own behaviour, references saved in the host scene, distance streaming,
saves, networking, packages, editor and MCP support.

Out of scope:

- several active scenes or physics worlds simulated side by side (section 9);
- sub-scenes inside sub-scenes: references found in a sub-scene are ignored
  with a warning;
- moving the world origin. Coordinates stay float world units;
- rotating or scaling a whole sub-scene; it can only be translated;
- live links with per-instance overrides. That is what prefabs are for
  ([24_prefabs](../24_prefabs/DESIGN.md)); a sub-scene is a file loaded as is.

Owns `src/sub_scene/` (new). Changes `src/scene`, `src/loading`,
`src/server`, `src/baked`, the managers listed in section 5, `src/scripting`,
`src/persistence`, `src/net`, `src/packaging`, `src/extensions`,
`src/editor`, `src/mcp`, `projects/demo`.

## 2. Design goals

1. **No stalled frame.** File reads, decoding and tree preparation run on
   workers. Render-thread work is budgeted, apart from one short graft step
   that is proportional to the number of objects.
2. **Fully active.** Attached content is simulated, drawn, lit, navigated,
   scripted and found like the host's own. A chunk's tree sorts against the
   player, and its walls stop the player.
3. **One of each manager, one active scene.** No manager learns about
   several scenes.
4. **Atomic.** A sub-scene is never drawn, simulated or saved half attached.
5. **Clean removal.** After a detach nothing refers to the content: no body,
   sound, script, index entry or raw pointer.
6. **Same result everywhere.** Object ids do not depend on load order, so
   saves and network peers agree.

## 3. What exists and what is missing

| Existing piece | Reused for | Gap |
|---|---|---|
| `scene_loader` jobs, budgeted uploads | reading, decoding, `failed_assets` | jobs only publish whole scenes; the queue has no priorities |
| `scene_load_request::produce`/`commit` (43) | running custom work on the worker and render thread | none; sub-scene jobs use them |
| Managers walk `scene::for_each_component()` and key state by object id | attached objects are picked up on the next tick | ids clash when one file is loaded twice |
| `save_hooks::release_objects` | dropping runtime state of a list of objects | private to saves; skips UI, vision and navigation |
| `layer::add_object()`/`remove_subtree()` | adding and removing objects | removal costs O(index) per component; no way to remove a layer |
| Several loaded scenes | nothing | dormant scenes are not simulated, and only one is drawn |

Hence `load_async` cannot do this alone: a second loaded scene is dormant by
design. The missing part is putting loaded content into the active scene.

## 4. Key abstractions

| Type | Where | Role |
|---|---|---|
| host | - | the `scene` that content is attached to |
| `sub_scene` | `src/sub_scene/sub_scene.*`, `"SubScene"`, parent `"Scene"` | root class of a sub-scene file |
| `overlay_scene` | same, `"OverlayScene"` | menu, HUD, inventory: own layers on top |
| `world_chunk` | same, `"WorldChunk"` | part of a world: merges into the host's layers |
| `SubSceneRef` | `src/sub_scene/sub_scene_ref.*` | reference saved in the host's `"sub_scenes"` |
| instance | internal to the manager | one loaded sub-scene: name, state, tree, packages |
| `sub_scene_manager` | `src/sub_scene/sub_scene_manager.*`, `"__GenieSubSceneManager"` | per session: instances, requests, graft, detach |
| `sub_scene_streamer` | `src/sub_scene/sub_scene_streamer.*`, C++ only | turns distances into load and unload requests |

### 4.1 The graft

Attaching moves the sub-scene's content into the host `scene` object. From
then on there is one scene: one set of physics worlds, one navigation grid,
one component walk, one draw order. This is what makes the singleton managers
work unchanged.

Each layer of the sub-scene is placed in one of two ways:

- **Own layer.** The layer moves into the host's `"layers"` under the key
  `<instance>/<layer>`. It keeps its settings and contents.
- **Merged.** The layer's root objects move into the host layer with the same
  name, under keys `<instance>/<object>`. The host layer's settings win.

Merging is required for world chunks. Sorting happens within one layer
([27](../27_sprite_sorting/DESIGN.md)), so a tree in a layer of its own would
be drawn entirely in front of or behind the player.

A merged layer the host lacks is created in the host from the sub-scene's
layer settings, without objects. It is runtime content: it stays until the
host is released and is never saved.

### 4.2 Membership

Every own layer, and every merged root object, carries the key field
`"sub_scene"` (hidden, read-only): the instance it belongs to, 0 for the
host. It is a field rather than a C++ member so that clones keep it, which
play mode and saves rely on. An object's instance is that of its root
ancestor, or else that of its layer. It follows the tree:

- a child added under a chunk's object belongs to the chunk;
- an object moved under a host object belongs to the host and survives the
  chunk;
- a script that spawns without `parent` or `layer` gets the host's first
  layer, as today. A layer name is looked up in the caller's own instance
  first, then in the host;
- `adopt(object, instance)` moves a root object between owners, e.g. an enemy
  that followed the player out of its chunk. Adoption is remembered only
  with `keep_state`; otherwise the chunk's file brings a second enemy back.

### 4.3 Object ids

Ids are written in the file, so loading a file twice, or sharing one between
hosts, would repeat them. Every id becomes
`mix(instance name, id in the file)`, and `ObjectRef` fields inside the
sub-scene are remapped with it. The result is always derived, never "only on
a clash": otherwise it would depend on what was loaded first.

If a derived id is already used in the host (32-bit ids can collide), that
object gets a fresh id and a warning is logged. Such an object is not matched
by saves or network peers.

A reference cannot cross files. Scripts look the object up by name or tag.

### 4.4 Root classes

The file's root class decides how it joins a host. The base class provides
hooks; `sub_scene_manager` performs the graft itself, so a subclass cannot
break its invariants.

```cpp
class sub_scene : public scene {
 public:
  struct placement { bool merge; std::string host_layer; int32_t order; };
  virtual void prepare(const host_info& host);      // worker, private tree
  virtual placement place(const layer& lyr) const;  // worker
  virtual void on_attached(context&, scene& host);  // render thread
  virtual void on_detaching(context&, scene& host); // render thread
};
```

`host_info` is a copy of what a worker may know about the host: cell size,
physics plane and layer names. `prepare()` and `place()` never see the live
host.

| Field | Class | Default | Meaning |
|---|---|---|---|
| `standalone_layers` | `SubScene` | empty | names of layers that are not attached: camera, lights and floor used to test the file on its own |
| `keep_state` | `SubScene` | false (`WorldChunk`: true) | section 7.1 |
| `order_offset` | `SubScene` | 0 (`OverlayScene`: 1000) | added to the `"order"` of own layers |
| `replicated` | `SubScene` | false (`WorldChunk`: true) | section 7.3 |

| Class | Placement | Checks |
|---|---|---|
| `SubScene` | own layers | - |
| `OverlayScene` | own layers | warns about layers that are not screen space |
| `WorldChunk` | merged by layer name; screen-space layers stay own | warns about cameras outside `standalone_layers` |

A file whose root is a plain `Scene` can be loaded too and behaves as a
`SubScene`. A `SubScene` file opened normally is an ordinary scene, so a menu
or chunk can be edited and played alone. Extensions register more classes
with `register_scene_class()` (section 6.4).

The scene document gains an optional root `"class"` (default `"Scene"`),
which needs a new version of the document and of the baked format. An
unknown class loads as `Scene` with a warning, as layers do.

### 4.5 References in the host

A host lists its sub-scenes in `"sub_scenes"`, a named collection of
`SubSceneRef`; the key is the instance name.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `path` | string | empty | the `.scene` file |
| `load` | key | `Auto` | `Auto`: with the host. `Region`: by distance. `Manual`: on request |
| `attach` | bool | true | attach when loaded; false keeps it ready but dormant |
| `position` | float[3] | 0, 0, 0 | translation, a whole number of cells per axis |
| `region` | float[4] | 0, 0, 0, 0 | `Region`: min and max in the physics plane, host coordinates |
| `priority` | int32 | 0 | larger loads first |

`Auto` sub-scenes are read by the host's own load job, so a loading screen
covers them and the host never appears without its HUD. A synchronous
`load()` reads them synchronously. If one fails, the host still loads and the
failure is reported.

### 4.6 Instances and hosts

An instance belongs to one host `scene` object and lives as long as it. When
the host becomes dormant its content stays attached and is released and
rebuilt with it (35 section 4). Each level therefore has its own copy of the
menu. The parsed assets are shared through the caches, so the extra cost is
one small tree. Data that must outlive a level, such as inventory contents,
belongs in the global tree (43 section 3.1); the menu shows it.

## 5. Data flow

### 5.1 States

```
queued -> loading -> ready <-> attached
             |         |          |
             v         +--> unloaded (instance removed)
           failed
```

`ready` means in memory and not in the host. A pause menu can wait there and
be attached in one frame. `attach`, `detach` and `unload` requests are
queued and applied at the next frame boundary, so a script may unload its own
sub-scene. A request that overtakes another wins: unloading a loading
instance cancels its job.

### 5.2 Frame order

`sub_scene_manager::pump()` is the only place that changes a host:

```
scene_loader.pump()       # finished jobs mark instances ready
save_manager.pump()       # a save sees the previous frame's end
sub_scene_manager.pump()  # streamer, detach, attach, warm-up, disposal
begin_scene_frame()       # switch, release (35 section 4)
input / scripts / ... / physics / ...
```

It runs while paused as well. In editor edit mode it only handles previews
(section 7.4).

### 5.3 Loading

A sub-scene load is a `scene_loader` job, so decoding, budgeted uploads,
packages and cancellation are shared.

Worker, on the private tree:

1. read and deserialize the file, or take the kept state (section 7.1),
   whose position and ids are already final, so steps 3 and 4 only place it;
2. compare `"cell_size"` and `"physics_plane"` with the host. A difference
   fails the load: slices, tile cells and gravity would not match;
3. drop `standalone_layers`, apply `position` to every root's pose (adding a
   `PoseComponent` where it is missing) except in screen-space layers;
4. derive ids, call `prepare()` and `place()`, set `"sub_scene"`;
5. link parents and build the component index of own layers;
6. collect and load assets, as for a scene.

Render thread, before attaching and within `loading.budget_ms`: texture
uploads, prefab sync, then **warm-up**. In warm-up, managers build expensive
state for content that is not attached yet:

```cpp
struct sub_scene_warmup {
  virtual ~sub_scene_warmup() = default;
  /// Works until @p deadline. True when done.
  virtual bool warm_up(scene& host, sub_scene& content, deadline) = 0;
  virtual void discard(sub_scene& content) = 0; // unloaded before attaching
};
```

Physics is the one that needs it: it builds bodies and tilemap shapes
disabled, and the attach enables them. Warm-up is skipped if the host is not
the scene being ticked, since runtime state of another scene may use the same
ids.

`scene_loader` jobs get a priority: whole scenes and restores first, then
sub-scenes by `priority` and distance. A running job is not interrupted
unless its host is replaced. Sub-scene jobs do not send `scene_load_*`
events, do not call `on_load_*` and do not drive the `loading:progress`
binding, so a chunk never moves a loading bar.

### 5.4 Attach (one frame)

1. Move own layers in and merge roots, with precise index updates only.
2. Add ids to the host's `find_object()` index.
3. Enable warmed-up state, call `on_attached`, send events.

The managers' next tick then finds the objects, and scripts run `on_awake`
and `on_start` as for a spawn. The longest frame is therefore steps 1-3, the
managers' first tick and the scripts' own start code. Splitting a chunk's
attach over frames was rejected (section 9); authors keep it short by making
chunks smaller.

### 5.5 Detach (one frame) and disposal

1. Call `on_detaching`, send the event.
2. If the host is the ticked scene, `context::release_objects(ids)`: scripts
   first (`on_disable`, `on_destroy` with the objects still in place), then
   the managers.
3. Remove layers and roots from the host, its indexes and `find_object()`.
4. Clear the parent and owning-layer pointers of every object. A script or
   RMI client may still hold one, and `pose_component` would otherwise write
   through a pointer to a destroyed layer.
5. Unloading: release packages and queue the tree for disposal. Trees are
   destroyed root by root within the budget, not before the next pump.

`context::release_objects()` is today's save hook, moved to the context and
used by both, extended with UI, vision and the network manager.

### 5.6 The managers

| Manager | With attached content | Change needed |
|---|---|---|
| physics | bodies join the host's worlds by slice, so contacts across the seam work | warm-up; bodies released on detach, sleeping neighbours woken |
| navigation | one grid per host, baked explicitly | section 5.7 |
| scripts | run in the host; `self.scene` is the host | `self.sub_scene`, callbacks; faster `release_objects` |
| rendering | own layers sort by `"order"`; merged objects sort in the host layer | none |
| camera | the enabled camera with the highest priority wins, wherever it came from | none; `standalone_layers` keeps test cameras out |
| audio | the first listener found wins; sources stop on detach | none |
| lights | light every layer, ambient lights add up | none; test lights go in `standalone_layers` |
| UI | one focus and one panel stack per canvas; a panel's `pause_game` pauses the game | forget panels on detach: `scene_panels::seen` never drops an id, so a menu attached again would not open, and `scene_panels::objects` holds raw pointers |
| animation, particles, video | keyed by id | none |
| property animation | finds targets by name below its object | none |
| vision | occluders and viewers are found by component | forget tracked objects on detach |
| input, music, settings | session-wide | none |
| extensions | - | attach and detach hooks |

Two index problems must be fixed first, because they matter once content
leaves often:

- `scene::component_generation()` mixes layer addresses and per-layer
  counters. A detach and an attach in one frame can reuse an address with the
  same counter, and physics would keep dangling pointers. The scene gets its
  own counter, raised whenever a layer is added or removed.
- `layer::remove_subtree()` scans the whole index for every component.
  Removing a chunk needs one pass for the whole set
  (`layer::remove_subtrees()`).

### 5.7 Navigation

If the host has a baked grid and the attached or detached content holds
static bodies, terrain or colliding tilemaps, the grid is stale. The manager
then requests one `nav_manager::bake_async()` when no attach or detach is
pending. Until it arrives, paths use the old grid; `"nav_baked"` tells agents
to plan again. An overlay does not cause a bake.

A full bake reads all static geometry on the render thread, so large streamed
worlds need `nav_manager::update_region(scene&, rect)`: it gathers and
rasterizes only the cells below the chunk, on the worker, and leaves the rest
of the grid (which already shares unchanged cells between snapshots, 59) as
it is.

### 5.8 Streaming

For `Region` references of the active host, once per frame:

- distance is measured from each `StreamingFocusComponent`'s object to the
  region; without such a component, from the active camera;
- nearer than `"stream_load_distance"`: load and attach;
- farther than `"stream_unload_distance"` from every focus: unload;
- nearer regions load first; a job for a region that fell out of range is
  cancelled.

Both distances are host scene fields (640 and 960 world units). The unload
distance is never less than the load distance plus one cell, so walking along
an edge does not load and unload repeatedly.

A player can outrun loading. `is_ready_at(point)` tells whether every region
over a point is attached, so a game can hold a teleport or slow a vehicle.
The engine never blocks for it. The first regions around the focus at the
time the host loads are part of the host's job, like `Auto`.

### 5.9 Asset memory

`asset_manager` and the renderer's texture cache never evict, so a streamed
world would grow without limit. Each loaded scene and instance keeps the
dependency list its job found. When an instance is unloaded, assets that no
other loaded scene or instance lists are released after
`streaming.asset_grace_seconds` (default 30, so turning back is cheap), using
`asset_manager::unload()` and a new renderer call that drops a texture. An
asset still used by an object that did not declare it is loaded again on
demand: slower, never wrong. Assets that only scripts load are never
released.

## 6. Public API contract

### 6.1 `sub_scene_manager` methods

The host is the active scene unless `host` (scene name) is given.

| Method | Parameters | Result and failure |
|---|---|---|
| `load` | `path`; optional `name` (default: the file name), `position`, `attach` (default true), `priority`, `host` | `name`. Throws on a bad path, name or position, or if `name` exists with another path. For an existing instance of the same path it is a no-op, apart from attaching it when `attach` is set |
| `load_ref` | `name` | loads a reference of the host; throws if there is none |
| `attach`, `detach` | `name` | throws on an unknown name; no-op when already so. While loading, sets what happens when it is ready |
| `unload` | `name` | no-op on an unknown name; cancels a load |
| `status` | `name` | `state`, `path`, `progress`, `error`, `failed_assets` |
| `list` | | the instances of the host with their states |
| `instance_of` | `object` | instance name, empty for the host |
| `adopt` | `object`, `name` (empty: the host) | throws unless the object is a root of a merged layer |
| `is_ready_at` | `point` | bool |

Instance names match `[A-Za-z0-9_-]{1,64}` and are unique per host.

### 6.2 Events

`source_id` is the instance name key; delivered on the render thread. All
carry `name`, `path`, `host`.

| Channel | Sent |
|---|---|
| `sub_scene_ready` | loaded, not attached yet (`failed_assets`) |
| `sub_scene_attached` | after the graft, before the next tick |
| `sub_scene_detaching` | before scripts are released |
| `sub_scene_unloaded` | the instance is gone |
| `sub_scene_failed` | `error` |

### 6.3 Scripts

```python
genie.sub_scenes.load('ui/inventory.scene', attach=False)  # -> 'inventory'
genie.sub_scenes.attach('inventory')
genie.sub_scenes.detach('inventory')
genie.sub_scenes.unload('inventory')
genie.sub_scenes.status('inventory'), genie.sub_scenes.list()
genie.sub_scenes.adopt(enemy, '')
genie.sub_scenes.is_ready_at(position)
```

`Behaviour` gains `self.sub_scene` (name, or `''`) and the callbacks
`on_sub_scene_attached(info)`, `on_sub_scene_detaching(info)` and
`on_sub_scene_failed(info)`, delivered to the scripts of the active scene and
the global tree. `genie.scene.find` and the other lookups see attached
content like any other. Attaching starts scripts afresh: Python attributes do
not survive a detach, `genie.Saved` variables and fields do.

### 6.4 Extensions

`register_scene_class(proto, factory)` next to `register_component_class()`,
and the hooks `on_sub_scene_attached(context&, scene& host, name)` and
`on_sub_scene_detaching(...)`.

### 6.5 Configuration

| Key | Default | Meaning |
|---|---|---|
| `streaming.asset_grace_seconds` | 30 | section 5.9; negative: never release |

Budgets and worker counts are those of `loading.*`.

## 7. Other systems

### 7.1 Persistence

**Kept state.** Unloading a chunk with `keep_state` moves its detached tree
into the global tree's `"__stash"` layer instead of destroying it, under a
key made from the host's path and the instance name. The next load takes it
from there in place of the file. Defeated enemies stay defeated, and because
the stash is part of the global tree, file saves carry it. Only fields
survive, as for any save (43 section 10).

**Writing a scene.** `scene::save()` writes the host's own content and its
references. Layers and roots with a nonzero `"sub_scene"` are skipped, as are
layers created by a merge.

**Whole-scene saves** (`scene=True`) store the host without attached content
plus one `SubScene` entry per instance (path, position, state, tree). A
restore attaches those trees instead of reading the files.

**Subtree saves** of an object in a sub-scene also record the instance name,
path and position. A restore loads the instance first if it is missing, as
part of the same job. A chunk that is saved while `ready` or `attached` is
saved as it is; `keep_state` instances not loaded are already in the stash.

### 7.2 Packages

An instance holds its own packages (`acquire_scene` with its own holder), so
a host does not have to link a sub-scene's packages, and a chunk may be
downloaded on demand. The builder already checks every `.scene` file against
its own links. It additionally adds the packages of `Auto` references to the
host's catalog entry, so they are downloaded before the host is read.

### 7.3 Networking

Spec 39 section 10.4 leaves additive scenes local. With this project:

- `replicated` false (menus, HUD): each peer loads what it wants. A
  `NetworkComponent` inside is ignored with a warning; today it would be
  replicated as a spawn, or removed on a client.
- `replicated` true: only the host decides. `load`, `attach`, `detach` and
  `unload` throw on other peers. The host sends `sub_scene_attach` and
  `sub_scene_detach` messages; peers load the file themselves and report when
  they are ready.
- Objects count as scene-file objects (origin 0). Derived ids are the same on
  every peer, so no new identity scheme is needed. State for an instance a
  peer has not attached yet is held back for that peer, and a snapshot of the
  instance follows once it is, as for a late join.
- Objects in the kept state are sent like late-join differences.
- Streaming runs on the host, with the focus objects of all players. All
  peers hold the same chunks; per-peer interest is later work.
- The content hash already covers every `.scene` file.

### 7.4 Editor and MCP

- The Hierarchy shows the references of the scene below its layers, with load
  mode and state. Adding (also by dragging a `.scene` from Assets), removing
  and editing one are undoable commands on the scene.
- In edit mode references can be **previewed**: the content is attached and
  drawn, but locked. Every edit guard that checks a locked layer also checks
  `"sub_scene"`. "Open" switches to the file itself. Previews load
  synchronously, as opening a scene does.
- Region gizmos show and edit `region` in the Scene view; "Fit to content"
  sets it from the file's bounds.
- Play saves its snapshot without attached content, drops previews and
  attaches `Auto` references before the first frame. Stop discards every
  instance with the play-time scene and restores previews.
- MCP: tools to list, add, edit and remove references and to load, attach and
  unload; object queries report the instance, and edits inside one are
  refused with the file to edit instead.
- Performance panel: counters for attached instances, pending jobs, and the
  attach and detach time.

## 8. Constraints and invariants

- A host changes only inside `sub_scene_manager::pump()`, on the render
  thread, with the session write lock held.
- Workers see a private tree and copies of host values. They hold no session
  lock and no strong reference to a manager (35 section 8).
- An instance's content is wholly in the host or wholly outside it.
- `release_objects()` is called only for the ticked scene: a dormant host's
  instance may use the same ids as the active one's.
- Replacing or unloading a host cancels its jobs and discards its instances.
- The global scene, thumbnails and prefab edit scenes cannot be hosts.
- Runtime content is never written to a source or baked file.
- Errors: `std::runtime_error` for bad calls; worker failures become
  `failed`, with the host untouched.
- wasm: the same worker pool; no extra threads.

## 9. Design decisions

- **Graft into one scene, not several active scenes.** Ticking several scenes
  was rejected. Physics would have separate worlds, so a chunk's floor could
  not carry a player from another scene; sorting, light, navigation,
  `find_object`, saves, replication and the editor all assume one scene. 35
  section 7 already made this choice.
- **Not one persistent extra scene for menus.** Drawing and ticking a second
  "UI scene" on top would serve overlays only, and still need every manager
  to handle two scenes.
- **Not prefabs.** An instance has one root object in one layer, is expanded
  on the calling thread, and its nodes are saved in the scene.
- **Two placements.** Own layers alone break sorting between chunks and
  characters; merging alone would lose an overlay's layer settings.
- **Root classes choose, the manager grafts.** A subclass that did the graft
  itself could leave stale pointers. Hooks cover what differs.
- **Derived ids always**, not on a clash (section 4.3).
- **One copy per host, not one shared instance** moved between levels. Moving
  it would have to pass through loading screens and dormant scenes, and its
  scripts would restart anyway because a switch releases all runtime state.
- **Attach in one frame.** Attaching over several frames would show half a
  chunk, start scripts before their neighbours exist and let bodies fall
  through a floor that has not arrived. Moving the expensive parts before the
  attach reaches the same goal.
- **`keep_state` keeps the detached tree.** It is already private, so moving
  it costs nothing; writing differences against the file would need a second
  save format.

## 10. Testing

- Graft: own and merged layers; the same file twice; ids equal whatever the
  load order; `ObjectRef`s remapped; missing host layer; `position` on
  tilemaps, screen-space layers and objects without a pose; mismatched cell
  size and plane rejected.
- Active: a host body rests on a chunk's floor and collides across the seam;
  a chunk's sprite sorts against a host sprite; scripts start once.
- Removal: no live body, trigger, script, sound, emitter, video, panel or
  index entry left; a held object can be moved after its layer is gone;
  detach and attach in one frame; a menu attached twice opens twice. Run
  under AddressSanitizer.
- Async: frames advance while a fake read is blocked; cancel in each state; a
  scene load overtakes queued chunks; no `scene_load_*` event or progress
  from a chunk; unload requested by the sub-scene's own script.
- Switching: a dormant host keeps its content and rebuilds it on return; two
  hosts with the same menu do not release each other's state.
- Streaming: order by distance, hysteresis, several foci, cancel when out of
  range, first regions loaded with the host.
- Persistence: host file without attached content; kept state across
  unload, and through a file save; whole-scene and subtree restore.
- Network (loopback): peers attach the same instance with equal ids; late
  join; a client's `load` throws; a local menu is not replicated.
- Assets: an unshared texture is released, a shared one is not.
- Editor: undo of reference edits; play and stop; edits refused in previews.
- Demo screenshots on both backends: a menu over a level, and a world before
  and after crossing a chunk border.

No test asserts on wall-clock time; a benchmark reports attach and detach
time for a reference chunk (PLAN step 1).

## 11. Integration boundaries

- No wish or bison change is expected.
- 35: job priorities, sub-scenes read by a scene's job. Its "sectors" are the
  `WorldChunk`s here.
- 43: `release_objects` moves to the context; entry kind `SubScene`.
- 39: two messages and the hold-back rule; section 10.4 changes.
- 40: scene document and baked scene version 2; projects need a rebake.
- 48: `RoomComponent` and `PortalComponent` can use chunks for rooms; not
  required by either project.
