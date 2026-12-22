# 59_main_loop_performance — scene, physics and navigation at scale

Status: done. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md)
(component index, hot field pointer cache, the named-collection pitfall),
[../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) ("Quad-tree culling"),
[../11_physics/DESIGN.md](../11_physics/DESIGN.md),
[../17_navigation/DESIGN.md](../17_navigation/DESIGN.md),
[../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md) (levels,
ramps, a physics world per level) and
[../38_performance_panel/DESIGN.md](../38_performance_panel/DESIGN.md)
(`GENIE_PERF_SCOPE`). Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Tile rendering now scales to large maps. The rest of the frame does not:
scenes with thousands of objects and tiles spend their time in the scene
graph, physics sync and pathfinding, mostly recomputing state that did not
change since the last frame. This project removes that work in the frame's
critical path:

- **Scene graph** (`src/scene`, `src/spatial`): spatial index, transforms,
  structural changes (spawn/destroy).
- **Physics** (`src/physics`): the scene/Box2D sync around each step,
  tilemap collision bookkeeping, Box2D threading.
- **Navigation** (`src/navigation`): A*, string pulling, unreachable goals,
  dynamic obstacles, a hierarchical (LOD) search, path reuse.

Out of scope: rendering (tile rendering was done separately), vision,
audio, scripting.

### Baseline (standalone benchmark, -O2)

| Case | Time |
|---|---|
| `quad_tree` with layer bounds, 20k 32-unit sprites in 8000², one screen query | 39 µs |
| same, tree bounds fitted to the content | 8 µs |
| `nav_grid::find_path` corner to corner, 256², 15% blocked | 41–68 ms, ~2/3 in `string_pull()` |
| same, 512² | 320–490 ms, ~330 ms in `string_pull()` |
| unreachable goal, 512² | 400–520 ms (floods the grid) |

### After the project (same benchmark, `genie_bench_spatial_nav`)

| Case | Time |
|---|---|
| `quad_tree` (loose), 20k sprites, one screen query | 3.9 µs |
| `nav_grid::find_path` corner to corner, 256², 15% blocked | 7.2 ms |
| same, 512² | 28 ms |
| same, 1024² (plain A*; HPA* on the worker: 8.2 ms warm) | 117 ms |
| unreachable goal, 512² | < 0.01 ms (region labels) |
| physics step, 3,000 bodies settling (`genie_bench_physics`) | 6–7 ms (was 10–12) |

## 2. Principles

1. **Validated memos before trusted caches.** A memo that checks its own
   inputs (a few floats, a revision number) is correct whatever write path
   changed the data. A cache invalidated by a signal (`mark_dirty()`) is only
   as correct as the weakest write path. Prefer the first; use the second only
   where every writer is known (section 3.3).
2. **Change counters as the common currency.** Generations and revisions
   (`layer::component_generation()`, `tilemap_component::revision()`,
   `nav_grid::version()`) let any consumer memoize "the set of X" or "the
   result for Y" and know in O(1) whether it is still valid.
3. **Same results.** Every step keeps observable behaviour unless section 7
   lists the change. Tests compare against the old algorithm where they can.

## 3. Scene graph

### 3.1 Change counters

`layer::component_generation()` (`uint64_t`) increments whenever the
component index changes: `invalidate_component_index()` and every
`remove_subtree()` that touched a built index. A consumer that keeps a list
built from `for_each_component()` stores the generations of the layers it
read (`scene::component_generation()` sums them with the layer count and
the layer-order cache) and rebuilds only when it differs.

