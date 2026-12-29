# 59_main_loop_performance -- implementation plan

Implements [DESIGN.md](DESIGN.md). Steps are ordered by payoff and risk:
validated memos and pure algorithmic fixes first, signalled caches and new
structures later.

**Ordering.** Follow the steps in order. Each step keeps the native build
and the affected test suites green, and adds tests that pin the work it
skips (counters) or the results it must keep (comparison with the old
algorithm). Update this plan before diverging and tag each step's result.
Do not run the full ctest (GUI abort dialogs); run the affected suites.

## Step 1: benchmark and change counters [done]

**Goal:** a reproducible baseline and the counters later steps key on
(DESIGN 1, 3.1, 6).

**Deliverables:**
- `tests/bench/bench_spatial_nav.cpp`: standalone benchmark of `quad_tree`
  and `nav_grid` (the DESIGN 1 table), built only with
  `-DGENIE_BUILD_BENCHMARKS=ON`, not run by ctest.
- `layer::component_generation()`; `scene::component_generation()`.
- `scene::for_each_component()` reads the cached `layer::visible()`.

**Tests:** the generation changes on a component add, remove, attach,
subtree removal and a layer visibility toggle, and not on a query.


**Result:** `tests/bench/bench_spatial_nav.cpp` (`genie_bench_spatial_nav`); `test_component_index.cpp` (ComponentGenerationChangesOnStructureNotOnQueries, SceneComponentGenerationFollowsLayersAndVisibility). The planned `set_z()` change was dropped: height is not part of `transform2d` or the culling AABB, so not marking dirty is correct (DESIGN 3.1).
## Step 2: physics tilemap memo and linear chunk helpers [done]

**Goal:** an unchanged tilemap costs O(1) per tick (DESIGN 4.2).

**Deliverables:**
- `tracked_tilemap` memo (map revision, tileset pointer and revision,
  config inputs); skip the map when unchanged.
- `tilemap_collision_chunks()`/`tilemap_level_collision_chunks()`
  deduplicate with a hash set, keeping first-seen order.
- `physics_manager::debug_tilemap_skips()`.

**Tests:** ticking an unchanged map skips it; a tile edit, a moved map and
a tileset reload rebuild; the chunk helpers return the same list as before.


**Result:** `test_physics_manager.cpp` (UnchangedTilemapIsSkipped, TileEditAndMoveDefeatTheSyncMemo); the existing tilemap collision tests cover the helpers' output.
## Step 3: physics sync once per tick, move-event write-back [done]

**Goal:** sleeping bodies cost nothing; multi-step ticks walk the scene once
(DESIGN 4.1, D1).

**Deliverables:**
- `sync_bodies()` (full, once per tick and when the component generation
  changes) and `sync_step()` (per step: requests, triggers, level moves).
- `sync_post_step()` writes back from `b2World_GetBodyEvents()`;
  `tracked_body` remembers the pose it last wrote; the full sync re-snaps a
  sleeping body's pose a script changed.
- `physics_manager::debug_bodies_written()`.

**Tests:** a resting body stops being written once asleep and its object is
no longer re-indexed; a falling body's pose matches the old per-step result;
a script moving a sleeping body's pose is snapped back; a trigger callback
that destroys an object mid-tick is safe.


**Result:** `test_physics_manager.cpp` (SleepingBodyIsNoLongerWrittenBack, SleepingBodyPoseMovedByAScriptIsSnappedBack, MultiStepTickMatchesSingleSteps, TriggerCallbackRemovingAnObjectMidTickIsSafe). A slice change made by an event handler between steps applies at the next tick (spec/11_physics "Body lifecycle").
## Step 4: loose quad tree [done]

**Goal:** culling queries scale with what is visible (DESIGN 3.2).

**Deliverables:**
- `quad_tree`: loose bounds, centre-based descent, `max_depth` 13, a
  `query(rect, std::vector<T>&)` that appends; `layer::query()` reuses it.
- `quad_tree::debug_root_entries()` for tests.

**Tests:** results equal a brute-force overlap test on random data
(including entries across the split lines and larger than a leaf); removal
after many inserts; entries crossing x = 0 are not stored at the root.


**Result:** `test_quad_tree.cpp` (LooseQuadTreeTest.*, QueryIntoReusesAndClearsTheOutputVector). Depth 13 chosen by measurement (DESIGN 3.2). Benchmark: 1000 screen queries 38.7 ms -> 3.9 ms.
## Step 5: line of sight and string pulling [done]

**Goal:** `string_pull()` is no longer the dominant cost (DESIGN 5.2, D2).

**Deliverables:**
- `segment_clear()` by DDA walk plus neighbours; wall buckets.
- `string_pull()` bounded lookahead (`kMaxLookaheadMisses`).

**Tests:** `segment_clear()` equals the old bounding-box scan on random
segments over random grids with walls (the old scan kept in the test as the
reference); existing path tests stay green.


**Result:** `test_nav_grid.cpp` (NavGridLineOfSight.*): no difference from the old scan over 8000 random segments in the suite (120000 in a one-off check). Benchmark: 512² path 302 ms -> 140 ms.
## Step 6: unreachable goals [done]

