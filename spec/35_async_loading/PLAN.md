# 35_async_loading — implementation plan

Implements [DESIGN.md](DESIGN.md). Steps run in order; each ends with its
tests green. Rendering tests run headless on both backends (`sdl3_gpu` on
lavapipe, `sdl3_gl` on llvmpipe, as in `tests/test_demo_lighting.cpp`). Do
not run tests that open windows or abort dialogs on the user's desktop.
Update this plan before diverging from it and tag each step with its result.

## Step 1 — Thread safety audit and baseline

**Goal.** Know that a worker may build a scene while the render thread runs,
and know where load time goes (DESIGN sections 3 and 8).

**Deliverables.**
- Audit of what `scene::load()` and asset `load_contents()` touch from a
  worker: bison's class and attribute registries, factories, lazy per-instance
  field caches copied from prototypes, `"__construct"`/`"__setter"` hooks,
  object id generation, key-name registration, genie statics and logging.
- Fixes for any gap, in bison if needed (CLAUDE.md commit and submodule
  steps).
- Timings, logged at debug level, of a synchronous load of the largest demo
  scene: file read, asset load, decode, upload, first frame. Record them here.

**Tests.** A stress test that loads scenes on several threads while another
instantiates and ticks scenes; run it under ThreadSanitizer where the
platform has it, and say so here if none was available.

**Status: partly done.** Audit: bison's class and key-name registries and id
generator are synchronized. A prototype's lookup cache can be rewritten under a
read lock, always with the same pointer into an existing entry; bison was left
unchanged. A concurrent-load stress test passes. No ThreadSanitizer (MSVC) and
no load timings (needs the app).

## Step 2 — One active scene

**Goal.** DESIGN section 4.

**Deliverables.**
- `scene_manager`: active name, `set_active`/`active` (C++ and bison),
  switches applied at the frame boundary, a hook for "scene released".
- `update_session()` ticks only the active scene; manager clocks reset on a
  switch.
- Script reconciliation, pointer events and `genie.scene` lookups follow the
  active scene.
- Every manager releases a scene's runtime state when it is left, replaced or
  unloaded; physics, navigation and particle state keyed by manager key.
- `Viewport` `"scene": "*"`; `GameShell` uses it. The editor makes its scene
  active, including after open and new. Thumbnails and prefab edit mode keep
  working.
- `genie.scene.set_active` and `genie.scene.unload` (if not already present).

**Tests.** Only the active scene ticks; first registered is active; release
and rebuild on switching back (`on_start` again, bodies rebuilt, no sound
left playing); equal `"name"` fields share no physics state; unloading the
active scene; thumbnail and prefab-mode tests still pass. Existing tests that
relied on every scene ticking are updated and listed here.

**Status: done.** Instead of re-keying manager state, all of it is released
when the active scene instance changes. `add_scratch()` serves thumbnails.

## Step 3 — Dependency discovery

**Goal.** List everything a set of objects needs (DESIGN section 5).

**Deliverables.** `src/loading/asset_dependencies.*`: direct references from
the objects, and transitive references read from loaded assets, as
`(class, path)` pairs without duplicates, using the same keys as the
`resolved_*()` accessors.

**Tests.** One case per reference kind; cycles and missing files; for every
demo scene, ticking and drawing after loading the discovered set adds no
`asset_manager` cache entry.

**Status: partly done.** The coverage test over every demo scene is not
written; only the collection basics are tested.

## Step 4 — Loader core

**Goal.** Load a scene on workers and register it, with events. Uploads still
happen at first draw.

**Deliverables.**
- `src/loading/scene_loader.*` and `load_job.*`: states, worker pool (reuse
  `toolchains::thread_pool`, moved if linking it would add a bad dependency),
  cancel, supersede, shutdown.
- `scene_loader` on `genie::context`; `load_async`/`cancel`/`status` bison
  methods; the five event channels; `pump()` at the top of `update_session()`.