`pose_component::set_z()` deliberately does not mark its owner dirty:
`transform2d` and the culling AABB are planar, and height never moves either.
A memo of anything derived from height (an object's level, section 4.1)
validates against the value itself.

### 3.2 Spatial index

`quad_tree` keeps its API. It becomes a true **loose** quadtree:

- A node's *loose bounds* are its bounds grown by half its size on each side
  (looseness 2). An entry descends into the child that holds its **centre**
  while the entry fits that child's loose bounds (its size is at most half
  the child's), so nothing straddling a split line is stuck at the root.
- `max_depth` defaults to 13, so the layer's ±1,000,000 root reaches about
  244-unit leaves; nodes are created on demand. Measured on the DESIGN 1
  benchmark: depth 11: 10.1 ms, 12: 4.9 ms, 13: 5.1 ms, 14: 5.4 ms,
  16: 16.8 ms per 1000 queries -- deeper trees walk near-empty nodes.
- `query()` tests loose bounds; `query()` gains an overload that appends to a
  caller-owned vector, so per-frame queries reuse their storage.

A uniform spatial hash was considered: it is faster for uniform sprite
sizes, but tilemap chunk entries are hundreds of cells wide and objects span
any scale; the loose tree handles both with one structure.

### 3.3 Transforms

`object::world_transform()`/`draw_transform()` walk to the root on every
call, each level doing a component hash lookup, a `dynamic_cast`, a
`dynamic_pointer_cast` of the parent userdata (atomic refcount) and the
sin/cos of `transform2d::from_trs()`.

- **Local memo (validated).** `pose_component::local_transform()` keeps
  the linear part of its last `from_trs()` with the rotation and scale it
  came from; sin/cos run only when one of them differs. Position goes
  straight into the translation. A vec2 field already holding floats is
  read in place: `vec2_field_view`'s coercion built a default vector, one
  heap allocation per level.
- **Pose and parent lookups (validated).** `object::pose()` looks up the
  `"PoseComponent"` entry and compares its pointer with the one last
  resolved; `object::linked_parent()` does the same with the userdata.
  Each memo *holds* the entry or userdata it cached, so a matching address
  can never belong to a different object that reused the memory. This
  catches every write (setters, raw writes into `"components"`, a new
  collection, relinking) with no signal, and replaces the two
  `dynamic_cast`s and the `dynamic_pointer_cast` per level, which were
  half the cost. A cast of the raw userdata without a copy would need a
  bison accessor: not worth the change once the cast is memoized.
  `bench_transforms` (10,000 objects in chains of four, world and draw
  transform each): 7.3 ms to 2.5 ms per frame, identical results.
- **World cache (signalled).** Deferred to a later step and behind a
  verification pass: every pose write must reach `mark_dirty()` first.

### 3.4 Structural changes

Spawning or destroying one object currently costs O(scene): the layer's
`"objects"` collection is copied (the named-collection pitfall), every root
object is re-linked with fresh userdata, the component index is rebuilt and
`scene::reindex_objects()` walks every layer.

- `set_collection_entry()` copies a collection only while it is not its
  own. A collection it creates carries a `collection_owner` userdata naming
  the owner, and that owner inserts into it in place afterwards. The
  pitfall is aliasing the prototype's default, which never carries the
  mark; a clone shares the mark (userdata is copied shallowly) but not the
  collection, and the mark names the original, so the clone copies once.
- `layer::add_object()` and `object::add_child()` link only the new
  subtree. A subtree never linked to a layer goes through
  `layer::attach_subtree()`, which appends its components to a built index
  and moves the component generation. A subtree that was linked before (a
  move, a re-add, a clone of a live object) still invalidates the index:
  some editor paths move an object without `remove_subtree()`, and
  appending would index it twice. A replaced entry is `remove_subtree()`d
  first. `link_objects()` stays the O(layer) relink for bulk loads.
- `scene::index_subtree()`/`unindex_subtree()` add and remove one
  subtree's ids (removal only while the id still names that object).
  Script spawn/destroy, prefab instantiation and network placement/removal
  call them instead of `reindex_objects()`; the editor keeps the full
  reindex.

## 4. Physics

### 4.1 Sync once per tick, write back what moved

`run_one_step()` runs up to `kMaxStepsPerTick` (5) times per frame, and each
run walks every rigidbody and trigger, rebuilds `current_objects` and the
seen-sets, recomputes each body's slice and resyncs its material. Scripts and
animation do not run between fixed steps.

- **Full sync once per tick** (`sync_bodies()`): create, evict, slice
  changes, materials, remote drive. Its result, a list of
  `{object*, component*, tracked_*}` entries, is kept with the scene's
  component generation.
- **Per step** (`sync_step()`): consume new velocity/impulse requests, resync
  triggers (their memo is already cheap), move bodies whose level changed
  (`follow_floors()` records them), and if the component generation changed
  (a trigger callback spawned or destroyed objects) run the full sync again.
- **Write-back from move events.** `sync_post_step()` iterates
  `b2World_GetBodyEvents()` instead of every body. Box2D reports every awake
  body each step and a body once more when it falls asleep, so awake bodies
  are written exactly as before and sleeping ones cost nothing: no pose
  write, no `mark_dirty()`, no quad-tree reinsert. To keep the old rule that
  a body's pose always follows its body, the full sync compares each
  sleeping body's pose with the value last written and rewrites it if a
  script moved it.

### 4.2 Tilemap collision bookkeeping

`sync_tilemaps()` rehashes every map's transform and walks every collision
chunk each tick; `tilemap_level_collision_chunks()` and
`tilemap_collision_chunks()` deduplicate with a linear search (O(C²)).

- Each `tracked_tilemap` keeps a **memo**: the map's `revision()`, the
  tileset pointer and revision, and the inputs of the config stamp. If all
  match, the map is skipped in O(1).
- The chunk helpers deduplicate with a hash set: O(C).

### 4.3 Box2D workers

Worlds are created with `workerCount` and an `enqueueTask`/`finishTask`
pair backed by `physics_task_pool` (`src/physics/physics_task_pool.hpp`),
one per `physics_manager`, shared by all its worlds (a scene has a world per
level or depth row, and they step one at a time). Box2D's own scheduler
would start a thread set per world. The thread that waits in `finish()`
runs queued tasks meanwhile. Box2D's solver lets the stepping thread race
for the orchestrator slot and lets late workers exit, so a pool with fewer
threads than tasks never deadlocks.

`"physics.workers"` (config) or `physics_manager::set_workers()` sets the
count, the stepping thread included; it is fixed once a scene has physics
state. **Default 1 (serial)**, and 0 picks min(hardware threads - 1, 4).
Measured with `genie_bench_physics` (a settling pile, 4-core container):

| Bodies | Box2D step, 1 worker | 4 workers | Whole `physics_manager` step |
|---|---|---|---|
| 3,000 | 1.4 ms | 1.5 ms | 6-7 ms with any count |
| 12,000 | 7.0 ms | 4.6 ms | ~50 ms |

At these sizes Box2D is a minority of the step, so workers help only very
large worlds, and their spinning solver threads compete with the renderer;
hence the serial default. Box2D v3 results do not depend on the worker
count: the poses are bit-identical (test `PhysicsWorkers`).

**The genie side of the step** was most of it. Measured and fixed while
doing this step (3,000 bodies, serial: 10-12 -> 6-7 ms):

- `resync_body()` applied seven material and damping setters per body per
  step; it now applies only those whose field changed (`tracked_body::
  material`). None of the setters wakes a body, so this changes nothing.
- `sync_pre_step()` rebuilt two hash sets of seen ids every frame; bodies
  and triggers are stamped with the sync pass instead.
- `pose_component::set_position()` allocated the default vector it passes
  to `field::as()` on every call. `write_back()` marked the owner dirty
  twice (position, then rotation) and looked the pose up with
  `dynamic_cast`. It now uses `set_position_rotation()` and
  `object::pose()`.
- `drive_remote_body()` read `"body_type"` through the field map; it now
  uses a cached accessor.

What remains per body per frame: the full `sync_pre_step()` walk (once per
tick, which is every frame at 60 Hz), `scene::slice_of()` and the
write-back of every awake body.

## 5. Navigation

### 5.1 Grid storage and search state

`nav_grid` keeps its public API; storage changes from a hash map of cells
to **chunks** of 32×32 cells per level (`nav_cell_store`: a hash map of
chunks, each holding `nav_cell[1024]` and a presence bit per cell). A
lookup hashes the chunk, not the cell, and `find()` remembers per thread
the last chunk it found: one search step's neighbour lookups share a
chunk, so most skip the hash. That memo is keyed by a stamp unique across
stores and renewed whenever a store's chunk set changes (a chunk created or
dropped, a clear, a copy or move), so it can never name a chunk the store
does not hold. Wall edges stay in their hash sets: they are few, and
their lookups are about 4% of a search's cost on grids with walls, so
packing them into the chunks is left until a profile says otherwise.