**Goal:** a query between disconnected regions returns at once (DESIGN 5.3).

**Deliverables:** region labels computed by `nav_manager::bake()` (and
`nav_grid::label_regions()` for direct users); `find_path_3d()` rejects on
different labels for plain walking queries.

**Tests:** a walled-in goal returns `nullopt` without expanding cells (a
search counter); labels are ignored for flying, drop and side-view queries;
dynamic obstacles never make a reachable goal unreachable by label.


**Result:** `test_nav_grid.cpp` (NavGridRegions.*). Labels use union-find over `topdown_neighbors()` with drops, edges taken as undirected, so they stay sound even where steps are one-way. Benchmark: unreachable 512² goal 360 ms -> under 0.01 ms.
## Step 7: incremental dynamic obstacles [done]

**Goal:** stationary obstacles cost nothing per frame (DESIGN 5.4, D4).

**Deliverables:** per-obstacle memo, reference-counted blocked cells,
`"nav_grid_changed"` with bounds; `nav_manager::debug_obstacles_rasterized()`.

**Tests:** a still obstacle is rasterized once; moving it updates only its
cells; two overlapping obstacles keep a cell blocked until both leave; the
event carries the changed bounds.


**Result:** `test_nav_manager.cpp` (StillObstacleIsRasterizedOnceAndMovingItUpdatesOnlyItsCells, NavGridChangedCarriesTheChangedBounds); the existing overlap and toggle tests pass unchanged.
## Step 8: transform memos [done]

**Goal:** cheaper `world_transform()`/`draw_transform()` (DESIGN 3.3).

**Deliverables:** validated local-transform memo on `pose_component`;
validated `object::pose()` and `object::linked_parent()` memos that hold
what they cached (instead of a pointer cleared by the setters, which raw
writes into `"components"` would miss); `tests/bench/bench_transforms.cpp`.

**Tests:** every pose write path (setters, field writes, bison `set`)
changes the transform at once; adding and removing a pose component.

**Result:** `test_scene_classes.cpp` (EveryPoseWritePathChangesTheLocalTransformAtOnce,
PoseLookupSeesEveryChangeToTheComponents, ParentLookupSeesRelinksAndUnlinks).
Bison has no `set` on a plain `dynamic`; RMI writes fields with `operator[]`,
which the raw-write cases cover. Bench: 7.3 to 2.5 ms per frame.

## Step 9: incremental structural changes [done]

**Goal:** spawn and destroy cost O(subtree) (DESIGN 3.4).

**Deliverables:** owned-collection in-place insert, `layer::attach_subtree()`
(precise only for a never-linked subtree; a move or re-add still
invalidates), `scene::index_subtree()`/`unindex_subtree()`; script
spawn/destroy, prefab instantiation and network placement/removal use them.

**Tests:** two fresh objects never share a collection; spawning keeps the
component index built and `find_object()` current; destroy removes ids.

**Result:** `test_component_index.cpp` (SpawningAFreshObjectKeepsTheIndexBuilt,
ReplacingAnEntryForgetsTheOldObject,
MovingALinkedObjectWithoutRemoveSubtreeNeverDuplicatesIt,
OwnedCollectionsAreInsertedInPlaceAndNeverShared,
IndexAndUnindexSubtreeKeepFindObjectCurrent); the scripting, net, server,
persistence, UI, editor and physics suites pass unchanged. Bench: a spawn
plus a component query in a 10,000-object layer, 9.6 ms with the old full
relink, 0.004 ms now.

## Step 10: nav grid chunk storage and search state [done]

**Goal:** A* without hash maps on the hot path (DESIGN 5.1).

**Deliverables:** chunked `nav_grid` storage, `version()`, stamped search
state.

**Tests:** existing `test_nav_grid` suite unchanged; paths equal the
previous implementation's on random grids.

**Result:** `test_nav_grid.cpp` NavGridStorage
(SearchesMatchTheMapBasedAStarOnRandomGrids compares expansion counts with
a copy of the old A*; SearchStateCarriesNothingBetweenSearchesOrGrids;
CellsBehaveAsASparseMap; CopiesAndMovesKeepTheirOwnCells;
VersionMovesOnEveryChangeAndNotOnQueries). An A/B run of 1,500 queries on
60 random grids (walls, terrain costs, unreachable goals) built against the
old and new header printed identical waypoints and expansion counts. Wall
edges stay hashed (deviation from the deliverable's packed wall bits: not
the bottleneck). Bench 512×512: 117–154 ms to 29 ms.

## Step 11: path cache [done]

**Goal:** repeated queries are free until the grid changes (DESIGN 5.5, D5).

**Tests:** a repeated query hits; a grid change misses; endpoints are the
requested points.

**Result:** keyed by the exact query rather than by cells (DESIGN 5.5).
`test_nav_manager.cpp` RepeatedPathQueriesHitTheCacheUntilTheGridChanges;
`nav_manager::debug_path_cache_hits()`.

## Step 12: asynchronous path requests [done]

Moved ahead of Box2D workers and HPA* at the user's request: long searches
must not stall a frame.

**Goal:** path searches run off the main thread (DESIGN 5.7).