- `asset_manager`: a way for a job to claim a cache entry and fill it on its
  own pool.
- Optional `loading_scene`, `activate` and its defaults, `preload`, restoring
  the previous scene on failure or cancel, `previous` in the finish event.
- `loading.workers`.

**Tests.** State machine, event order and parameters, monotonic progress,
cancel in each state, supersede, corrupt file, broken asset, `activate`
false, session destruction mid-load, frames advancing while a fake asset load
is blocked, RMI `load_async` returning before the load ends.

**Status: done.** Jobs use `asset_manager::load_sync()` (no change to it) and
their own threads rather than `toolchains::thread_pool`. Manifest assets are
read one by one during `discovering`.

## Step 5 — Decode on workers, budgeted upload

**Goal.** No first-draw stall (design goals 1 and 2).

**Deliverables.**
- Workers decode images (including atlas pages) and parse fonts; sounds are
  preloaded so first play does not read the file.
- Renderer methods on both backends that put decoded pixels into the texture
  cache, in row bands for large textures, with atlas filter settings applied.
- `finalizing`: uploads, glyph font hand-over, material and post-effect
  pipeline creation, script compilation, within `loading.budget_ms`.
- The job holds CPU payloads only until they are consumed.

**Tests.** Banded upload matches a direct upload (readback, both backends);
no decode or file read on first draw or first sound play after a load; with a
tiny budget each frame still makes progress.

**Status: partly done.** Images are decoded on workers and uploaded in bands
(read back on `sdl3_gl`; `sdl3_gpu` banding is untested). Sounds need nothing.
Fonts, pipelines and script compilation are not moved.

## Step 6 — Scripts and application startup

**Goal.** A game can drive loading (DESIGN sections 5 and 6).

**Deliverables.**
- `genie.scene.load_async`; `on_load_started`, `on_load_progress`,
  `on_load_finished`.
- `loading.scene` and the startup path in `app_client`; the ready marker once
  the first scene is active.
- Editor play mode: Game view follows the active scene; Stop cancels jobs and
  restores the edited scene.
- C ABI/Python binding check that the bison methods are reachable.

**Tests.** Script callbacks and `name` default; loading from a script whose
scene is then released; startup with and without a loading scene, and a
failing first scene keeping its exit code; play/stop during a load.

**Status: done, partly untested.** The startup loading screen and Stop
cancelling a load have no test; bindings reach the bison methods but were not
checked separately.

## Step 7 — Demo, measurements, documentation

**Goal.** Show it works and record it.

**Deliverables.**
- A demo loading screen with an animated element and a progress bar, used by
  the hub.
- Frame times during that load and on the first frame of the new scene,
  compared with step 1 and recorded here. Move work into `finalizing` only if
  the hitch is visible.
- `wasm` preset build, with the pthread pool sized for the workers.
- `docs/scripting.md`, `docs/examples.md`, `README.md`; DESIGN, the affected
  subsystem designs (03, 05, 23) and `spec/INDEX.md`.

**Tests.** Mid-load and loaded screenshots of the demo on both backends.

**Status: partly done.** Demo: `scenes/loading.scene` and
`scripts/common/loading.py`, used by the hub. The `wasm` build is not done, and
there is no automated mid-load screenshot test (checked by hand on `sdl3_gl`).

Measured by hand, Debug build, Windows, `tilemap` at startup, longest frames
when the scene appears:

| Backend | Synchronous | With loading screen |
|---|---|---|
| `sdl3_gl` | 542 ms, 381 ms | 63 ms |
| `sdl3_gpu` | 534 ms, 229 ms | 68 ms |

The loading screen's own first draw still stalls: about 300-360 ms at startup,
and two frames of 125-140 ms from the hub even when preloaded with
`load_async`.

## Completion criteria

- All steps tagged done, tests green on both backends, `wasm` builds.
- The demo loading screen keeps animating through a load, with measured frame
  times recorded in step 7.
- `genie.scene.load()` and the existing demos behave as before.