A* keeps `g`, the parent and `closed` in a chunked `search_state` whose
nodes carry the stamp of the search that last wrote them, so starting a
search clears nothing. It is `thread_local` (as is the reused heap
vector), so concurrent searches (section 5.7) never share it; a thread
drops its state after a search touching more than 4,096 chunks. Heap
operations are the ones `std::priority_queue` performs, so ties break as
before and paths are identical. `version()` increments in every mutator.

Measured (`bench_spatial_nav`, one corner-to-corner path on a 70% open
grid): 512×512 from 117–154 ms to 29 ms, 256×256 from 18 ms to 7 ms.

### 5.2 Line of sight and string pulling

- `segment_clear()` visits the cells the segment crosses (a DDA walk) plus
  their 8 neighbours, applying the same exact `intersect_ray` test to each
  non-plain one: the same answer as the bounding-box scan in O(length)
  instead of O(length²). Every cell the segment touches is a neighbour of a
  cell it passes through, so the set tested is a superset of the one that
  matters and a subset of the old scan.
- Walls are bucketed by 8×8-cell blocks per level; a segment tests only the
  walls of the blocks along it, each once (a stamp per wall).
- `string_pull()` stops looking ahead from a waypoint after
  `kMaxLookaheadMisses` (16) consecutive candidates fail. See D2.