**Deliverables:** copy-on-write `nav_grid` copies (shared chunks, wall
geometry, region labels); a navigation worker thread; `request_path()`,
`take_path()`, `wait_path()`, `cancel_path()`, `"nav_path_ready"`; script
bindings; the demo's `nav_agents.py` uses them. This replaces the earlier
"answered in `tick()` within a time budget" plan.

**Tests:** an async answer equals the synchronous path; the search sees the
grid as requested while the live grid changes; tick announces each answer
once; cancelled and released requests are forgotten; requests while
obstacles move every tick all complete; scripts receive the answer on a
later frame.

**Result:** `test_nav_manager.cpp` NavAsyncTest (5 tests),
`test_script_manager.cpp` AsyncNavPathsArriveOnALaterFrame. A standalone
ThreadSanitizer run (concurrent live-grid writes and snapshot searches)
reports nothing. Paths stay identical (the A/B run of step 10).

## Step 13: Box2D workers [done]

**Goal:** large worlds solve in parallel (DESIGN 4.3).

**Tests:** a scene stepped with 1 and 4 workers gives identical poses.

Divergence: the default is 1 (serial), not min(hardware threads - 1, 4).
Measured, Box2D is a minority of the step below ~10,000 bodies, so workers
pay only for very large worlds; 0 selects the automatic count. The
benchmark showed genie's sync dominating, so its per-body costs were cut in
the same step (DESIGN 4.3).

**Result:** `physics_task_pool` plus its tests (`test_physics_task_pool.cpp`,
3); `PhysicsWorkers.ResultsDoNotDependOnTheWorkerCount` (600 bodies, 90
steps, bit-identical poses with 1 and 4 workers) and
`TheCountIsFixedOnceAWorldExists`; `genie_bench_physics`. 3,000-body step
10-12 -> 6-7 ms serial; at 12,000 bodies the Box2D step drops from 7.0 to
4.6 ms with 4 workers.

## Step 14: HPA* [done]

**Goal:** long top-down paths search a small abstract graph (DESIGN 5.6, D3).

**Tests:** paths found by HPA* exist exactly when the plain search finds
one, cost within 10% of it on random grids; a dynamic obstacle rebuilds only
its clusters.

Divergences (DESIGN 5.6 rewritten to match):
- Clusters are the 32×32 storage chunks, not 16×16: validity comes from
  per-chunk revisions with no extra bookkeeping.
- Entrances are grouped by the connected parts they join, not by unbroken
  runs: the classic rule made the first query 6x slower on scattered
  obstacles.
- Intra-cluster edges are computed lazily per cluster, not at bake.
- HPA* serves `request_path()` only; synchronous queries keep the plain
  search, so a cold cache never costs a frame.
- `find_path_lazy()` is not implemented.

**Result:** `nav_hierarchy.hpp`; `nav_grid::chunk_revision_at()`,
`layout_revision()` and a `find_path_3d()` overload taking a
`cell_search`. Tests: `test_nav_hierarchy.cpp` (7: existence and cost
within 10% on random grids, dynamic obstacles rebuild at most the 3×3
around them, copies share the cache, wall split and reopened) and
`NavAsyncTest.LongAsyncPathsAgreeWithThePlainSearch`. 1024², corner to
corner: 117 ms plain, 8.2 ms warm, 485 ms cold (worker only). The perf
panel gained the `nav_tasks_pending` counter (docs/performance.md).

## Step 15: asynchronous nav bake [done]

Added after the spike survey (DESIGN section 8). Done ahead of steps 13
and 14 at the user's request.

**Goal:** baking a large grid never stalls a frame.

**Deliverables:** `bake()` gathers shapes on the main thread and hands the
rasterize + label job to the navigation worker. `tick()` swaps the finished
grid in and sends `"nav_baked"`. A synchronous variant stays for tools and
tests. `label_regions()` labels into per-chunk dense arrays.

**Tests:** async and synchronous bakes give identical grids and paths;
requests before the swap answer as unbaked; a second bake supersedes a
running one; region labels match the hash-map version on random grids.

Divergence: until the install the scene keeps its previous grid (only a
first bake answers as unbaked), so a re-bake never leaves agents without
paths. `bake_pending()` and `wait_bake()` were added for scripts and tests.

**Result:** `test_nav_manager.cpp` NavAsyncBakeTest (5 tests);
`test_nav_grid.cpp` NavGridRegions.LabelsPartitionCellsLikeAFloodFill;
`test_script_manager.cpp` AsyncNavBakeIsUsableOnceItIsNoLongerPending. All 26
synchronous bakes of the nav_manager suite hash identical before and after
the split (a temporary per-cell dump); paths match the original code (the
A/B program of step 10). Bake-equivalent 1024²: 628 → 306 ms, and none of
it on the main thread with `bake_async()`.

## Completion Criteria

- Every step tagged with its result.
- The DESIGN 1 benchmark re-run and its table updated with the new times.
- `spec/11_physics`, `spec/17_navigation`, `spec/04_scene_graph` and
  `spec/07_rendering` designs updated where their documented behaviour
  changed; `docs/performance.md` mentions the new counters.