### 5.3 Unreachable goals

The bake labels **connected regions** of the static grid for plain
top-down walking (`topdown_neighbors()` without drops, which is symmetric).
Dynamic obstacles only remove cells, so different labels mean "no path" for
certain; a query with different labels returns `std::nullopt` without
searching. Flying, drops and side-view jumps are not symmetric and skip the
check. Labels are rebuilt by `bake()` only.

### 5.4 Dynamic obstacles

`nav_manager::tick()` re-rasterizes every `NavBlockingComponent` every
frame. Instead each obstacle keeps a memo (world transform, shape inputs,
the cells it blocked); only obstacles whose inputs changed are rasterized,
and blocked cells carry a reference count. `"nav_grid_changed"` (sent, as
today, when a cell changes state) carries the changed bounds as params
(`"min_x"`, `"min_y"`, `"max_x"`, `"max_y"`), so agents can keep a path that
does not cross them.

### 5.5 Path reuse

- **Path cache.** `nav_manager` keeps the last 32 answers per nav row
  (LRU), unreachable ones included, keyed by the *exact* query (points,
  levels, flags, jump parameters) and `nav_grid::version()`. Keying by
  start and goal cell and rewriting the endpoints was rejected: string
  pulling depends on the exact endpoints, so a reused path could cut a
  wall corner the fresh query would not, and results would stop being
  identical. Versions come from one process-wide counter, so a grid rebuilt
  in place never matches an old memo.
- **Shared goal.** When several requests in one frame share a goal cell, a
  reverse search from the goal can serve them all (a goal-rooted Dijkstra
  tree / flow field). Later step; the LRU covers the common case first.

### 5.6 Hierarchical search (HPA*)

For long paths the grid is too fine. `nav_hierarchy`
(`src/navigation/nav_hierarchy.hpp`) adds an abstract graph:

- **Clusters** are the grid's storage chunks, 32×32 cells of one level, so
  a cluster's validity is its chunk's: each chunk carries a process-wide
  unique revision, renewed on every write and shared by copies
  (`nav_grid::chunk_revision_at()`). A cluster is reused while its chunk and
  the 26 around it keep their revisions; `layout_revision()` (walls, floors,
  volume) drops the whole cache. A dynamic obstacle therefore rebuilds only
  the clusters next to the cells it changed.
- **Entrances.** Crossing steps between two clusters (one axis by one, or a
  ramp or drop changing level; a diagonal crossing has an orthogonal
  detour) are grouped by step offset and by the connected parts of the two
  clusters they join. A group gets its middle step, or its ends when it
  spans more than 8 cells (and its middle too past 16). Grouping by
  connected part instead of by unbroken run (the classic rule) keeps the
  node count low on scattered obstacles: with 15% of the cells blocked,
  runs average about 3 cells, which gave dozens of nodes per cluster and
  made the first query 6x slower.
- **Intra-cluster edges** carry the cheapest cost inside the cluster. They
  are computed lazily, for all of a cluster's nodes at once, the first time
  the search leaves one of them. The computation uses a per-chunk table of
  in-chunk step directions and entry costs, 6 KiB per chunk, built with one
  `topdown_neighbors()` pass that also yields the connected parts.
- **Query.** Start and goal are linked to the nodes of their clusters (two
  restricted searches), A* runs on the abstract graph, then each leg inside
  a cluster is refined by a restricted A*. The cell path then goes through
  `find_path_3d()`'s usual snapping, region rejection and string pulling
  (its `cell_search` overload). Queries whose clusters are less than 2
  chunks apart run the plain search. If the abstract search finds nothing,
  the plain search runs, so a path exists exactly when the plain search
  finds one.
- **Where it runs:** `request_path()`'s worker tasks, one cache per grid
  row, used only by that thread. A cold cache costs about 4 plain searches,
  but only on the worker, never in a frame. Synchronous `find_path*()`
  keeps the plain A* for that reason.
- Side-view jump edges cross cluster borders and are not covered: side-view
  grids and flight keep the plain search (D3). The lazy refinement
  (`find_path_lazy()`) is not implemented. The refined path is already 15x
  cheaper than the plain search at 1024², and string pulling needs the
  whole path.

Measured (`genie_bench_spatial_nav`, 15% blocked, corner to corner):

| Grid | Plain A* | HPA*, cold | HPA*, warm | Cost vs plain |
|---|---|---|---|---|
| 256² | 7.2 ms | 40 ms | 1.6 ms | within 10% (test) |
| 1024² | 117 ms | 485 ms | 8.2 ms | |

### 5.7 Asynchronous requests

A long search (tens of milliseconds on a large grid) cannot fit in a 16 ms
frame, and slicing it under a main-thread budget still spends that budget
every frame. Searches therefore run on a **navigation worker thread**:

- `nav_manager::request_path()` answers an identical query on an
  unchanged grid from the path cache at once; otherwise it queues a job and
  returns a ticket. The job holds a **snapshot** of the row's grid: a
  `shared_ptr<const nav_grid>` copy, taken again only when the grid's
  `version()` moved, so one frame's requests share it.
- Snapshots are cheap and safe because grid copies share their data
  (copy-on-write): `nav_cell_store` chunks are `shared_ptr`s, and a write
  clones only a chunk another copy still holds (a few kilobytes per obstacle
  move). Walls and floor sets share one `wall_geometry`, and region labels
  are a `shared_ptr<const map>` replaced whole. Only the main thread copies
  or writes the live grid, so a use count of 1 means sole ownership. A
  snapshot is never written, so the worker reads it without locks. Its
  per-search state is `thread_local` (section 5.1), and so is the
  expansion counter.
- The worker is one thread started on the first request, FIFO, joined on
  destruction. Answers return through a mutex-guarded list. `take_path()`
  collects them and hands each over once (pending / ready / unknown).
  `tick()` sends `"nav_path_ready"` (`ticket`, `found`) on the main thread
  for answers that arrived since the last tick, and caches each one in its
  row at the version it was computed for. `wait_path()` blocks (tests,
  loading screens). `cancel_path()` drops a queued job or discards a
  running one's answer. `release_scene_state()` drops everything.
- An answer describes the grid at request time. A game replans on
  `"nav_grid_changed"`, as with a synchronous path computed a frame
  earlier.
- Scripts: `genie.nav.request_path()` / `take_path()` / `cancel_path()`.
  The demo's `nav_agents.py` uses them. The synchronous `find_path()`
  stays.

Checked with ThreadSanitizer on a standalone program: the main thread
writes cells, terrain, walls and region labels of the live grid every frame
while a worker searches snapshots; no reports.

## 6. Instrumentation

Each manager exposes test-only counters for the work it skipped, like the
existing `debug_tilemap_chunk_builds()`: tilemaps skipped by the memo,
bodies written back, obstacles re-rasterized, path cache hits. Tests assert
on them rather than on time. A standalone benchmark
(`tests/bench/bench_spatial_nav.cpp`, not part of ctest) reproduces the
baseline table.

## 7. Decisions and behaviour changes

- **D1 — Sleeping bodies are not written back.** Their pose already equals
  their body; a script that moves one still has it snapped back at the next
  tick (section 4.1), as before. Write-back of awake bodies is unchanged.
- **D2 — String pulling looks ahead a bounded number of misses.** After 16
  consecutive waypoints that are not in line of sight (or cost more), the
  pull from that waypoint stops. On paths that wind back into view after
  long detours this may keep an extra waypoint; it never makes a path
  invalid.
- **D3 — HPA* is top-down only.** Side-view grids (jump edges) use the plain
  search.
- **D4 — `"nav_grid_changed"` carries bounds** of the cells that changed
  state; it was sent without params.
- **D5 — Path results are cached.** Repeated identical queries return the
  same waypoints until the grid changes.

## 8. Infrequent operations that spike a frame

Survey of work that is rare but long enough to drop frames when it lands
on the main thread (budget: 16 ms per frame). Timings are from
`genie_bench_spatial_nav` (-O2, this container). The scene graph itself is
single-threaded (spec/01_core_architecture), so async work must run on a
snapshot or on data gathered on the main thread.

| Operation | Today | Cost | Recommendation |
|---|---|---|---|
| `nav_manager::bake()` (scene start, `genie.nav.bake`) | was all on the main thread | 1024²: 628 ms, ~80% of it `label_regions()` | **Done (step 15):** `bake_async()`, below |
| `label_regions()` allocations | was ~3 hash-map nodes per cell, freed at once; the next larger allocation stalled while glibc consolidated them (92 ms at 2048²) | | **Done (step 15):** dense labels; a copy after labelling is back to <1 ms at 2048² |
| Long path searches | fixed: worker thread (section 5.7) | 512²: 29 ms, 1024²: 134 ms | done |
| Asset and texture decode | already async (`asset_manager`, `std::async`) | n/a | none |
| Background scene load (`load_async`) | already threaded (`scene_loader`) | n/a | prefer it to `genie.scene.load`, which parses on the main thread |
| Save files | capture on the main thread, file I/O on `save_manager`'s worker | capture is O(saved objects) | keep: capture must read the live scene; `save_now` is for tests and tools |
| Audio loads | `MA_SOUND_FLAG_ASYNC` and streaming | n/a | none |
| Tile edits and physics | one chunk's collision rebuilt (section 4.2) | O(chunk) | none |
| Spawning a prefab or subtree | O(subtree) since step 9 (section 3.4) | spawn into 20k objects: 0.004 ms | none |
| Dynamic obstacle moves | re-rasterize only the moved obstacle (section 5.4); labels kept | O(obstacle) | none |
| Vision maps | periodic (`vision.map_update_hz`, 30 Hz), not rare | steady cost | out of scope: a per-frame cost, not a spike |

Only the navigation bake needed new async work. The other rare operations
are already off the main thread or are proportional to what changed.

### 8.1 Asynchronous bake

`bake()` is split in two:

- **`gather_bake()` (main thread).** Walks the scene once and records
  plain data: shapes with their world transforms (`body_collider`),
  tile collision and wall polygons already in world space, the floors and
  ramps of other levels, terrain multipliers, bounds and levels. Every
  scene, asset and tileset read happens here, including the "floor
  above a ramp" warning.
- **`execute_bake()` (any thread).** Replays the same passes on a new grid,
  in the same order, from the plan alone.

`bake()` runs both in sequence. `bake_async()` gathers, then queues
`execute_bake()` on the navigation worker (the path worker of section
5.7, which now runs generic tasks: each returns a completion that
`collect()` runs on the main thread). The completion installs the grid
as a fresh bake: the dynamic overlay is empty and the next `tick()`
rasterizes every obstacle again. `tick()` then sends `"nav_baked"`
(`scene`). Until the install the scene keeps its previous grid, or stays
unbaked. Only `tick()`, `take_path()`, `bake_pending()` and `wait_bake()`
install, so within a frame the grid never changes under a caller. A
later `bake()`/`bake_async()` supersedes a pending one. Tasks run FIFO, so
paths requested after a bake wait for it. Scripts call
`genie.nav.bake_async()` and `bake_pending()`. `genie.nav.bake` stays
synchronous for scripts that path in the same `on_start`, and so does
the editor's bake.

The gather costs O(shapes + tiles); the O(cells) work (filling the
bounds, rasterizing, labelling) runs on the worker. Measured on all 26
bakes of the nav_manager suite (tilemaps, levels, ramps, walls, side
view), the split bake builds grids identical cell for cell and wall for
wall to the previous code.

**Dense labels.** `label_regions()` gives each chunk a block of 1024
slots in one flat union-find array (`region_map`), and `region_of()` is
one chunk lookup. Labelling takes no allocation per cell: 1024² 615 →
257 ms, and a full bake-equivalent (`genie_bench_spatial_nav`) 628 → 306
ms.
